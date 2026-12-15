/*
 * linac.h - message protocol shared by every LINAC Sentinel process.
 *
 * SIMULATION ONLY. Nothing here drives real radiotherapy hardware.
 *
 * Topology (all on one QNX 8.0 target):
 *
 *   turntable --MsgSend heartbeat--> \
 *   dosimetry --MsgSend heartbeat-->  interlockd  (name "linac-sentinel")
 *   linacfs   --MsgSend command  --> /   ^
 *   bridge    --MsgSend status   -------/
 *
 *   legacyd   (name "linac-legacy") is the single-loop baseline controller
 *             that reproduces the 1980s race condition for comparison.
 *
 * Subsystems learn their setpoints from the reply to their own heartbeat,
 * so interlockd never blocks on a subsystem (send-receive-reply only flows
 * towards the server, which keeps the priority graph acyclic).
 */
#ifndef LINAC_H
#define LINAC_H

#include <stdint.h>
#include <sys/iomsg.h>

#define LINAC_NAME   "linac-sentinel"
#define LEGACY_NAME  "linac-legacy"

/* Message types live above the resource-manager range. */
enum {
    MSG_HEARTBEAT = _IO_MAX + 0x100,
    MSG_COMMAND,
    MSG_STATUS,
};

enum role { ROLE_TURNTABLE = 1, ROLE_DOSIMETRY = 2 };

/* Treatment modes. */
enum mode { MODE_NONE = 0, MODE_XRAY = 1, MODE_ELECTRON = 2 };

/* Turntable positions: what sits in the beam path. */
enum ttpos {
    TT_FIELD_LIGHT = 0, /* mirror + light, beam must never fire here  */
    TT_XRAY        = 1, /* tungsten target + flattening filter        */
    TT_ELECTRON    = 2, /* scanning magnets, no target                */
};

/* Machine states, shared by both controllers so the UI can compare. */
enum mstate {
    ST_IDLE = 0,     /* waiting for prescription                   */
    ST_SETUP,        /* subsystems moving to the prescription      */
    ST_READY,        /* every subsystem confirmed, beam may fire   */
    ST_BEAM,         /* beam on                                    */
    ST_COMPLETE,     /* prescribed dose delivered                  */
    ST_REFUSED,      /* fire request refused by the interlock      */
    ST_FAULT,        /* safety trip, beam forced off               */
    ST_MALFUNCTION,  /* legacy only: cryptic error after overdose  */
};

/* Subsystem -> interlockd, every HB_PERIOD_MS. */
typedef struct {
    uint16_t type;          /* MSG_HEARTBEAT */
    uint16_t role;          /* enum role */
    uint32_t acked_gen;     /* prescription generation this report is for */
    int32_t  position;      /* turntable: enum ttpos */
    int32_t  moving;        /* turntable: 1 while rotating */
    int32_t  dose_cgy_x10;  /* dosimetry: integrated dose, 0.1 cGy units */
    int32_t  chamber_ok;    /* dosimetry: ion chamber self-test */
} msg_heartbeat_t;

/* interlockd -> subsystem, in the reply to a heartbeat. */
typedef struct {
    uint32_t gen;           /* current prescription generation */
    int32_t  mode;          /* enum mode */
    int32_t  target_pos;    /* enum ttpos the turntable must reach */
    int32_t  beam_on;       /* 1 while the beam is enabled */
    int32_t  beam_current;  /* enum mode the accelerator current is set for */
    int32_t  reset_dose;    /* dosimetry: zero the integrator */
    int32_t  actual_pos;    /* dosimetry: what the turntable last reported */
} hb_reply_t;

/* Operator command, text such as "mode x", "dose 200", "beam", "reset". */
typedef struct {
    uint16_t type;          /* MSG_COMMAND */
    uint16_t zero;
    char     text[64];
} msg_command_t;

typedef struct {
    uint16_t type;          /* MSG_STATUS */
    uint16_t zero;
} msg_status_t;

#define LOG_LINES 6
#define LOG_LEN   80

/* Snapshot returned by both controllers for MSG_STATUS. */
typedef struct {
    int32_t  state;          /* enum mstate */
    int32_t  mode;           /* mode shown on the operator screen */
    int32_t  beam_current;   /* mode the accelerator is actually set for */
    int32_t  tt_pos;         /* turntable position actually in the beam */
    int32_t  tt_moving;
    int32_t  target_cgy;     /* prescribed dose */
    int32_t  delivered_x10;  /* delivered dose, 0.1 cGy */
    int32_t  beam_on;
    uint32_t gen;
    int32_t  tt_alive;       /* subsystem heartbeats fresh */
    int32_t  dosi_alive;
    int32_t  tt_acked;       /* subsystem confirmed current gen */
    int32_t  dosi_acked;
    int32_t  faults;         /* number of safety trips so far */
    int32_t  deadline_met;   /* last trip shut the beam within the deadline */
    uint32_t seq;            /* increments on every change, for the UI */
    char     message[LOG_LEN];
    char     log[LOG_LINES][LOG_LEN];
} linac_status_t;

/* Timing budget, simulation scale. */
#define HB_PERIOD_MS        10   /* subsystem heartbeat period            */
#define HB_TIMEOUT_MS       40   /* missed heartbeats before a trip       */
#define WATCHDOG_PERIOD_MS   5   /* interlockd timer pulse period         */
#define TRIP_DEADLINE_US  1000   /* fault -> beam off must be faster      */
#define TT_MOVE_MS        1600   /* turntable rotation time               */
#define LEGACY_SETUP_MS   8000   /* legacy magnet setup window            */

/* Simulated dose rates, 0.1 cGy per HB period. */
#define RATE_NORMAL_X10     10   /* 100 cGy/s                              */
#define RATE_OVERDOSE_X10 1250   /* X-ray current with no target: 125x     */

static inline const char *mode_name(int m)
{
    return m == MODE_XRAY ? "X-RAY" : m == MODE_ELECTRON ? "ELECTRON" : "-";
}

static inline const char *pos_name(int p)
{
    return p == TT_XRAY ? "X-RAY TARGET" : p == TT_ELECTRON ? "ELECTRON SCAN" : "FIELD LIGHT";
}

static inline int pos_for_mode(int m)
{
    return m == MODE_XRAY ? TT_XRAY : m == MODE_ELECTRON ? TT_ELECTRON : TT_FIELD_LIGHT;
}

/* Dose rate for what is physically in the beam path. */
static inline int dose_rate_x10(int current, int pos)
{
    if (current == MODE_XRAY && pos != TT_XRAY)
        return RATE_OVERDOSE_X10;   /* raw high-current beam, no target */
    return RATE_NORMAL_X10;
}

#endif
