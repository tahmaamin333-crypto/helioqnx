# HelioQNX

Real-time monitoring for a photovoltaic array, built on QNX 8.0.

A solar array fails quietly. A string works at 90% for a month because of a
cracked connector or a bird dropping, and nobody notices until the quarterly
report. Cloud-based monitoring catches it weeks late, and a cloud dashboard
cannot tell you whether the inverter responded in 200 microseconds or in 200
milliseconds, because it never sees that.

HelioQNX samples eight PV strings, keeps a per-string baseline, and raises an
alert the moment one string falls away from the others. Every sample crosses
the microkernel as one message, every alert reaches the dashboard as a pulse,
and the latency of both is measured and printed rather than assumed.

## How it works

```
   helio_acq                  helio_core                    helio_dash
  (SCHED_FIFO 21)          (resource manager)              (plain client)
  ┌────────────┐   MsgSend  ┌──────────────────┐  devctl   ┌───────────┐
  │ timer pulse│───────────▶│ /dev/helio/stats │◀──────────│ snapshot  │
  │ 20 Hz      │  sample    │ EWMA baseline    │   pulse   │ 2 Hz      │
  │ PV model   │◀───────────│ alert state      │──pulse───▶│ alert line│
  └────────────┘   ack      └──────────────────┘           └───────────┘
```

* **helio_acq** runs a POSIX timer whose expiry arrives as a `SIGEV_PULSE`
  pulse. On each tick it reads one sample (from the built-in array model, or
  from a Modbus TCP inverter) and pushes it to the core with a single
  `MsgSend()`. It runs at `SCHED_FIFO` priority 21 and measures its own
  wake-up jitter against `CLOCK_MONOTONIC`.
* **helio_core** is a resource manager on `/dev/helio/stats`. It keeps the
  latest sample, an EWMA baseline per string, the alert state and the
  counters. Clients read it with `read()` (JSON), drive it with `devctl()`,
  or register their channel with `DCMD_HELIO_SUBSCRIBE` and block in
  `MsgReceivePulse()`, so an alert reaches them the moment it fires.
* **helio_dash** is a text dashboard: it reads a snapshot twice a second
  and sleeps in `MsgReceivePulse()` in between, so it costs nothing when
  nothing happens.
* **helio_bench** measures message round-trip latency and timer jitter on the
  target you are running on.

## How QNX is used

| Where | What | QNX mechanism |
| --- | --- | --- |
| `src/helio_acq.c` | sample clock | `timer_create()` + `SIGEV_PULSE_INIT()`, `MsgReceivePulse()` |
| `src/helio_acq.c` | scheduling | `pthread_setschedparam(SCHED_FIFO, 21)` |
| `src/helio_acq.c` | sample transfer | `name_open()` + `MsgSend()` to the core |
| `src/helio_core.c` | device node | `resmgr_attach()`, `iofunc_func_init()`, custom `io_devctl`/`io_read`/`io_notify` |
| `src/helio_core.c` | sample receive | `name_attach()` + `MsgReceive()`/`MsgReply()` |
| `src/helio_core.c` | 1 Hz housekeeping | `message_attach()` routes the timer pulse into the dispatch loop |
| `src/helio_core.c` | alert delivery | `MsgSendPulse()` to the channel a client registered |
| `src/helio_dash.c` | subscription | `devctl(DCMD_HELIO_SUBSCRIBE)` once, then `MsgReceivePulse()` |
| `src/helio_bench.c` | latency | `ClockCycles`/`SYSPAGE_ENTRY(qtime)->cycles_per_sec`, `MsgSend` round trip |
| `images/helio-x86_64.build` | boot image | `mkifs`, multiboot `startup-x86_64` + `procnto-smp-instr` |
| all processes | logging | `slog2_register()` / `slog2f()` |

There is no polling loop anywhere in the design, no shared memory, and no
thread that sleeps waiting for work it cannot see.

## Repository layout

