/*
 * interlockd - the safety kernel of LINAC Sentinel.
 *
 * SIMULATION ONLY. Not for clinical use.
 *
 * One SCHED_FIFO thread owns all machine state and serialises every input
 * through a single QNX channel:
 *   - heartbeats from the turntable and dosimetry processes (MsgSend)
 *   - operator commands from linacfs and the bridge (MsgSend)
 *   - a periodic timer pulse that runs the watchdog
 *   - _PULSE_CODE_DISCONNECT, which the kernel delivers the moment a
 *     subsystem process dies, so a crash trips the beam without polling.
 *
 * The beam may only be enabled when every subsystem has confirmed the
 * *current* prescription generation. Editing the prescription bumps the
 * generation, so a stale confirmation can never authorise a beam. That is
 * the class of bug (operator edit racing a setup task) that killed
 * patients in the 1980s.
 */
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <sys/syspage.h>
#include <sys/iomsg.h>

#include "linac.h"

#define PULSE_WATCHDOG (_PULSE_CODE_MINAVAIL + 1)
#define PRIO_INTERLOCK 50

typedef union {
    uint16_t          type;
    struct _pulse     pulse;
    msg_heartbeat_t   hb;
    msg_command_t     cmd;
    msg_status_t      st;
} linac_msg_t;

struct subsys {
    int       scoid;        /* server connection id, from _msg_info */
    uint64_t  last_ns;      /* last heartbeat */
    uint32_t  acked_gen;
    int       alive;
    int       ever_seen;
};

static struct {
    linac_status_t st;
    struct subsys  tt, dosi;
    int            reset_dose_pending;
    int            chamber_ok;
    uint64_t       t0_ns;
} M;

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + ts.tv_nsec;
}

static void evlog(const char *fmt, ...)
{
    char line[LOG_LEN];
    va_list ap;
    double t = (now_ns() - M.t0_ns) / 1e9;
    int n = snprintf(line, sizeof line, "[%7.2f] ", t);
    va_start(ap, fmt);
    vsnprintf(line + n, sizeof line - n, fmt, ap);
    va_end(ap);
    memmove(M.st.log[0], M.st.log[1], sizeof M.st.log[0] * (LOG_LINES - 1));
    strlcpy(M.st.log[LOG_LINES - 1], line, LOG_LEN);
    strlcpy(M.st.message, line + n, LOG_LEN);
    M.st.seq++;
    printf("interlockd: %s\n", line);
    fflush(stdout);
}

static void set_state(int s)
{
    if (M.st.state != s) {
        M.st.state = s;
        M.st.seq++;
    }
}

/* Force the beam off and latch a fault. Timed with the free-running
 * cycle counter so the reaction can be checked against TRIP_DEADLINE_US. */
static void trip(const char *why)
{
    uint64_t c0 = ClockCycles();
    int was_on = M.st.beam_on;
    M.st.beam_on = 0;                     /* the only line that matters */
    uint64_t c1 = ClockCycles();
    uint64_t cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
    uint64_t us = (c1 - c0) * 1000000ull / (cps ? cps : 1);

    M.st.faults++;
    M.st.deadline_met = us < TRIP_DEADLINE_US;
    set_state(ST_FAULT);
    evlog("TRIP: %s%s", why, was_on ? " - beam forced off" : "");
}

static void new_generation(void)
{
    M.st.gen++;
    M.reset_dose_pending = 1;
    M.st.delivered_x10 = 0;
    if (M.st.state != ST_FAULT)
        set_state(M.st.mode && M.st.target_cgy ? ST_SETUP : ST_IDLE);
}

static void refresh_ready(void)
{
    M.st.tt_acked   = M.tt.alive && M.tt.acked_gen == M.st.gen && !M.st.tt_moving
                      && M.st.tt_pos == pos_for_mode(M.st.mode);
    M.st.dosi_acked = M.dosi.alive && M.dosi.acked_gen == M.st.gen && M.chamber_ok;
    M.st.tt_alive   = M.tt.alive;
    M.st.dosi_alive = M.dosi.alive;

    if (M.st.state == ST_SETUP && M.st.tt_acked && M.st.dosi_acked)
        set_state(ST_READY);
    else if (M.st.state == ST_READY && !(M.st.tt_acked && M.st.dosi_acked))
        set_state(ST_SETUP);
}

/* Invariants that must hold for every instant the beam is on. */
static void check_beam(void)
{
    if (!M.st.beam_on)
        return;
    if (M.st.beam_current != M.st.mode)
        trip("beam current does not match prescription");
    else if (M.st.tt_pos != pos_for_mode(M.st.beam_current) || M.st.tt_moving)
        trip("turntable left the treatment position");
    else if (!M.tt.alive)
        trip("turntable heartbeat lost");
    else if (!M.dosi.alive)
        trip("dosimetry heartbeat lost");
    else if (M.st.delivered_x10 >= M.st.target_cgy * 10) {
        M.st.beam_on = 0;
        set_state(ST_COMPLETE);
        evlog("dose complete: %d.%d cGy of %d cGy", M.st.delivered_x10 / 10,
             M.st.delivered_x10 % 10, M.st.target_cgy);
    }
}

