# Infusion Guardian — architecture

## Process model

Four cooperating processes on the QNX microkernel. Only `pumpctl` is in
the dose path; everything else can fail without stopping it, and it can
fail without stopping the supervisor.

```
                heartbeat pulses / death notice
   ┌──────────┐ ───────────────────────────────► ┌────────────┐
   │ pumpctl  │                                  │  guardian  │
   │ (dose    │ ◄─────────────────────────────── │ supervisor │
   │  loop)   │        spawn / restart           └────────────┘
   └────┬─────┘                                        ▲
        │ registers                                    │ event log
        ▼                                              │
   /dev/infusion  (resource manager)                   │
        ▲                    ▲                         │
        │ write/devctl       │ read status             │
   ┌────┴─────┐        ┌─────┴──────┐                  │
   │ injector │        │ dashboard  │ ─────────────────┘
   └──────────┘        └────────────┘
```

## Control loop (pumpctl)

- Fixed-priority thread, `SCHED_FIFO`, period P (default 10 ms on QEMU).
- A QNX interval timer delivers a pulse to the loop's channel each
  period; the loop blocks in `MsgReceivePulse()` — no busy-waiting, no
  polling. Wake-up latency is the kernel's message-passing latency.
- Each iteration: meter one dose quantum; compute wake error
  `actual − expected` from `ClockCycles()`; update jitter statistics
  (max, histogram buckets, deadline-miss counter where a whole period
  is skipped or lateness reaches one full period); send a heartbeat pulse to the guardian.

## Resource manager (/dev/infusion)

Standard QNX resource manager (resmgr library) registered by pumpctl:

- `read` → status snapshot (`key=value` lines): state, generation, pid,
  rate, dose delivered, ticks, deadline misses, jitter mean/max and a
  six-bucket jitter histogram.
- `write` → commands: `rate <ml/h>`, `pause`, `resume`, plus the
  fault-injection commands `hang` and `kill` used by the injector.
- `devctl` (`DCMD_IG_STATUS`) → the same snapshot over the devctl path.

## Fault model and recovery (guardian)

Fault classes the demo exercises, all injected on command:

| Fault | Mechanism | Guardian response |
|---|---|---|
| Hang | pumpctl stops mid-period, heartbeats cease | detection window expires → kill + restart |
| Crash | pumpctl exits (`kill` fault) | heartbeat silence + child reaped → restart |
| Degraded | wake-up lateness beyond one period | counted as deadline misses in the jitter accounting; visible on the dashboard |

For every recovery the guardian logs **detection latency** (fault →
noticed) and **recovery latency** (fault → first on-time period of the
new worker). Those two numbers are the demo's closing frame: they are
the concrete, measurable form of "the device kept patients safe."

## Why this needs QNX (and not just POSIX threads on Linux)

- The supervisor/worker split only works because the microkernel keeps
  drivers and services as ordinary, killable, restartable processes —
  on a monolithic kernel the equivalent hang is in-kernel.
- The control surface is a resource manager in the pathname space, the
  idiomatic QNX device model — not a socket or a bespoke protocol.
- Scheduling and timing use QNX primitives end-to-end: FIFO priorities,
  timer pulses over native message passing, `ClockCycles()` accounting.

## Measurement honesty

Development runs under QEMU/TCG (no KVM on the build VM). Absolute
jitter numbers therefore reflect emulation, not silicon; the project
reports them as relative/functional evidence and says so in the README
and the submission text.
