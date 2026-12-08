# HelioQNX - Devpost submission text

Copy-paste ready for the "Enter a Submission" form. Field names match the form
where they are known; anything still open is marked **[to fill]**.

---

## Project name

HelioQNX - real-time photovoltaic string monitoring on QNX 8.0

## Elevator pitch (tagline)

A solar array loses a string and nobody notices for a month. HelioQNX catches
it in half a second, on a QNX 8.0 microkernel, with the latency measured rather
than assumed.

## Category

**Robotics & Medical** - real-time applications where timing, safety or
reliability is critical. A string monitor on an inverter is exactly that: the
failure that matters is not a crash, it is a monitor that quietly stops
sampling on time.

The five categories in the official rules are:

1. Robotics & Medical: real-time applications where timing, safety, or
   reliability is critical.
2. Automotive & Mobility: software-defined vehicle and other mobility
   applications.
3. Low-level Software: board support components or device drivers built with the
   QNX Driver Development Kit.
4. Developer Tooling & Host Tools: tools that make building for QNX easier, on
   the host or on the target.
5. Open-Source Contribution & Ports: porting an existing open-source project to
   QNX, or contributing upstream to the QNX open-source ecosystem.

HelioQNX fits category 1 by its written definition: the category is defined by
the property the software must have - hard real-time behaviour, predictable
timing, reliability without an operator - not by the industry it serves. It is
not a robot and not a medical device, and the text says so in one line:

> **Category note:** HelioQNX is entered in Robotics & Medical because that
> category covers real-time applications where timing, safety and reliability
> are critical. The project is an embedded real-time monitoring application: a
> QNX resource manager that samples an eight-string PV array at 20 Hz without
> drift and raises an alert within half a second, and it has to keep doing that
> unattended for years. It is not a robot and not a medical device, and it is
> not a driver or BSP (category 3 requires the QNX Driver Development Kit), so
> the real-time application category is the accurate one.

## Links

* Code repository: https://github.com/tahmaamin333-crypto/helioqnx (MIT)
* Demo video: **[to fill - YouTube, public or unlisted]**

## About the project

### Inspiration

A rooftop array in a hot climate runs for a decade with nobody watching the
software. The faults that cost real money are not dramatic: a cracked MC4
connector, a failed bypass diode, a new shadow from a water tank. Each one
removes a single string while the other seven keep the inverter busy, so the
system looks healthy from the outside and the loss only shows up in a bill
months later.

I wanted the opposite property: a monitor that notices one string falling away
from its neighbours within a second, and that can be trusted to keep sampling on
time for years on a box with no user, no screen and no operator.

### What it does

HelioQNX monitors an eight-string photovoltaic array.

* `helio_acq` samples each string's current and voltage twenty times a second
  and pushes each sample to the core with one `MsgSend()`.
* `helio_core` keeps a slow EWMA baseline of what each string normally produces
  and flags a string that falls more than 15% below its own baseline for ten
  consecutive samples (half a second).
* `helio_dash` renders the array: per-string power, baseline, drop, totals, and
  a red banner while any string is flagged. It reads a snapshot twice a second
  and otherwise sleeps in `MsgReceivePulse()`, woken by the kernel only when an
  alert fires.
* `helio_probe` exercises every interface the core publishes, so the device can
  be checked from a shell with no dashboard running.
* `helio_bench` measures a full `MsgSend`/`MsgReply` round trip to the core and
  the wake-up jitter of a periodic timer, and prints min/mean/p50/p99/max.

The per-string relative baseline is the whole point: clouds dim every string
together, so comparing each string with itself over time ignores weather and
reports only the faults that cost money.

### How it uses QNX 8.0

Every process boundary in the project is a QNX mechanism, not a library
wrapper. Reviewers can verify the QNX connection in these files:

