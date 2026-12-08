# Demo video

`helioqnx-demo-clean.mp4` (57 s, the version submitted) is a recording of the QNX console from a real run of
the binaries in this repository on QNX 8.0 under QEMU (x86_64, `-accel tcg
-cpu max`). The text on screen is the guest's serial console, captured byte for
byte; the video is that capture replayed in real time through a small terminal
emulator, then encoded with ffmpeg. Nothing on screen is a mock-up: the only
model in the loop is `helio_acq`'s photovoltaic array simulator, which stands in
for the inverter registers a real installation would read over Modbus.

## What it shows

| time | what happens |
| --- | --- |
| 0:00 | title |
| 0:03 | tail of the QNX 8.0 boot (`Startup complete`, kernel banner) |
| 0:11 | `helio_core` attaches the resource manager at `/dev/helio/stats` |
| 0:11 | `helio_probe` exercises the devctl() and read() interfaces (`rc=0`) |
| 0:12 | `helio_acq` starts pushing samples at 20 Hz over the `helio_core` channel |
| 0:14 | `helio_dash` renders the array: per-string power, baseline, drop, totals |
| 0:41 | a 12 s partial outage is injected on string 3 |
| 0:41 | the core flags string 3, and pulses the dashboard: red alert banner, string 3 at ~57% below baseline |
| 0:53 | string 3 recovers, the alert clears, the array reads nominal again |
| 0:57 | end, on the recovered array |

A longer cut, `helioqnx-demo.mp4` (69 s), runs past the recovery into the next
injected outage (`helio_acq` repeats it every 30 s). The clean cut stops while
the array is nominal.

The boot section is jump-cut (the emulated boot takes ~30 s of wall clock); the
demo section runs at 1x.

## How it was recorded

`scripts/console_video/` contains the three scripts used:

    python3 scripts/console_video/record.py 85     # capture QEMU's serial console with timestamps
    python3 scripts/console_video/render.py        # replay it into frames, encode with ffmpeg

`record.py` only reads bytes, so the guest runs at full emulation speed while
capturing; `render.py` replays the capture offline through `term.py`, a small
ANSI terminal emulator that understands the clears and colours the dashboard
emits, and hands the frames to ffmpeg.

## Suggested description for the upload

> HelioQNX: real-time photovoltaic string monitoring on QNX 8.0.
> Recorded from the QNX serial console of a QEMU x86_64 run of the actual
> binaries built with QCC from QNX SDP 8.0 (the boot is jump-cut, the demo runs
> at 1x). helio_acq pushes 20 Hz samples into the helio_core resource manager
> over QNX message passing; helio_dash reads snapshots with devctl() and waits
> for alert pulses instead of polling. At 0:41 a 12-second partial outage is
> injected on string 3: the core flags it, pulses the dashboard, and the alert
> clears when the string recovers, and the recording ends on the recovered
> array.
