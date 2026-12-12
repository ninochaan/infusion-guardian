# Codelab: build a self-healing real-time service on QNX 8.0

A hands-on walkthrough of the three QNX mechanisms Infusion Guardian is
built from: timer pulses for a periodic loop, a resource manager as the
control surface, and a supervisor that restarts a wedged worker. Every
step uses code from this repository; file and function names are given
so you can read along.

## What you need

- QNX SDP 8.0 (the free QNX Everywhere license is enough), Linux host
- `qemu-system-x86_64` for the target (no hardware required)
- This repo, cloned

```sh
source ~/qnx800/qnxsdp-env.sh   # your SDP install path
make                            # cross-compiles all five binaries
make image                      # mkqnximage disk image
make run                        # boots QEMU, demo runs at startup
```

## Step 1: a periodic loop driven by pulses, not polling

In `src/pumpctl/pumpctl.c`, `control_thread()` creates a channel, then
an interval timer whose event is a pulse:

```c
int chid = ChannelCreate(0);
int coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
SIGEV_PULSE_INIT(&ev, coid, 30, _PULSE_CODE_MINAVAIL, 0);
timer_create(CLOCK_MONOTONIC, &ev, &timer);
timer_settime(timer, 0, &its, NULL);   // 10 ms interval
```

The loop blocks in `MsgReceivePulse()`. There is no `sleep` and no
busy-wait: wake-up latency is the kernel's message delivery latency.
The thread runs `SCHED_FIFO` at priority 30, so once the pulse lands it
preempts ordinary work. Each tick compares `ClockCycles()` against the
expected wake time and records the difference as jitter (mean, max,
histogram) plus a deadline-miss counter. Measuring your own loop is
the habit that separates "real-time" as a claim from real-time as data.

## Step 2: expose the service as a resource manager

`resmgr_thread()` in the same file registers `/dev/infusion` with the
resmgr library (`dispatch_create`, `iofunc_func_init`,
`resmgr_attach`). Three handlers do all the work:

- `io_read()` returns a `key=value` status snapshot, so `cat
  /dev/infusion` just works.
- `io_write()` parses text commands (`rate 40`, `pause`, `hang`, ...).
- `io_devctl()` answers `DCMD_IG_STATUS` with the same snapshot.

The payoff: any process controls the pump with plain `open`/`read`/
`write` - no socket protocol to design, version, or secure. The
`injector` and `dashboard` programs are each under 120 lines because
of this.

## Step 3: supervise with heartbeats, restart on silence

`src/guardian/guardian.c` registers the name `infusion/guardian` with
`name_attach()`. pumpctl `name_open()`s it and sends a heartbeat pulse
every 100 ms; the pulse value carries the delivered dose in
microlitres. A 50 ms check timer pulses the guardian's own channel; if
no heartbeat has arrived for 450 ms the guardian declares a fault,
kills the wedged controller if it is still alive, and respawns it with
the last known dose as a seed argument - so a restart does not lose
delivered-dose state. When the new generation's first heartbeat lands,
the guardian logs the fault-to-recovery latency.

This only works because the controller is an ordinary process. On a
monolithic kernel the equivalent wedged driver is in-kernel and the
recovery is a reboot. On QNX it is `kill` + `fork`/`exec`.

## Step 4: inject faults and watch recovery

Boot the image (`make run`) and the scripted demo in
`vm/local/snippets/post_start.custom` runs the whole story: steady
state, `injector hang`, detection, restart, `injector kill`, restart,
final status. Or drive it yourself on the target console:

```sh
/data/bin/guardian /data/bin/pumpctl &
/data/bin/dashboard --once
/data/bin/injector hang
sleep 2; /data/bin/dashboard --once   # generation incremented, dose kept
```

## Exercises

1. Change `IG_PERIOD_MS` in `src/common/ig.h` to 1 ms and watch the
   jitter histogram and deadline misses under QEMU.
2. Tighten `IG_HB_TIMEOUT_MS` until normal scheduling noise triggers
   false restarts; that boundary is your real detection budget.
3. Add a `write "occlusion"` command that pauses dosing and raises the
   state to `alarm` in the status snapshot.

## Honesty note

QEMU without KVM is TCG emulation: absolute jitter numbers reflect the
emulator, not silicon. The functional behaviour - deadline accounting,
detection, restart, dose preservation - is what transfers to hardware.