static void watchdog(void)
{
    uint64_t t = now_ns();
    uint64_t lim = (uint64_t)HB_TIMEOUT_MS * 1000000ull;
    struct subsys *s[2] = { &M.tt, &M.dosi };
    const char *name[2] = { "turntable", "dosimetry" };

    for (int i = 0; i < 2; i++) {
        int fresh = s[i]->ever_seen && (t - s[i]->last_ns) < lim;
        if (s[i]->alive && !fresh) {
            s[i]->alive = 0;
            if (M.st.beam_on) {
                char why[64];
                snprintf(why, sizeof why, "%s missed heartbeat deadline", name[i]);
                trip(why);
            } else {
                evlog("%s heartbeat lost", name[i]);
            }
        }
    }
    check_beam();
    refresh_ready();
}

static void on_heartbeat(int rcvid, struct _msg_info *info, msg_heartbeat_t *hb)
{
    struct subsys *s = hb->role == ROLE_TURNTABLE ? &M.tt
                     : hb->role == ROLE_DOSIMETRY ? &M.dosi : NULL;
    if (!s) {
        MsgError(rcvid, EINVAL);
        return;
    }
    if (!s->alive)
        evlog("%s online", hb->role == ROLE_TURNTABLE ? "turntable" : "dosimetry");
    s->scoid     = info->scoid;
    s->last_ns   = now_ns();
    s->alive     = 1;
    s->ever_seen = 1;
    s->acked_gen = hb->acked_gen;

    if (hb->role == ROLE_TURNTABLE) {
        if (M.st.tt_pos != hb->position || M.st.tt_moving != hb->moving)
            M.st.seq++;
        M.st.tt_pos    = hb->position;
        M.st.tt_moving = hb->moving;
    } else {
        if (hb->acked_gen == M.st.gen && !M.reset_dose_pending)
            M.st.delivered_x10 = hb->dose_cgy_x10;
        if (hb->acked_gen == M.st.gen)
            M.reset_dose_pending = 0;
        M.chamber_ok = hb->chamber_ok;
        M.st.seq++;
    }

    check_beam();
    refresh_ready();

    hb_reply_t r = {
        .gen          = M.st.gen,
        .mode         = M.st.mode,
        .target_pos   = pos_for_mode(M.st.mode),
        .beam_on      = M.st.beam_on,
        .beam_current = M.st.beam_current,
        .reset_dose   = M.reset_dose_pending,
        .actual_pos   = M.st.tt_pos,
    };
    MsgReply(rcvid, EOK, &r, sizeof r);
}

static void cmd_beam(char *reply, size_t n)
{
    const char *why = NULL;
    if (M.st.state == ST_FAULT)          why = "fault latched, reset first";
    else if (M.st.beam_on)               why = "beam already on";
    else if (!M.st.mode)                 why = "no treatment mode";
    else if (M.st.target_cgy <= 0)       why = "no prescribed dose";
    else if (!M.tt.alive)                why = "turntable offline";
    else if (!M.dosi.alive)              why = "dosimetry offline";
    else if (M.tt.acked_gen != M.st.gen) why = "turntable has not confirmed the current prescription";
    else if (M.st.tt_moving)             why = "turntable still moving";
    else if (M.st.tt_pos != pos_for_mode(M.st.mode)) why = "turntable position does not match mode";
    else if (M.dosi.acked_gen != M.st.gen || M.reset_dose_pending)
                                         why = "dosimetry has not confirmed the current prescription";
    else if (!M.chamber_ok)              why = "ion chamber self-test failed";
    else if (M.st.beam_current != M.st.mode) why = "accelerator current does not match mode";

    if (why) {
        set_state(ST_REFUSED);
        evlog("BEAM REFUSED: %s", why);
        snprintf(reply, n, "REFUSED %s", why);
        return;
    }
    M.st.beam_on = 1;
    set_state(ST_BEAM);
    evlog("beam on: %s, %d cGy, gen %u", mode_name(M.st.mode), M.st.target_cgy, M.st.gen);
    snprintf(reply, n, "OK beam on");
}

