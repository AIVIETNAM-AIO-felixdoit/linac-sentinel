<p align="center">
  <img src="docs/banner.jpg" alt="LINAC Sentinel" width="100%">
</p>

# LINAC Sentinel

**A simulated radiotherapy treatment controller on QNX 8.0 that refuses to fire on a stale confirmation and cuts the beam the moment a subsystem process dies, shown next to a legacy controller fed the same keystrokes.**

[![Live demo](https://img.shields.io/badge/demo-linac--sentinel.vercel.app-3ee6a8?style=flat-square)](https://linac-sentinel.vercel.app)
[![Video](https://img.shields.io/badge/video-YouTube-ff4a4a?style=flat-square)](https://youtu.be/Q4HGAwSGkQQ)
[![QNX SDP 8.0](https://img.shields.io/badge/QNX%20SDP-8.0-1f6feb?style=flat-square)](https://www.qnx.com/products/everywhere/)
[![Category](https://img.shields.io/badge/QNX%20Global%20Hackathon-Robotics%20%26%20Medical-f5b301?style=flat-square)](https://qnx.devpost.com)
[![License: MIT](https://img.shields.io/badge/license-MIT-lightgrey?style=flat-square)](LICENSE)

- **[Live demo](https://linac-sentinel.vercel.app)**: the 3D view replaying three runs recorded on a QNX 8.0 target, no install
- **[Demo video](https://youtu.be/Q4HGAwSGkQQ)**: under 3 minutes; the 3D scenes replay frames recorded from the QNX 8.0 target, the shell session is from the target itself
- **[Devpost submission](https://devpost.com/software/linac-sentinel)**: write-up and gallery
- **[Codelab](docs/CODELAB.md)**: crash detection with `name_attach()` and `_PULSE_CODE_DISCONNECT` on QNX 8.0
- Built from scratch during the **[QNX Global Hackathon](https://qnx.devpost.com)** (Devpost, November to December 2026)

> **Simulation only.** No real radiation equipment, no patients, not a medical device. The dose numbers are produced by a model in `linac.h`.

## The problem

Between 1985 and 1987 a radiotherapy machine gave at least six patients massive overdoses. One of the bugs was a race: a fast operator typed X-ray mode, then edited it to electron mode while an eight-second magnet setup task was still running. The screen showed the edit and the turntable moved, but the setup task had already read the mode, so the accelerator stayed at X-ray current with no target in the beam path. The machine reported a cryptic "Malfunction 54" and an almost zero dose.

The lessons are standard reading in safety engineering, but the failure shapes are still everywhere: a confirmation that was true a second ago, a sensor process that crashed and nobody noticed, a watchdog that polls too slowly. A treatment machine is a set of cooperating processes with hard deadlines, which is exactly what QNX is built for.

## What it does

Open the demo and you see two treatment rooms. Both controllers run on the same QNX 8.0 target and both receive exactly the same operator keystrokes. Press **Fast operator edit** (or open the "Race condition" replay) and the sequence `mode x`, `dose 200`, quick edit to `mode e`, `beam` plays out:

- The legacy controller waits for its setup flag, fires, and delivers **5125 cGy against a 200 cGy prescription** (x25.6) while its own screen shows 4.1 cGy and "MALFUNCTION 54".
- LINAC Sentinel first refuses the beam ("turntable has not confirmed the current prescription"), then, once every subsystem confirms generation 4, delivers **exactly 200.0 cGy**.

![Same keystrokes, two outcomes](docs/gallery/01-overdose-vs-interlock.png)

The second half of the demo is about software that fails while the beam is on:

- `slay dosimetry` mid-beam: the kernel delivers a disconnect pulse and interlockd forces the beam off. Recorded run: beam off at 189 of 800 cGy.
- `SIGSTOP dosimetry` mid-beam (a hang, not a crash): the 5 ms watchdog pulse sees the missed heartbeat deadline and trips the beam.
- `slay turntable`: same path, different subsystem.

On the target itself the machine is a file. Any shell is an operator console:

```
# echo "mode x; dose 200" > /dev/linac; sleep 2; echo beam > /dev/linac; cat /dev/linac
LINAC Sentinel (simulation only)
state      BEAM ON
mode       X-RAY   accelerator current X-RAY
turntable  X-RAY TARGET   CONFIRMED
dosimetry  CONFIRMED
...
# slay dosimetry; cat /dev/linac | tail -1
[  13.59] TRIP: dosimetry process died - beam forced off
```

The full captured session is in [docs/qnx-session.txt](docs/qnx-session.txt).

## How it works

```mermaid
flowchart LR
    subgraph QNX 8.0 target
        TT[turntable<br/>prio 30] -- MsgSend heartbeat --> IL
        DS[dosimetry<br/>prio 30] -- MsgSend heartbeat --> IL
        FS[linacfs<br/>/dev/linac] -- MsgSend command --> IL
        BR[bridge<br/>prio 9, HTTP/SSE] -- MsgSend status/command --> IL
        BR -- MsgSend --> LG[legacyd<br/>single loop]
        K((kernel)) -. _PULSE_CODE_DISCONNECT .-> IL
        T((timer)) -. 5 ms pulse, prio 50 .-> IL
        IL[interlockd<br/>SCHED_FIFO 50<br/>name 'linac-sentinel']
    end
    BR -- Server-Sent Events --> UI[3D view<br/>React + Three.js]
```

Every arrow into interlockd lands on one channel, and one SCHED_FIFO thread handles them in order. There is no shared memory and no lock in the safety path.

The rule that fixes the race lives in [`interlockd.c`](qnx/src/interlockd.c). Every prescription edit increments a generation number (`new_generation()`). Subsystems report the generation they last acted on in each heartbeat. `cmd_beam()` refuses unless the turntable and dosimetry have both confirmed the current generation, the turntable is not moving and sits in the position the mode needs, and the accelerator current was derived from the current mode. While the beam is on, `check_beam()` re-checks those invariants on every heartbeat and every watchdog tick.

Subsystems never get commands pushed to them. They learn their setpoints from the reply to their own heartbeat, so send, receive and reply always flow toward interlockd and the priority graph cannot form a cycle.

### QNX features used, and where

| QNX feature | Where | What it does here |
|---|---|---|
| Native message passing (`MsgSend`, `MsgReceive`, `MsgReply`) | all of `qnx/src/` | heartbeats, commands, status, with setpoints returned in the reply |
| `name_attach()` / `name_open()` | `interlockd.c`, `legacyd.c`, clients | services `linac-sentinel` and `linac-legacy` under `/dev/name/local` |
| `_PULSE_CODE_DISCONNECT` | `interlockd.c` `on_pulse()` | the kernel tells interlockd a client process died; the beam trips without polling |
| Timer pulses (`timer_create` + `SIGEV_PULSE_INIT`) | `interlockd.c` `main()` | 5 ms watchdog delivered as a priority 50 pulse on the same channel |
| SCHED_FIFO priority and priority inheritance | `interlockd.c`, `start.sh` | interlockd at FIFO 50, subsystems at 30, UI bridge at 9; `pidin` shows interlockd running at the sender's priority while it serves a message |
| Resource manager (`resmgr_attach`, `iofunc_*`) | `linacfs.c` | `/dev/linac`: `cat` for status, `echo` for commands |
| `ClockCycles()` + `SYSPAGE_ENTRY(qtime)` | `interlockd.c` `trip()` | times the beam-off path against a deadline; the UI shows only PASS or FAIL |
| `slay`, `pidin`, `on -p` | `start.sh`, `bridge.c` | fault injection and process priorities on the target |
| `qcc -Vgcc_ntox86_64`, `mkqnximage` | `qnx/Makefile`, setup below | build and the QEMU system image |

## Judging criteria

**Technological implementation.** About 1,300 lines of C across six QNX processes, built with `qcc` from QNX SDP 8.0 and run on a QEMU x86_64 image made with `mkqnximage`. The demo frames come from that target, not from a mock. Fault injection uses real `slay` and `SIGSTOP` against real processes.

**Design.** One screen tells the story: the same keys go to both machines, mismatches are flagged row by row (operator screen, accelerator current, what is in the beam path), and the dose readout turns red with the overdose ratio. The hosted demo replays recorded runs so anyone can see it without a QNX license; run locally and the same page drives the live target.

**Potential impact.** Radiotherapy, infusion pumps and surgical robots share the same shape: a few cooperating processes, a hazardous actuator, and a need to know within milliseconds that a peer is gone. Sentinel shows two patterns that carry over directly: invalidate every confirmation on every edit, and let the microkernel report process death instead of polling for it.

**Innovation.** The project uses a famous historical failure as a test oracle. The legacy controller is not a strawman, it is a faithful model of the documented flaw running on the same OS, so the difference in outcome comes from the architecture, not the platform.

## What is real and what is simulated

| Part | Status |
|---|---|
| QNX 8.0 target, processes, message passing, pulses, resource manager, priorities | Real, running in QEMU x86_64 |
| Process crash and hang during a beam | Real (`slay`, `SIGSTOP`) |
| Turntable motion, accelerator, ion chamber, dose | Simulated by the model in `qnx/include/linac.h` |
| Legacy controller | A model of the documented 1980s design flaw, not original code |
| Hosted demo | Replays frames recorded from the QNX target with `scripts/record.sh` |

## Build and run

Tested with QNX SDP 8.0 (gcc 12.2.0 via `qcc`), target **QEMU x86_64** built with `mkqnximage`, host Ubuntu 22.04 under WSL2 on Windows 11. The code has no x86-specific parts; `make ARCH=aarch64le` builds for a Raspberry Pi but I have not run it on one.

1. Get QNX SDP 8.0 through [QNX Everywhere](https://www.qnx.com/products/everywhere/) and install it with QNX Software Center, then `source ~/qnx800/qnxsdp-env.sh`.
2. Build and boot a QEMU target (KVM recommended; needs `qemu-system-x86`, `bridge-utils`, `libvirt-daemon-system`):
   ```bash
   mkdir -p ~/qnxvm && cd ~/qnxvm
   mkqnximage --type=qemu --arch=x86_64 --graphics=no --ssh-ident=$HOME/.ssh/id_ed25519.pub --run=-h
   mkqnximage --getip          # e.g. 192.168.122.207
   ```
3. Build with `qcc`, copy to the target and start every process:
   ```bash
   git clone https://github.com/AIVIETNAM-AIO-felixdoit/linac-sentinel && cd linac-sentinel
   scripts/deploy.sh 192.168.122.207          # make + scp + qnx/target/start.sh
   ```
   You should see six processes and the first `cat /dev/linac`.
4. Drive it from the target shell (`ssh root@<ip>`):
   ```bash
   echo "mode x; dose 200" > /dev/linac
   echo beam > /dev/linac
   cat /dev/linac
   slay dosimetry          # watch the trip in /dev/linac
   ```
5. Optional 3D view against the live target:
   ```bash
   scripts/relay.sh 192.168.122.207 &        # localhost:8080 -> target bridge
   cd web && npm install && npm run dev       # open http://localhost:5173
   ```
   With no bridge reachable, the page falls back to the recorded replays in `web/public/replay/`.

No QNX files, headers or binaries are included in this repository, only source, the buildfile-free start script and host scripts.

## Results

Scenarios run on the QEMU target; each row is a recorded run in `web/public/replay/`.

| Scenario | Legacy controller | LINAC Sentinel |
|---|---|---|
| `mode x`, `dose 200`, edit to `mode e` inside the setup window, `beam` | fires; 5125.0 cGy delivered, 4.1 cGy shown, MALFUNCTION 54 | refuses while unconfirmed, then delivers 200.0 cGy in electron mode |
| `slay dosimetry` during an 800 cGy beam | n/a (single loop) | trip on kernel disconnect pulse, beam off at 189.0 cGy, deadline PASS |
| `SIGSTOP dosimetry` during an 800 cGy beam | n/a | trip on missed heartbeat deadline, beam off at 190.0 cGy, deadline PASS |
| `beam` with dosimetry offline | n/a | refused: "dosimetry offline" |

Timing is reported only as pass or fail against `TRIP_DEADLINE_US`. QEMU on a laptop is not a stable timing reference, and the QNX non-commercial license restricts publishing benchmark figures, so no latency numbers are published here.

## Problems I hit

The first build failed because I named my message union `msg_t`, which QNX already defines in `sys/types.h` for message passing, and my logging helper `logf` collided with the math builtin. Renamed both.

Fault recovery looked flaky: after a `recover`, the restarted subsystems sometimes missed a heartbeat. `pidin` showed they had inherited the bridge's priority 9 because the bridge spawned them, so UI streaming could preempt them. They now start with `on -p 30`. The same `pidin` output also showed interlockd running at 30 instead of 50 while serving a heartbeat, which is QNX priority inheritance doing its job; the watchdog pulse still arrives at 50.

Deploying over running binaries failed with "Resource busy", and one `slay` call with several names only stopped the first, so an old bridge kept running. `deploy.sh` now stops each process by name before copying.

## Limitations

- One QEMU target only. Not run on a Raspberry Pi or on real hardware.
- The dose model is deliberately simple: two dose rates and a saturating chamber.
- interlockd itself is a single point of failure. A real design would run a second, diverse monitor (or hardware interlock) that also cuts the beam if interlockd stops sending its own heartbeat.
- The bridge has no authentication. It is meant for a lab network.

## Credits

Built on QNX SDP 8.0 under the QNX non-commercial license. Web view uses React, Three.js, react-three-fiber, drei, postprocessing, Tailwind CSS and Vite. The historical background follows N. Leveson and C. Turner, "An Investigation of the Therac-25 Accidents", IEEE Computer, 1993.

QNX is a trademark of BlackBerry Limited. This project is not affiliated with or endorsed by BlackBerry or QNX.

Released under the [MIT License](LICENSE).
