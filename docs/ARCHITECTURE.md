# HelioQNX architecture

## The problem

A PV array is a set of series strings feeding one inverter. Each string
produces a current that should track its neighbours, because they see the
same sun. When one string loses 15% of its current and the others do not, that
string has a physical fault: a cracked connector, a failed bypass diode,
soiling, a shadow that moved. The fault is invisible in the array's total
output, and it is expensive: a string running at 85% for a year is a year of
lost generation.

Detecting it needs three things a general-purpose OS makes awkward:

1. Sampling on a schedule that does not drift, so the baseline is comparable
   across months.
2. A detection path that is not starved by the rest of the system.
3. An alert that reaches a human interface without the interface polling for
   it, because a dashboard that polls is a dashboard that adds latency and CPU
   load in proportion to how often you want to know.

## Processes

### helio_acq

Owns the sensor. Runs `SCHED_FIFO` at priority 21, above the core and far
above the dashboard. Its timer is a POSIX timer on `CLOCK_MONOTONIC` whose
expiry is delivered as a pulse to the process's own channel, so the wake-up
path is kernel timer -> pulse -> `MsgReceivePulse()` and nothing else.

Each tick: read the sample, `MsgSend()` it to the core, block until the reply.
Blocking rather than queueing is deliberate. If the core is late the
acquisition process slows down and its jitter counter shows it; nothing
silently accumulates in a queue and nothing is dropped without a trace.

Jitter is computed against an expected tick time, not against the previous
tick, so a single late wake-up does not hide inside the average.

### helio_core

Owns the state, and is the only process that writes it.

It is a resource manager: `resmgr_attach()` publishes `/dev/helio/stats`, and
three handlers matter.

* `io_read` returns the whole state as JSON, so `cat /dev/helio/stats` works
  from the shell and any language can consume it.
* `io_devctl` serves the snapshot, the build info, the counters and the two
  knobs (drop threshold, consecutive-sample count).
* `io_notify` keeps the client's `rcvid` and `sigevent` and withholds the
  reply (`_RESMGR_NOREPLY`). When an alert fires, `MsgDeliverEvent()` wakes
  that client with a pulse. The client was blocked in the kernel the whole
  time; no polling, no missed edge.

Samples arrive on a separate `name_attach()`ed channel, received by a
dedicated thread, so a slow `devctl` client can never delay a sample.

The 1 Hz housekeeping tick is a timer pulse routed into the dispatch loop with
`message_attach()`, which keeps the jitter statistics honest without a second
thread.

### helio_dash

Owns nothing. Opens the device, registers its channel with
`DCMD_HELIO_SUBSCRIBE`, then alternates
between `devctl(GET_SNAPSHOT)` and `MsgReceivePulse()` with a 250 ms timeout.
If the core dies, `devctl` fails and the dashboard says so instead of
displaying stale numbers forever.

### helio_bench

Measures the two numbers that decide whether this design is honest: the
`MsgSend`/`MsgReply` round trip to the core, and the wake-up jitter of a 1 kHz
timer. Both are reported as min/mean/p50/p99/max, because a mean hides the
one outlier that misses a deadline.

## Detection

Per string, `power = current * voltage`. The baseline is an EWMA
(alpha = 0.05) updated only while the string is healthy, so an alert cannot
drag its own baseline down and silence itself.

```
drop_pct = 100 * (baseline - power) / baseline
```

A string is flagged when `drop_pct >= threshold` (default 15%) for
`drop_samples` consecutive samples (default 10, i.e. 0.5 s at 20 Hz), and
cleared when it recovers to less than half the threshold. The defaults are
devctl-tunable at runtime, which is how a field engineer would use them.

Because the baseline is per string and relative, a cloud that dims the whole
array does not raise an alert: every string moves together. That is the
property that makes the detector useful rather than noisy.

## Timing budget (design targets, x86_64)

| Path | Target | Measured by |
| --- | --- | --- |
| Sample to core | < 100 us | `helio_bench` msg |
| Timer wake-up jitter, p99 | < 200 us | `helio_bench` timer |
| Alert to dashboard pulse | < 1 ms | dashboard alert line vs sample number |

The numbers from a real run belong in the README, next to the command that
produced them.

## Why not threads in one process?

Because the failure modes are the ones QNX exists to remove. Three processes
mean three separate address spaces: a bug in the dashboard cannot corrupt the
baseline, and the acquisition process cannot be blocked by the dashboard's
formatting. Priorities then mean what they say, and the microkernel's message
passing is the only coupling.

## What is simulated and what is real

Real: the OS, the scheduling, the timers, the message passing, the resource
manager, the alert path, the dashboard, the measurements.

Simulated: the inverter. `helio_sim.c` produces the register values a Modbus
inverter would produce, including a compressed solar day, moving cloud, one
permanently shaded string and an injected outage every 30 s so the alert path
is exercised on camera. A Modbus TCP source is the obvious next step and slots
in behind the same `helio_sample_t`.
