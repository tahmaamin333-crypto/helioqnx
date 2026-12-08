# Demo video script (target: 2:40, hard limit 3:00)

Everything on screen must be the real image running on QEMU. No mockups.

| Time | On screen | Voice over |
| --- | --- | --- |
| 0:00-0:15 | Terminal: `./scripts/run-qemu.sh`, QNX boot text scrolling, ending at the dashboard | "This is QNX 8.0 booting from an image I built with mkifs, on QEMU. The three processes you are about to see are the whole project." |
| 0:15-0:35 | Dashboard refreshing, eight strings, irradiance changing | "HelioQNX monitors eight PV strings. It samples twenty times a second, keeps a baseline per string, and looks for the one failure a cloud cannot explain: a single string that falls away from its neighbours." |
| 0:35-0:55 | Shell: `cat /dev/helio/stats` next to the dashboard | "The core is a resource manager. The device node is the API: reading it returns the whole state as JSON, and any process on the system can drive it with devctl." |
| 0:55-1:20 | The injected outage fires: string 3 collapses, the dashboard prints the ALERT line immediately | "At thirty seconds in, the acquisition process injects a partial outage on string 3. Watch the dashboard: it is not polling for this. It is blocked in MsgReceivePulse, and the core wakes it with MsgDeliverEvent the moment the alert fires." |
| 1:20-1:40 | `slog2info` showing the alert record, and the dashboard returning to normal after recovery | "The same event is in the system log with its own code, so a field engineer can filter for it after the fact." |
| 1:40-2:10 | `helio_bench -n 20000`: msg and timer lines with min/mean/p50/p99/max | "And these are the numbers the design lives or dies by: a full message round trip to the core, and the wake-up jitter of a one kilohertz timer, measured on this target, not claimed." |
| 2:10-2:30 | `ps -F` / `pidin` showing the three processes and their priorities | "Three processes, three address spaces, declared priorities. A bug in the dashboard cannot touch the baseline, and a slow dashboard cannot delay a sample." |
| 2:30-2:40 | Repo page on screen, README | "Source, build files and instructions are in the repository. QNX SDP 8.0, target QEMU x86_64, built with qcc." |

## Recording notes

* Record the QEMU serial console with `asciinema` or a terminal capture at a
  readable font size (16pt+, dark background).
* Keep the whole thing under 3:00. Judges are not required to watch past it.
* No third-party music. No trademarks beyond the project's own text.
* Put the YouTube link in the submission form field, public visibility.
