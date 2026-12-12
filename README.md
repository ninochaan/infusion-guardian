# Infusion Guardian — a self-healing real-time infusion-pump controller for QNX 8.0

Infusion Guardian is a multi-process QNX 8.0 application that simulates the
control software of a medical infusion pump — and proves the two properties
QNX is chosen for in medical devices: **deterministic timing** and **fault
containment**.

A hard real-time control process meters the simulated dose. A supervisor
process watches it. When the controller misses its deadlines or dies —
which the included fault injector can force on demand — the supervisor
detects it and restarts it, and the system reports exactly how long
detection and recovery took. On a monolithic OS that failure is a hung
device; on QNX's microkernel it is a restarted component.

Built for the **QNX Global Hackathon** (Devpost), category
**Robotics & Medical**.

## Why QNX, specifically

This project is built from QNX-native mechanisms, not portable code with a
QNX label:

- **Native message passing** — timer pulses and inter-process messages
  (`MsgSend`/`MsgReceive`/`MsgDeliverEvent`) drive the control loop and the
  supervisor heartbeat.
- **Resource manager** — the pump is controlled through `/dev/infusion`, a
  standard QNX resource manager: any process can `open`/`read`/`write`/
  `devctl` it like a device file.
- **Microkernel process isolation** — the controller is an ordinary,
  restartable process; the supervisor survives its death and brings it
  back. No reboot, no lost supervisor state.
- **Real-time scheduling** — the control loop runs at fixed priority under
  `SCHED_FIFO` and continuously measures its own period jitter and
  deadline misses with `ClockCycles()`.

## Components

| Directory | Process | Role |
|---|---|---|
| `src/pumpctl/` | `pumpctl` | Periodic control loop; meters dose; jitter + deadline-miss instrumentation; registers the `/dev/infusion` resource manager (status reads, dose-rate control) |
| `src/guardian/` | `guardian` | Watchdog/supervisor: heartbeat monitoring, restart, recovery-latency log |
| `src/injector/` | `injector` | Fault-injection client: hang or kill the controller on command |
| `src/dashboard/` | `dashboard` | Terminal status display: dose, jitter histogram, fault/recovery events |
| `src/hello/` | `hello` | Pipeline smoke test: first program to run on the QEMU target |

## Build and run

**Toolchain:** QNX SDP 8.0 (`qcc`, GCC 12.2.0 cross toolchain), QNX
Everywhere non-commercial license.
**Target:** QEMU x86_64 (no hardware required). A Raspberry Pi 5
(aarch64le) build is a stretch goal; the SDP includes both sysroots.

```sh
source ~/qnx800/qnxsdp-env.sh   # or your SDP 8.0 install path
make                            # cross-compile all components (x86_64)
make image                      # build the QEMU disk image (mkqnximage, vm/local profile)
make run                        # boot in QEMU, serial console on stdio
```

Booting the image runs the scripted demo automatically at the end of
startup (`vm/local/snippets/post_start.custom`): the guardian starts,
spawns pumpctl, the dashboard shows steady state, the injector wedges
the control loop, the guardian detects the missing heartbeats and
restarts the controller with the delivered dose preserved, then the
injector kills the controller and it recovers again. On a live target
console the same steps are manual:

```sh
/data/bin/guardian /data/bin/pumpctl &
/data/bin/dashboard --once
/data/bin/injector hang      # wedge the loop -> guardian restarts it
/data/bin/injector kill      # kill the controller -> guardian restarts it
/data/bin/injector rate 40   # set dose rate (ml/h)
/data/bin/injector status    # status snapshot from /dev/infusion
```

> Note: developed and measured under QEMU (TCG emulation, no KVM), so
> absolute jitter figures are illustrative and relative — the functional
> behaviour (deadline accounting, detection, restart, recovery latency) is
> what the demo measures.

## Repository layout

```
.
├── Makefile               # top-level build (qcc), image + run targets
├── LICENSE                # Apache-2.0
├── README.md
├── vm/local/              # mkqnximage profile (snippets ship binaries + demo)
├── docs/
│   ├── ARCHITECTURE.md    # process model, message flow, fault model
│   └── CODELAB.md         # tutorial: self-healing RT service on QNX 8.0
├── scripts/
│   └── run-qemu.sh        # QEMU launch for the built image
└── src/
    ├── hello/             # pipeline smoke test
    ├── pumpctl/           # control loop + /dev/infusion resource manager
    ├── guardian/          # supervisor / watchdog
    ├── injector/          # fault injection client
    └── dashboard/         # terminal status display
```

## License

Apache-2.0 — see [LICENSE](LICENSE).
