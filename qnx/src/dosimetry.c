/*
 * dosimetry - simulated ion chamber + dose integrator.
 *
 * SIMULATION ONLY. While interlockd reports the beam on, integrates dose
 * at the rate the physical beam path would produce (see dose_rate_x10 in
 * linac.h) and reports the total in every heartbeat.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>

#include "linac.h"

int main(void)
{
    int coid;
    while ((coid = name_open(LINAC_NAME, 0)) == -1) {
        fprintf(stderr, "dosimetry: waiting for interlockd\n");
        sleep(1);
    }

    int dose = 0;
    uint32_t acked = 0;
    hb_reply_t r = { 0 };
    struct timespec period = { 0, HB_PERIOD_MS * 1000000 };

    for (;;) {
        if (r.beam_on)
            dose += dose_rate_x10(r.beam_current, r.actual_pos);

        msg_heartbeat_t hb = {
            .type = MSG_HEARTBEAT, .role = ROLE_DOSIMETRY,
            .acked_gen = acked, .dose_cgy_x10 = dose, .chamber_ok = 1,
        };
        if (MsgSend(coid, &hb, sizeof hb, &r, sizeof r) == -1) {
            fprintf(stderr, "dosimetry: interlockd gone (%s), reconnecting\n", strerror(errno));
            name_close(coid);
            while ((coid = name_open(LINAC_NAME, 0)) == -1)
                sleep(1);
            memset(&r, 0, sizeof r);
            continue;
        }
        if (r.reset_dose || r.gen != acked) {
            if (r.reset_dose)
                dose = 0;
            acked = r.gen;
        }
        nanosleep(&period, NULL);
    }
}
