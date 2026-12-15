/*
 * turntable - simulated beam-path turntable (target / scan magnets / light).
 *
 * SIMULATION ONLY. Sends a heartbeat to interlockd every HB_PERIOD_MS and
 * learns its setpoint from the reply. A move takes TT_MOVE_MS; the
 * turntable only confirms a prescription generation once it has arrived
 * at the position that generation asks for.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>

#include "linac.h"

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int main(void)
{
    int coid;
    while ((coid = name_open(LINAC_NAME, 0)) == -1) {
        fprintf(stderr, "turntable: waiting for interlockd\n");
        sleep(1);
    }

    int pos = TT_FIELD_LIGHT, moving = 0, target = TT_FIELD_LIGHT;
    uint32_t acked = 0, want_gen = 0;
    uint64_t move_done = 0;
    struct timespec period = { 0, HB_PERIOD_MS * 1000000 };

    for (;;) {
        if (moving && now_ms() >= move_done) {
            pos = target;
            moving = 0;
            acked = want_gen;
        }

        msg_heartbeat_t hb = {
            .type = MSG_HEARTBEAT, .role = ROLE_TURNTABLE,
            .acked_gen = acked, .position = pos, .moving = moving,
        };
        hb_reply_t r;
        if (MsgSend(coid, &hb, sizeof hb, &r, sizeof r) == -1) {
            fprintf(stderr, "turntable: interlockd gone (%s), reconnecting\n", strerror(errno));
            name_close(coid);
            while ((coid = name_open(LINAC_NAME, 0)) == -1)
                sleep(1);
            continue;
        }

        if (r.gen != want_gen) {
            want_gen = r.gen;
            if (r.target_pos != pos || moving) {
                target = r.target_pos;
                moving = 1;
                move_done = now_ms() + TT_MOVE_MS;
            } else {
                acked = want_gen;   /* already there */
            }
        }
        nanosleep(&period, NULL);
    }
}