```
include/helio.h        interfaces shared by every process (messages, DCMD, pulses)
include/helio_sim.h    the PV array model
src/helio_core.c       the resource manager
src/helio_acq.c        acquisition process
src/helio_dash.c       dashboard client
src/helio_bench.c      latency measurement
src/helio_probe.c      one-shot client: devctl() + read() smoke test
src/helio_sim.c        deterministic array model
images/*.build         mkifs build file (boot filesystem for a real target)
qemu-image/mkimage.sh  build a bootable QEMU disk image with mkqnximage
scripts/build.sh       build the binaries with qcc
scripts/run-qemu.sh    boot the QEMU disk image
scripts/console_video/ record the QNX console and turn it into the demo video
docs/ARCHITECTURE.md   design and timing budget
docs/SUBMISSION.md     the hackathon write-up
docs/VIDEO.md          the demo video, what it shows, how it was recorded
```

## Build

Requirements:

* **QNX SDP 8.0** with a free non-commercial license from QNX Everywhere:
  <https://qnx.software/en/developers/get-started/qnx-everywhere>
  (install the package `com.qnx.qnx800` with the QNX Software Center).
* A Linux host, because `mkifs` runs on the host. QNX SDP 8.0 supports
  Ubuntu 20.04/22.04 LTS and RHEL 9.
* QEMU on the host for the emulated target: `apt install qemu-system-x86`.

Then:

```sh
source ~/qnx800/qnxsdp-env.sh     # sets QNX_TARGET, QNX_HOST and the qcc toolchain
./scripts/build.sh                # qcc builds the binaries into build/
./qemu-image/mkimage.sh           # mkqnximage builds a bootable QEMU disk image
./scripts/run-qemu.sh             # boots it, and the programs start on their own
```

QEMU cannot boot the 64-bit IFS directly: its `-kernel` multiboot loader only
loads 32-bit kernels, and the guest hangs in the boot loader with QEMU's
default CPU model. `qemu-image/mkimage.sh` therefore uses QNX's own QEMU target
(`mkqnximage --type=qemu`) to assemble a complete disk image - startup, procnto,
drivers, shell - with the HelioQNX binaries in the boot filesystem and a
`post_start` snippet that starts them in dependency order. `run-qemu.sh` boots
that disk with `-cpu max`, which is what QNX 8.0 x86_64 needs under QEMU.

`images/helio-x86_64.build` is the `mkifs` description for booting the same
binaries on real hardware through a QNX boot loader.

Toolchain: `qcc -V gcc_ntox86_64` (QNX SDP 8.0, GCC 12.2, target `x86_64`).

For a Raspberry Pi 5, build with `make CPU=gcc_ntoaarch64le` and an aarch64
build file; the source has no x86-specific code.

## What you should see

The dashboard refreshes twice a second:

```
HelioQNX  |  QNX 8.0  |  uptime 39s  |  sample #782
 array nominal - all strings tracking baseline
irradiance  839 W/m2   ambient 33.3 C   bus 37.6 V   alerts 1

  S0  ████████████████████████████   396.7 W  base  393.2 W  drop   0.0%  ok
  ...
  S3  ██████████░░░░░░░░░░░░░░░░░░   131.2 W  base  389.4 W  drop  66.3%  ALERT
```

and the moment a string drops, the dashboard is woken by a pulse instead of
noticing on its next refresh.

Drive it from the shell while it runs:

```sh
cat /dev/helio/stats                       # JSON snapshot
helio_bench -n 20000                       # message + timer latency
```

`devctl` commands (see `include/helio.h`): `DCMD_HELIO_GET_SNAPSHOT`,
`DCMD_HELIO_GET_INFO`, `DCMD_HELIO_SET_THRESHOLD`,
`DCMD_HELIO_RESET_BASELINE`, `DCMD_HELIO_GET_COUNTERS`.

## Measuring it

`helio_bench` reports min/mean/p50/p99/max for a full `MsgSend`/`MsgReply`
round trip to the core and for a 1 kHz timer's wake-up jitter:

```sh
helio_bench -n 20000
```

Run it on the target. On an emulated target the numbers describe the
emulator as much as the OS, so treat them as a shape, not a spec.

## License

MIT, see [LICENSE](LICENSE).