| mechanism | where |
| --- | --- |
| Resource manager: `resmgr_attach()`, `iofunc_func_init()`, custom `io_devctl` / `io_read` handlers | `src/helio_core.c` |
| Private `devctl()` commands (`DCMD_HELIO_GET_SNAPSHOT`, `GET_INFO`, `SET_THRESHOLD`, `RESET_BASELINE`, `GET_COUNTERS`, `SUBSCRIBE`) | `include/helio.h`, `src/helio_core.c`, `src/helio_dash.c` |
| The same state served as JSON through `read()`, so `cat /dev/helio/stats` works | `io_read()` in `src/helio_core.c` |
| Message passing: `name_attach()` + `MsgReceive()`/`MsgReply()` in the core, `name_open()` + `MsgSend()` in acquisition | `src/helio_core.c`, `src/helio_acq.c` |
| Pulses and events: timers built with `SIGEV_PULSE_INIT()`, received with `MsgReceivePulse()`; alerts delivered with `MsgSendPulse()` to a client channel registered with `DCMD_HELIO_SUBSCRIBE` | `src/helio_acq.c`, `src/helio_core.c`, `src/helio_dash.c` |
| Dispatch integration: the 1 Hz housekeeping tick and the sample messages are routed into the resource manager's dispatch loop with `message_attach()` | `main()` in `src/helio_core.c` |
| Scheduling: `pthread_setschedparam(SCHED_FIFO, ...)`, 21 for acquisition, 18 for the core, 15 for the dashboard | all three processes |
| Logging: `slog2_register()` / `slog2f()` with a filterable code | `src/helio_core.c`, `src/helio_acq.c` |
| Build: QNX SDP 8.0 `qcc`, `make CPU=gcc_ntox86_64`, and a bootable QEMU image assembled by `mkqnximage` with the binaries in the boot filesystem and started from `post_start` | `Makefile`, `qemu-image/mkimage.sh` |

The priorities encode the design: a late sample is worse than a late reply, and
a late reply is worse than a late screen refresh. The dashboard cannot starve
the alert path because it is a separate process at a lower priority, and the
core cannot be blocked by the dashboard because it only ever sends a pulse.

### How we built it

`helio_core` is the interesting one. It creates its own channel, hands it to
`dispatch_create_channel()`, attaches a resource manager at `/dev/helio/stats`,
and then routes two kinds of messages into the same dispatch loop with
`message_attach()`: the private sample messages from acquisition, and the
periodic tick pulse. The `devctl()` reply is built in the output header's data
area (`_DEVCTL_DATA(msg->o)`), and the request fields are read before the reply
header is cleared, because `io_devctl_t` is a union of the request and the
reply.

Alert delivery went through a design change worth recording. `ionotify()` looks
like the natural fit for "wake me when something changes", but the reply
semantics for `_NOTIFY_ACTION_CONDARM` are easy to get wrong, and in this
resource manager it answered `ENOTSUP`. The final design is explicit and easy to
reason about: the dashboard calls `devctl(DCMD_HELIO_SUBSCRIBE)` once with its
own channel id, and the core keeps that coid and calls `MsgSendPulse()` when a
string is flagged. The dashboard blocks in `MsgReceivePulse()` with a local
timer for the refresh, so it is event-driven but never dead.

The wire format for a sample push is its own struct with a leading `uint16_t
type` field rather than a union: with a union, the message type overlaps the
first bytes of the sample and the receiver reads the type as data.

### Challenges

* Getting QNX 8.0 to boot under QEMU: the IFS is 64-bit, so QEMU's `-kernel`
  multiboot loader (32-bit only) cannot start it. The working path is
  `mkqnximage --type=qemu`, with the binaries dropped into the boot filesystem.
  The guest also hangs in the boot loader unless the CPU model is forced with
  `-cpu max`.
* The `devctl()` reply path: clearing the reply header before reading `dcmd` and
  `nbytes` from the same union meant every command fell through to `ENOTSUP`,
  and a stray `_IO_SET_READ_NBYTES()` made `devctl()` return a negative byte
  count instead of `EOK`. Both were found by putting a probe client in the boot
  image that prints the return code of every call.
