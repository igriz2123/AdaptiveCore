# AdaptiveCore demonstration guide

The dashboard is a localhost application using Python's standard HTTP library, static HTML/CSS/JavaScript and two C++ executables. `AdaptiveCoreDemo` drives the existing `OnlineAdaptiveIndex` through bounded live workloads. `AdaptiveCoreResearchPilot` runs scheduled traces with an actual controller and writes the usual research telemetry. Use the dashboard in a recent Edge or Chrome browser. No package installation or cloud service is required.

## Build and start

Install Python 3.11 or newer, CMake, Ninja, and a C++17 compiler. The validated Windows build uses MSYS2 MinGW64. Put the compiler and its runtime DLLs on the shell path before building and starting the server. From the repository root:

```powershell
$env:Path = 'C:\msys64\mingw64\bin;' + $env:Path
cmake -S . -B build/demo-release -G Ninja -DCMAKE_BUILD_TYPE=Release -DADAPTIVECORE_ENABLE_OFFICIAL_PGM=ON
cmake --build build/demo-release --parallel 4 --target AdaptiveCoreDemo AdaptiveCoreResearchPilot
python -B demo/server.py --build build/demo-release --port 8765
```

Open [the dashboard](http://127.0.0.1:8765). On Windows the equivalent launcher is `powershell -File demo/start.ps1 -Build build/demo-release -Port 8765`. Use Ctrl+C in the server console to shut down. Build into a fresh directory or choose an existing CMake directory that matches the compiler. Use `OFF` to omit Official Dynamic PGM. The dashboard removes unavailable backends and disables the official preset automatically.

## What the controls do

**Compress detached replay** enables collapse of repeated writes inside a detached batch. The telemetry reports logical progress, physical retained records, physical replay calls and the fraction of calls avoided, when defined. Set **Scheduler target** above zero to enable adaptive pacing using available service samples. The dashboard displays the last observed scheduling reason and target. The two controls are independent.

Choose the initial backend, a manual target, 256–4,096 initial entries, one or four clients, and write/range percentages. The rest of the workload is point lookup. Use one client for controller trials. The manual workload assigns disjoint key sets per client. Range probes in the live demo use single-key inclusive intervals so each client can verify its replies independently, and final verification compares the entire ordered map. Real clock timings in this mode describe the demonstration.

**Migrate** requests a real manual transition. After a successful run, requesting another migration sends the index back to the original family. **Reverse workload** switches the active manual foreground mix to the complementary write proportion while keeping the range fraction fixed. **Cancel migration** is available before publication while the sampler observes an in-flight candidate. Fast attempts may publish between samples, so use the cancellation preset to make the decision window visible. **Stop** ends the foreground run and asks the live child to settle and clean up. A stopped scheduled child can exit before producing post-run metrics.

The live view marks actual status updates. The parity mark uses sequence equality at an observed replay or Ready state. Ready also requires target preparation. The gate itself can finish between observations, so publication is shown from the committed cutover field. Reader reclamation is shown from the terminal record. The cancellation preset briefly holds the real construction-stage hook and requests cancellation after changing the foreground mix. It is a controlled mechanism demonstration. Scheduled controller runs show actual outcomes and performance CSVs after completion. Any unmeasured statistic stays unavailable.

## Classroom presets

| Preset | Expected behavior |
|---|---|
| A. Normal key-value operations | Real point reads, range probes, puts and erases, with manual migration available. |
| B. B+Tree → educational PGM | Automatic execution of the preset's scripted manual trigger, then exact-state verification. |
| C. Educational PGM → B+Tree | Reverse-direction scripted manual trigger. |
| D. Cancellation and source preservation | Controlled reversal while building, followed by an explicit pre-publication cancellation and cleanup. |
| E. Official Dynamic PGM | Scripted manual transition to the vendored adapter when enabled. |
| F. Cost-aware decisions | Runs the calibrated binary policy and shows its score rationale, including a valid hold. |
| G. Workload drift | Runs the opt-in drift cost policy on a change from the configured mix to point reads. Shows confirmed drift in post-run events. |
| H. Four concurrent clients | Four live clients overlap a scripted migration, with actual foreground telemetry and reply verification. |

For a project review, start with B to show the normal publication path, then choose D to show source authority and cleanup. Run G to explain that detected drift can produce a hold. Finish in **Research results** with the saved workload-drift or five-baseline table.

## Research results and troubleshooting

The research view reads a fixed allowlist of existing result tables. It displays source provenance, configuration, sample sizes, intervals and limitations when present. Restore archived output directories at their original relative locations to populate missing studies. A fresh clone can run every built-in live preset and shows unavailable for missing saved tables. The dashboard never launches the research sweeps.

The browser table preview loads up to 3,000 rows per study and shows how many rows it loaded. Use the original statistical table for complete analysis. The full dashboard suite exercises process startup, API validation, disabled backends, cancellation and restart, concurrent calls, resource reporting and child watchdog cleanup. Local Edge validation also exercised the forward migration preset, research filters and a 414-pixel viewport. The demo's own paced clients and controlled cancellation hook are intended for mechanism visibility. Performance comparisons should use the saved studies.

If the browser reports no connection, check the server console and use its printed loopback URL. Choose another `--port` if the default is occupied. If a child fails at startup, check the executable and compiler DLL paths. If it times out, the server terminates the child and removes its temporary directory. Runs are limited to one active child, a 14-second process watchdog, a 5-second migration deadline, a 4,096-mutation backlog guard, and a monitored 384 MiB process peak working set on Windows. The server binds to `127.0.0.1`. Invalid or out-of-range controls are rejected before starting a child.
