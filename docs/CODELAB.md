# Codelab: know the instant a process dies on QNX 8.0

**What you build:** a server that learns about a crashed client from the kernel itself, without polling, plus a watchdog that catches a client that hangs instead of crashing. Both arrive as pulses on the same channel, so a single thread can react to them in order.

**Time:** about 30 minutes. **You need:** QNX SDP 8.0 installed on a Linux host (`source ~/qnx800/qnxsdp-env.sh`) and a QNX target you can `ssh` into. A QEMU image from `mkqnximage` is enough.

This is the pattern [LINAC Sentinel](../README.md) uses to cut a simulated radiotherapy beam when its dosimetry process dies. Here it is stripped to the parts you can reuse.

## 1. Why not just poll?

The usual way to notice a dead peer is a timeout: "no heartbeat for 500 ms, assume it's gone". That works, but your reaction time is the timeout, and the timeout has to be generous enough not to fire on a slow but healthy peer.

On QNX, a client talks to a server through a connection to the server's channel. When the client process dies, the kernel tears that connection down, and if the channel asked for it, the kernel sends the server a `_PULSE_CODE_DISCONNECT` pulse straight away. A crash is reported as an event, not inferred from silence.

You still need a timeout for the other failure: a client that is alive but stuck. So you end up with two detectors, and on QNX both can be pulses on one channel.

## 2. The server: one channel, three kinds of input

Create `server.c`:

```c
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <sys/iomsg.h>

#define SERVICE        "codelab-server"
#define MSG_HEARTBEAT  (_IO_MAX + 0x100)
#define PULSE_WATCHDOG (_PULSE_CODE_MINAVAIL + 1)
#define TIMEOUT_MS     40

typedef union {
    uint16_t      type;
    struct _pulse pulse;
} msg_u;

static int      client_scoid = -1;
static uint64_t last_hb_ms;
static int      alive;

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0);   /* line-buffered, even into a log file */

    /* name_attach() creates the channel with _NTO_CHF_DISCONNECT set,
     * which is what makes the kernel send us disconnect pulses. */
    name_attach_t *att = name_attach(NULL, SERVICE, 0);
    if (!att) { perror("name_attach"); return 1; }

    /* A periodic timer that delivers a pulse to our own channel. */
    int self = ConnectAttach(0, 0, att->chid, _NTO_SIDE_CHANNEL, 0);
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, self, 50, PULSE_WATCHDOG, 0);
    timer_t tid;
    timer_create(CLOCK_MONOTONIC, &ev, &tid);
    struct itimerspec its = { { 0, 5000000 }, { 0, 5000000 } };   /* 5 ms */
    timer_settime(tid, 0, &its, NULL);

    printf("server: waiting on '%s'\n", SERVICE);
    for (;;) {
        msg_u msg;
        struct _msg_info info;
        int rcvid = MsgReceive(att->chid, &msg, sizeof msg, &info);
        if (rcvid == -1) continue;

        if (rcvid == 0) {                       /* a pulse */
            if (msg.pulse.code == _PULSE_CODE_DISCONNECT) {
                if (msg.pulse.scoid == client_scoid && alive) {
                    alive = 0;
                    printf("server: client DIED (kernel disconnect pulse)\n");
                }
                ConnectDetach(msg.pulse.scoid);  /* release the server side */
            } else if (msg.pulse.code == PULSE_WATCHDOG) {
                if (alive && now_ms() - last_hb_ms > TIMEOUT_MS) {
                    alive = 0;
                    printf("server: client HUNG (missed heartbeat deadline)\n");
                }
            }
            continue;
        }

        if (msg.type == _IO_CONNECT) {          /* name_open() handshake */
            MsgReply(rcvid, EOK, NULL, 0);
            continue;
        }
        if (msg.type == MSG_HEARTBEAT) {
            if (!alive) printf("server: client online\n");
            client_scoid = info.scoid;          /* remember who it is */
            last_hb_ms   = now_ms();
            alive        = 1;
            MsgReply(rcvid, EOK, NULL, 0);
            continue;
        }
        MsgError(rcvid, ENOSYS);
    }
}
```

Three things to notice:

1. `name_attach()` registers `/dev/name/local/codelab-server` and gives you a channel that already has disconnect notification turned on.
2. `info.scoid` from `MsgReceive()` identifies the client's connection. The disconnect pulse carries the same value in `pulse.scoid`, which is how you know *which* client died.
3. You must `ConnectDetach()` the scoid from a disconnect pulse, or the server-side connection object leaks.

## 3. The client: a heartbeat every 10 ms

Create `client.c`:

```c
#include <stdio.h>
#include <time.h>
#include <unistd.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <sys/iomsg.h>

#define SERVICE       "codelab-server"
#define MSG_HEARTBEAT (_IO_MAX + 0x100)

int main(void)
{
    int coid;
    while ((coid = name_open(SERVICE, 0)) == -1) sleep(1);
    uint16_t hb = MSG_HEARTBEAT;
    struct timespec period = { 0, 10000000 };   /* 10 ms */
    for (;;) {
        MsgSend(coid, &hb, sizeof hb, NULL, 0);
        nanosleep(&period, NULL);
    }
}
```

## 4. Build

```bash
source ~/qnx800/qnxsdp-env.sh
qcc -Vgcc_ntox86_64 -o server server.c
qcc -Vgcc_ntox86_64 -o client client.c
```

For a Raspberry Pi target, use `-Vgcc_ntoaarch64le`.

## 5. Run it and break it

Copy both to the target and start them:

```bash
scp -O server client root@<target-ip>:/tmp/
ssh root@<target-ip>
cd /tmp && ./server &
./client &
```

You should see `server: client online`. Now kill the client:

```bash
slay client
```

The server prints `client DIED (kernel disconnect pulse)` immediately. Nothing waited for a timeout.

Start the client again, then freeze it instead of killing it:

```bash
./client &
slay -s SIGSTOP client
```

This time the connection is still open, so there is no disconnect pulse. Within one or two watchdog ticks after the 40 ms deadline the server prints `client HUNG (missed heartbeat deadline)`. Resume it with `slay -s SIGCONT client` and it comes back online.

## 6. Make the reaction fast and predictable

Two details matter once this guards something real:

- **Give the watchdog pulse a high priority.** The `50` in `SIGEV_PULSE_INIT` is the priority the server thread runs at while it handles that pulse. When the server receives a *message*, QNX instead runs it at the sender's priority (priority inheritance). Run `pidin -f anp` while the client is busy and you will see the server at the client's priority between watchdog ticks. That is intended: low-priority clients can't make the server preempt more important work, but the watchdog always runs at 50.
- **Keep everything on one channel.** Heartbeats, commands, timer pulses and disconnect pulses are all serialised by `MsgReceive()`. You never need a lock around the "is it alive?" state, because only one thread ever touches it.

## 7. Where to go next

- Look at `interlockd.c` in this repo to see the same loop guarding a beam: `on_pulse()` handles the disconnect, `watchdog()` handles the hang, and `trip()` turns the beam off.
- Add a second client and store `scoid` per role, as LINAC Sentinel does for its turntable and dosimetry processes.
- Read about `_NTO_CHF_COID_DISCONNECT` and `_NTO_CHF_UNBLOCK` in the `ChannelCreate()` documentation for the other notifications a channel can request.