* Keeping the alert meaningful: an early version let a passing cloud dim the
  whole array fast enough to trip the per-string threshold on all eight strings
  at once. The simulator's cloud transient is now a few percent, so the only
  alert in a demo is the injected single-string fault - which is the case the
  tool exists for.

### Accomplishments

* Four processes, three address spaces, and a resource manager that serves the
  same state three ways: JSON over `read()`, binary snapshots over `devctl()`,
  and pulses on alert.
* A demo that runs end to end in a bootable image: boot, sample, alert, recover,
  with the whole run visible on the QNX console.
* Alert latency of half a second from a 20 Hz sample stream, with the sampling
  jitter and the message round trip measured rather than assumed.

### What we learned

* A resource manager's dispatch loop is a good home for periodic work: one
  `message_attach()` range for the tick pulse removed the need for a second
  thread in the core.
* Union-based message types are a trap in QNX IPC; explicit wire structs with a
  leading type field are boring and correct.
* Most of the debugging time went into the boundary between the client's view of
  `devctl()` and the server's reply, which is exactly the layer a probe binary
  in the boot image makes visible.

### What is real and what is simulated

Real: the OS, the scheduler, the timers, the message passing, the resource
manager, the alert path, the dashboard, the measurements.

Simulated: the inverter. `src/helio_sim.c` produces the register values a Modbus
inverter would produce - a compressed solar day, a gentle cloud walk, one
permanently shaded string, and an injected partial outage so the alert path can
be seen on camera. Replacing it with a Modbus TCP source is a change behind the
same `helio_sample_t` struct.

### What's next

* A Modbus TCP/RTU source behind the same sample interface.
* Persist the baseline so a reboot does not relearn it.
* A second resource manager that publishes alerts to an MQTT broker for a fleet
  operator, so the on-site QNX box stays the real-time authority.

## Built with

`QNX 8.0` (QNX SDP 8.0, QNX Everywhere non-commercial license) - `qcc`
(gcc_ntox86_64) - QNX resource managers (`resmgr_attach`, `iofunc_*`) - QNX
message passing (`MsgSend`, `MsgReply`, `name_attach`, `name_open`) - QNX pulses
(`SIGEV_PULSE_INIT`, `MsgReceivePulse`, `MsgSendPulse`) - `message_attach`
dispatch integration - POSIX threads with `SCHED_FIFO` - `slog2` logging -
`mkqnximage` - QEMU x86_64 - C11 - GNU make - MIT license

## Build and run instructions

* **QNX version:** QNX SDP 8.0 (free non-commercial license from QNX Everywhere)
* **Target:** QEMU x86_64 (bootable disk image built with `mkqnximage`); the
  source also builds for aarch64 (`qcc -V gcc_ntoaarch64le`) for a Raspberry Pi 5
* **Toolchain:** `qcc -V gcc_ntox86_64` (GCC from QNX SDP 8.0)

```sh
source ~/qnx800/qnxsdp-env.sh
./scripts/build.sh          # qcc builds the binaries into build/
./qemu-image/mkimage.sh     # mkqnximage builds a bootable QEMU disk image
./scripts/run-qemu.sh       # boots it; the four programs start on their own
```

Inside the running image:

```sh
cat /dev/helio/stats        # the whole array as JSON
helio_probe                 # devctl() + read() smoke test with return codes
```

Full instructions are in [README.md](../README.md).

## If you are entering the Best Codelab/Tutorial bonus prize

Not entering this prize.

---

## Form fields still to fill

| field | value |
| --- | --- |
| Video URL | **[to fill after the upload]** |
| Country of residence | Egypt |
| Submitter | Amin Sayed |
| "New or existing project" | New, created during the submission period (November - December 2026) |
