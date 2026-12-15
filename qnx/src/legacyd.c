/*
 * legacyd - the baseline: a single-loop controller in the style of a
 * 1980s accelerator, running on the same QNX target for comparison.
 *
 * SIMULATION ONLY. It deliberately reproduces a documented design flaw:
 *
 *   1. Entering a mode starts an 8 second "magnet setup" task that reads
 *      the mode ONCE to set the accelerator current.
 *   2. The turntable follows every edit on the operator screen at once.
 *   3. An edit made while setup is still running is shown on the screen
 *      and moves the turntable, but the setup task never re-reads it.
 *   4. The fire check only asks "is setup finished?", not "does the
 *      hardware agree with the prescription?".
 *
 * Fast operator: "mode x", "dose 200", edit to "mode e" within 8 s, wait,
 * "beam". The screen says ELECTRON, the turntable has no target in the
 * path, and the accelerator is still at X-ray current: a massive
 * overdose, reported as a cryptic MALFUNCTION and an under-read dose.
 *
 * interlockd gets exactly the same keystrokes and refuses or delivers the
 * correct dose, because every edit invalidates all confirmations.
 */
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <sys/iomsg.h>

#include "linac.h"

#define PULSE_TICK (_PULSE_CODE_MINAVAIL + 2)
#define MALFUNCTION_AFTER_MS 400

typedef union {
    uint16_t       type;
    struct _pulse  pulse;
    msg_command_t  cmd;
    msg_status_t   st;
} linac_msg_t;

static linac_status_t S;
static uint64_t t0, setup_done_at, tt_done_at, beam_started;
static int setup_running, tt_target, displayed_x10;

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void evlog(const char *fmt, ...)
{
    char line[LOG_LEN];
    va_list ap;
    int n = snprintf(line, sizeof line, "[%7.2f] ", (now_ms() - t0) / 1000.0);
    va_start(ap, fmt);
    vsnprintf(line + n, sizeof line - n, fmt, ap);
    va_end(ap);
    memmove(S.log[0], S.log[1], sizeof S.log[0] * (LOG_LINES - 1));
    strlcpy(S.log[LOG_LINES - 1], line, LOG_LEN);
    strlcpy(S.message, line + n, LOG_LEN);
    S.seq++;
    printf("legacyd: %s\n", line);
    fflush(stdout);
}

static void move_turntable(int pos)
{
    if (pos != S.tt_pos || S.tt_moving) {
        tt_target = pos;
        S.tt_moving = 1;
        tt_done_at = now_ms() + TT_MOVE_MS;
    }
}

static void tick(void)
{
    uint64_t t = now_ms();
    if (S.tt_moving && t >= tt_done_at) {
        S.tt_pos = tt_target;
        S.tt_moving = 0;
        S.seq++;
    }
    if (setup_running && t >= setup_done_at) {
        setup_running = 0;
        S.state = ST_READY;
        evlog("setup complete");
    }
    if (S.beam_on) {
        int rate = dose_rate_x10(S.beam_current, S.tt_pos);
        S.delivered_x10 += rate;
        /* The ion chamber saturates on the raw beam and under-reads. */
        displayed_x10 += rate == RATE_OVERDOSE_X10 ? 1 : rate;
        S.seq++;
        if (rate == RATE_OVERDOSE_X10 && t - beam_started >= MALFUNCTION_AFTER_MS) {
            S.beam_on = 0;
            S.state = ST_MALFUNCTION;
            evlog("MALFUNCTION 54  dose shown: %d.%d cGy", displayed_x10 / 10, displayed_x10 % 10);
        } else if (displayed_x10 >= S.target_cgy * 10) {
            S.beam_on = 0;
            S.state = ST_COMPLETE;
            evlog("treatment complete: %d.%d cGy", displayed_x10 / 10, displayed_x10 % 10);
        }
    }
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
        if (m && !S.beam_on) {
            S.mode = m;                       /* operator screen updates */
            move_turntable(pos_for_mode(m));  /* turntable follows the screen */
            if (!setup_running) {
                /* FLAW: the setup task samples the mode once. */
                S.beam_current = m;
                setup_running = 1;
                setup_done_at = now_ms() + LEGACY_SETUP_MS;
                S.state = ST_SETUP;
                evlog("mode %s, magnet setup started", mode_name(m));
            } else {
                evlog("mode edited to %s", mode_name(m));
            }
            S.delivered_x10 = displayed_x10 = 0;
        }
    } else if (!strncmp(t, "dose ", 5)) {
        int d = atoi(t + 5);
        if (d > 0 && d <= 1000 && !S.beam_on) {
            S.target_cgy = d;
            S.delivered_x10 = displayed_x10 = 0;
            evlog("dose %d cGy", d);
        }
    } else if (!strcmp(t, "beam")) {
        /* FLAW: only checks that setup finished. */
        if (setup_running || !S.mode || !S.target_cgy || S.beam_on) {
            evlog("not ready");
            snprintf(reply, sizeof reply, "REFUSED not ready");
        } else {
            S.beam_on = 1;
            S.state = ST_BEAM;
            beam_started = now_ms();
            evlog("beam on");
        }
    } else if (!strcmp(t, "stop")) {
        S.beam_on = 0;
    } else if (!strcmp(t, "reset")) {
        S.beam_on = 0;
        S.mode = S.beam_current = MODE_NONE;
        S.target_cgy = 0;
        S.delivered_x10 = displayed_x10 = 0;
        setup_running = 0;
        move_turntable(TT_FIELD_LIGHT);
        S.state = ST_IDLE;
        evlog("reset");
    }
    S.seq++;
    MsgReply(rcvid, EOK, reply, strlen(reply) + 1);
}

int main(void)
{
    name_attach_t *att = name_attach(NULL, LEGACY_NAME, 0);
    if (!att) {
        perror("name_attach");
        return 1;
    }
    int self = ConnectAttach(0, 0, att->chid, _NTO_SIDE_CHANNEL, 0);
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, self, 10, PULSE_TICK, 0);
    timer_t tid;
    timer_create(CLOCK_MONOTONIC, &ev, &tid);
    struct itimerspec its = {
        .it_value = { 0, HB_PERIOD_MS * 1000000 },
        .it_interval = { 0, HB_PERIOD_MS * 1000000 },
    };
    timer_settime(tid, 0, &its, NULL);

    t0 = now_ms();
    S.deadline_met = 1;
    S.tt_alive = S.dosi_alive = 1;
    evlog("legacyd up: single loop, no interlock");

    for (;;) {
        linac_msg_t msg;
        int rcvid = MsgReceive(att->chid, &msg, sizeof msg, NULL);
        if (rcvid == -1)
            continue;
        if (rcvid == 0) {
            if (msg.pulse.code == PULSE_TICK)
                tick();
            else if (msg.pulse.code == _PULSE_CODE_DISCONNECT)
                ConnectDetach(msg.pulse.scoid);
            continue;
        }
        if (msg.type == _IO_CONNECT) {
            MsgReply(rcvid, EOK, NULL, 0);
            continue;
        }
        if (msg.type == MSG_COMMAND)
            on_command(rcvid, &msg.cmd);
        else if (msg.type == MSG_STATUS)
            MsgReply(rcvid, EOK, &S, sizeof S);
        else
            MsgError(rcvid, ENOSYS);
    }
}
