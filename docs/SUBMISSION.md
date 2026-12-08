# HelioQNX - submission text (draft for review)

Category: **Robotics & Medical** (real-time applications where timing, safety or reliability is critical)

## Title

HelioQNX - real-time photovoltaic string monitoring on QNX 8.0

## Tagline

A solar array loses a string and nobody notices for a month. HelioQNX catches
it in half a second, on a microkernel, with the latency measured rather than
assumed.

## What it does

HelioQNX monitors an eight-string photovoltaic array. It samples each string's
current and voltage twenty times a second, keeps a slow baseline of what each
string normally produces, and raises an alert when one string falls more than
15% below its own baseline for half a second while the others do not.

That "while the others do not" is the whole point. Clouds dim every string
together, so a per-string relative baseline ignores weather and reports the
faults that actually cost money: a cracked connector, a failed bypass diode,
soiling on one row, a new shadow from a water tank.

Three processes, three address spaces:

* **helio_acq** samples on a POSIX timer that delivers its expiry as a pulse,
  runs `SCHED_FIFO` at priority 21, and pushes each sample to the core with one
  `MsgSend()`. It measures its own wake-up jitter against `CLOCK_MONOTONIC`.
* **helio_core** is a resource manager on `/dev/helio/stats`. It owns the
  state, the baseline and the alert logic, serves snapshots through `read()`
  (JSON) and `devctl()`, and delivers alerts to subscribers as pulses through
  `DCMD_HELIO_SUBSCRIBE` + `MsgSendPulse()`.
* **helio_dash** is the dashboard: a plain client that reads a snapshot five
  times a second and otherwise sleeps in `MsgReceivePulse()`. It costs nothing
  between events and is woken by the kernel the moment a string drops.

A fourth binary, **helio_bench**, measures a full `MsgSend`/`MsgReply` round
trip to the core and the wake-up jitter of a 1 kHz timer, and prints
min/mean/p50/p99/max for both.

## How it uses QNX 8.0

Every process boundary in this project is a QNX mechanism, not a library
wrapper:

* **Resource manager**: `resmgr_attach()`, `iofunc_func_init()`, and custom
  `io_devctl`, `io_read` and `io_notify` handlers (`src/helio_core.c`). The
  device node is the API: `cat /dev/helio/stats` returns JSON, and any process
  on the system can drive it with `devctl()`.
* **Message passing**: `name_attach()` + `MsgReceive()`/`MsgReply()` in the
  core, `name_open()` + `MsgSend()` in acquisition. One sample is one message;
  no shared memory, no queue, no lock between processes.
* **Pulses and events**: timers use `SIGEV_PULSE_INIT()` and are received with
  `MsgReceivePulse()`; alerts are delivered with `MsgDeliverEvent()` to a
  client blocked in `MsgReceivePulse()`. The dashboard is event-driven, not polling.
* **Dispatch**: the 1 Hz housekeeping tick is a pulse routed into the resource
  manager's dispatch loop with `message_attach()`, so the core needs no second
  thread for periodic work.
* **Scheduling**: `pthread_setschedparam(SCHED_FIFO, 21)` for acquisition, 18
  for the core, 15 for the dashboard. The priorities encode the design: a late
  sample is worse than a late reply, and a late reply is worse than a late
  screen refresh.
* **Logging**: `slog2_register()` / `slog2f()`, so every alert is in the system
  log with a code that `slog2info` can filter.
* **Boot image**: `images/helio-x86_64.build` builds a multiboot image with
  `mkifs` from `startup-x86_64` + `procnto-smp-instr`, starting the three
  processes in dependency order with `waitfor`.

## Why QNX, specifically

The detection logic is simple. What makes it deployable on an inverter is that
the sampling does not drift, the alert path is not starved by the user
interface, and the whole thing can be reasoned about as three isolated
processes with declared priorities. A general-purpose kernel gives you the
same source code and none of those guarantees.

This is also the honest use case for it: a rooftop array in a hot climate runs
for a decade with no one watching the software. The failure mode that matters
is not a crash, it is a monitor that quietly stops sampling on time.

## Build and run

* QNX version: **QNX SDP 8.0** (free non-commercial license from QNX Everywhere)
* Target: **QEMU x86_64** (multiboot image); the source also builds for
  aarch64 (`qcc -V gcc_ntoaarch64le`) for a Raspberry Pi 5
* Toolchain: **qcc -V gcc_ntox86_64** (GCC 12.2 from QNX SDP 8.0)

```sh
source ~/qnx800/qnxsdp-env.sh
./scripts/build.sh      # qcc builds 4 binaries, mkifs builds build/helio-x86_64.ifs
./scripts/run-qemu.sh   # boots the image under QEMU
```

Full instructions, including the QNX package to install and the exact
`devctl` commands, are in [README.md](../README.md).

## What is real and what is simulated

Real: the OS, the scheduler, the timers, the message passing, the resource
manager, the alert path, the dashboard, the measurements.

Simulated: the inverter. `src/helio_sim.c` produces the register values a
Modbus inverter would produce, including a compressed solar day, moving cloud,
one permanently shaded string, and an injected outage every 30 seconds so the
alert path is exercised on camera. Replacing it with a Modbus TCP source is a
change behind the same `helio_sample_t` struct.

## What I would build next

* Modbus TCP / RTU inverter source behind the same sample interface.
* Persist the baseline to a file so a reboot does not relearn it.
* A second resource manager that publishes the alerts to an MQTT broker for a
  fleet operator, so the on-site QNX box stays the real-time authority.