static void on_command(int rcvid, msg_command_t *c)
{
    char reply[96] = "OK";
    char *t = c->text;
    t[sizeof c->text - 1] = 0;
    for (char *p = t; *p; p++)
        if (*p >= 'A' && *p <= 'Z') *p += 32;

    if (!strncmp(t, "mode ", 5)) {
        int m = t[5] == 'x' ? MODE_XRAY : t[5] == 'e' ? MODE_ELECTRON : 0;
        if (!m) {
            snprintf(reply, sizeof reply, "ERR mode x|e");
        } else if (M.st.beam_on) {
            snprintf(reply, sizeof reply, "REFUSED beam is on");
        } else {
            M.st.mode = m;
            M.st.beam_current = m;   /* derived from the mode, never cached */
            new_generation();
            evlog("prescription gen %u: mode %s", M.st.gen, mode_name(m));
        }
    } else if (!strncmp(t, "dose ", 5)) {
        int d = atoi(t + 5);
        if (d <= 0 || d > 1000) {
            snprintf(reply, sizeof reply, "ERR dose 1..1000 cGy");
        } else if (M.st.beam_on) {
            snprintf(reply, sizeof reply, "REFUSED beam is on");
        } else {
            M.st.target_cgy = d;
            new_generation();
            evlog("prescription gen %u: dose %d cGy", M.st.gen, d);
        }
    } else if (!strcmp(t, "beam")) {
        cmd_beam(reply, sizeof reply);
    } else if (!strcmp(t, "stop")) {
        if (M.st.beam_on) {
            M.st.beam_on = 0;
            set_state(ST_SETUP);
            evlog("beam stopped by operator");
        }
    } else if (!strcmp(t, "reset")) {
        M.st.beam_on = 0;
        M.st.mode = M.st.beam_current = MODE_NONE;
        M.st.target_cgy = 0;
        M.st.state = ST_IDLE;
        new_generation();
        set_state(ST_IDLE);
        evlog("reset, waiting for prescription");
    } else {
        snprintf(reply, sizeof reply, "ERR unknown command");
    }
    refresh_ready();
    MsgReply(rcvid, EOK, reply, strlen(reply) + 1);
}

static void on_pulse(struct _pulse *p)
{
    switch (p->code) {
    case PULSE_WATCHDOG:
        watchdog();
        break;
    case _PULSE_CODE_DISCONNECT: {
        int scoid = p->scoid;
        /* The kernel tells us a client process is gone. No polling. */
        if (scoid == M.tt.scoid && M.tt.alive) {
            M.tt.alive = 0;
            if (M.st.beam_on) trip("turntable process died");
            else evlog("turntable process died");
        } else if (scoid == M.dosi.scoid && M.dosi.alive) {
            M.dosi.alive = 0;
            if (M.st.beam_on) trip("dosimetry process died");
            else evlog("dosimetry process died");
        }
        if (scoid == M.tt.scoid) M.tt.scoid = -1;
        if (scoid == M.dosi.scoid) M.dosi.scoid = -1;
        ConnectDetach(scoid);
        refresh_ready();
        break;
    }
    case _PULSE_CODE_UNBLOCK:
        break;
    }
}

int main(void)
{
    struct sched_param sp = { .sched_priority = PRIO_INTERLOCK };
    if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) != EOK)
        fprintf(stderr, "interlockd: could not set SCHED_FIFO %d\n", PRIO_INTERLOCK);

    name_attach_t *att = name_attach(NULL, LINAC_NAME, 0);
    if (!att) {
        perror("name_attach");
        return 1;
    }

    /* Periodic watchdog pulse delivered to our own channel. */
    int self = ConnectAttach(0, 0, att->chid, _NTO_SIDE_CHANNEL, 0);
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, self, PRIO_INTERLOCK, PULSE_WATCHDOG, 0);
    timer_t tid;
    if (timer_create(CLOCK_MONOTONIC, &ev, &tid) == -1) {
        perror("timer_create");
        return 1;
    }
    struct itimerspec its = {
        .it_value    = { 0, WATCHDOG_PERIOD_MS * 1000000 },
        .it_interval = { 0, WATCHDOG_PERIOD_MS * 1000000 },
    };
    timer_settime(tid, 0, &its, NULL);

    M.t0_ns = now_ns();
    M.tt.scoid = M.dosi.scoid = -1;
    M.st.deadline_met = 1;
    evlog("interlockd up: channel '%s', SCHED_FIFO %d, watchdog %d ms",
         LINAC_NAME, PRIO_INTERLOCK, WATCHDOG_PERIOD_MS);

    for (;;) {
        linac_msg_t msg;
        struct _msg_info info;
        int rcvid = MsgReceive(att->chid, &msg, sizeof msg, &info);
        if (rcvid == -1)
            continue;
        if (rcvid == 0) {
            on_pulse(&msg.pulse);
            continue;
        }
        if (msg.type == _IO_CONNECT) {     /* name_open() handshake */
            MsgReply(rcvid, EOK, NULL, 0);
            continue;
        }
        switch (msg.type) {
        case MSG_HEARTBEAT:
            on_heartbeat(rcvid, &info, &msg.hb);
            break;
        case MSG_COMMAND:
            on_command(rcvid, &msg.cmd);
            break;
        case MSG_STATUS:
            MsgReply(rcvid, EOK, &M.st, sizeof M.st);
            break;
        default:
            MsgError(rcvid, ENOSYS);
        }
    }
}
