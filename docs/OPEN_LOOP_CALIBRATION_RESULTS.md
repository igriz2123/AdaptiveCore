# Open-loop runner checkpoint and calibration

Branch: feature/online-migration. Base: 5a737ac17e9ff62a0029f67925a583c54c38ca55.
Checkpoint message: Add open-loop research performance runner. No push.
These are local harness calibration and functional results, **not final G2/G4/G5
research sweeps or evidence that migration improves performance**.

## A. Files and preserved architecture

Added:

- src/benchmark/ArrivalScheduler.h and .cpp
- src/benchmark/PerformanceRunner.h and .cpp
- src/benchmark/PerformanceReporter.cpp and PerformanceMain.cpp
- scripts/run_performance_cases.py and analyze_performance_calibration.py
- tests/PerformanceRunnerTests.cpp and PerformanceCliTests.py
- docs/PERFORMANCE_RUNNER.md and this report

Updated: CMakeLists.txt, README.md, docs/PROJECT_STATUS.md, and
src/adaptive/OnlineMigrationController.h/.cpp. The controller change is one
default-enabled reversal-cancellation option and its suppression branch, required
for the explicitly requested ablation. No thresholds changed. Migration core,
native indexes, historical synchronous facade, resource implementation, prepared
trace representation, existing tests and checked CSVs remain unchanged.

## B-D. Execution and validation

Checked mode keeps conflict-preserving waves, per-request oracle checks and
deterministic read-result validation. Performance mode uses the same prepared
trace/fingerprint but allows natural interleavings, no wave barriers, no foreground
harness reference-map operations and no foreground CSV output. Writes append IDs
to a preallocated journal under backend/writer serialization. After timing, actual
write-order replay checks delete returns and exact final state. Exact-once request
execution, terminal migration parity, final global mutation sequence and joined
background threads are checked. Concurrent read results are not checked against
one predetermined sequential result; this mode does not prove read linearizability.

Scheduled mode has one independent producer and one preallocated mutex/CV FIFO per
client, deterministic position modulo client assignment, one start latch and no
per-request completion barrier. The finite trace drains completely with no drops.
Unlimited mode has persistent clients consuming strided positions without a producer.
Direct calibration executes one inline client. Native indexes use an external mutex.

One steady-clock origin follows initialization. Arrival p is floor(p*1e9/rate).
Windows high-resolution waitable-timer/fallback selection is recorded, with optional
0..1000 us spin (default zero). No API resolution is treated as measured accuracy.

| Metric | Arithmetic |
|---|---|
| Scheduler lateness | dispatch - scheduled |
| Queue delay | actual start - scheduled |
| Queue wait after dispatch | actual start - dispatch |
| Service | completion - actual start |
| Response | completion - scheduled = queue delay + service |

Service includes backend admission/lock waits and controller observation. Timestamp
sampling disabled means unavailable latency fields, never invented zero samples.
Full definitions and schema semantics: [PERFORMANCE_RUNNER.md](PERFORMANCE_RUNNER.md).

## E. Scheduler calibration

Release, Windows, MinGW GCC 15.2.0, C++17. Serial fresh processes, seed 2026,
1,024 initial keys, fixed B+Tree, timestamps/telemetry/resources enabled, 100 ms
windows. No affinity, thermal/frequency controls or isolation from other desktop
activity. Each rate is one calibration point, not a capacity confidence interval.
Read/update/read phase lengths are floor(rate*0.35),512,floor(rate*0.35), about
0.7 seconds plus the update phase. Thus rate cases do not share one fingerprint;
the same-rate spin and client comparisons do. Supplemental 3M tests overload.

Times below are microseconds. CPU is foreground process CPU milliseconds summed
over all threads; percentages are core-equivalent CPU/wall, not whole-machine
utilization. Short OS CPU deltas are quantized: the reported 0 ms at 10k zero-spin
does **not** establish zero CPU consumption.

| Offered ops/s | Clients / spin us | Achieved ops/s | Lateness mean / p95 / p99 us | Mean queue / service / response us | CPU ms / core % | Max window offered backlog / delivered queue |
|---:|---|---:|---|---|---|---|
| 10,000 | 1 / 0 | 9,989 | 281.6 / 528.1 / 663.0 | 296.1 / 0.535 / 296.7 | 0 / 0 (quantized) | 5 / 5 |
| 100,000 | 1 / 0 | 99,949 | 277.9 / 520.7 / 659.7 | 296.9 / 0.239 / 297.1 | 62.5 / 8.9 | 47 / 0 |
| 500,000 | 1 / 0 | 499,648 | 276.7 / 524.2 / 694.1 | 342.1 / 0.192 / 342.3 | 265.6 / 37.9 | 283 / 29 |
| 1,500,000 | 1 / 0 | 1,499,050 | 263.1 / 509.8 / 611.6 | 551.4 / 0.160 / 551.5 | 890.6 / 127.1 | 1,061 / 1,054 |
| 2,000,000 | 1 / 0 | 1,997,022 | 301.3 / 601.8 / 886.6 | 1,425.9 / 0.154 / 1,426.0 | 1,093.8 / 156.0 | 6,755 / 5,737 |
| 3,000,000 | 1 / 0 | 2,294,413 | 5,854.5 / 18,701.4 / 20,123.7 | 228,851.3 / 0.149 / 228,851.5 | 1,484.4 / 162.1 | 1,053,467 / 1,037,938 |
| 10,000 | 1 / 1,000 | 9,999 | 1.055 / 0.300 / 10.300 | 13.335 / 0.540 / 13.876 | 890.6 / 118.6 | 0 / 0 |
| 100,000 | 1 / 1,000 | 99,985 | 0.723 / 0.200 / 5.500 | 9.428 / 0.362 / 9.790 | 843.8 / 119.6 | 2 / 2 |
| 100,000 | 4 / 0 | 99,939 | 276.5 / 518.3 / 702.7 | 291.0 / 1.331 / 292.4 | 312.5 / 44.3 | 47 / 10 |

These queue maxima are exact cumulative counts at recorded window boundaries,
not exhaustive within-window peaks. All traces eventually drained. At 3M offered,
offered-minus-started grew from 144,370 at 100 ms to 1,053,467 at 700 ms; it drained
only after arrivals stopped. At 2M it fluctuated without comparable sustained growth
in this short run. That does not establish long-run sustainable capacity.

Zero-spin delivery is bursty with roughly 0.5-0.9 ms p99 scheduling delay even when
average rate matches. It is unsuitable for a claim of precise microsecond-spaced
arrivals. For coarse 100 ms windows, start around 100k and explicitly report jitter;
for finer arrivals, repeat the opt-in spin calibration at the intended rate and
reserve/report its producer CPU. Spin at 100k consumed 493 ms explicit busy time;
at 10k it consumed 721 ms. This is a material CPU tradeoff, not a free accuracy fix.
The 3M scheduler configuration is rejected for normal research offered-load use.
The near-capacity 1.5M/2M cases are diagnostic controls, not default sweep settings.

## F. Harness overhead

Same trace: 1,024 keys, 200000/512/200000 phases, 400,512 operations, seed 2026,
fingerprint 14866247239028424612. Fixed B+Tree, one client. Six rotating repetitions
per variant: every variant occupies each execution position once. Latency rows are
retained in memory; raw operation CSV disabled. Output/analysis are outside timing.

| Variant | Mean ops/s | Sample SD ops/s | CV % | Mean foreground ms | Mean complete call ms |
|---|---:|---:|---:|---:|---:|
| Direct, no timestamps | 9,888,984 | 686,658 | 6.94 | 40.68 | 49.99 |
| Direct, timestamps | 5,213,974 | 54,729 | 1.05 | 76.82 | 149.58 |
| Unlimited, no timestamps | 10,289,603 | 173,978 | 1.69 | 38.93 | 48.24 |
| Unlimited, timestamps | 5,075,549 | 234,635 | 4.62 | 79.05 | 152.92 |
| Unlimited, timestamps + telemetry | 5,167,666 | 326,070 | 6.31 | 77.77 | 160.13 |
| Above + resource endpoints | 5,184,424 | 254,864 | 4.92 | 77.41 | 159.26 |

Timestamp sampling roughly doubles foreground cost versus the unsampled control;
it is material, but no longer orders of magnitude. Sample sorting also substantially
increases complete-call time. The inline sampled and lightweight sampled controls
differ by about 2.7% throughput; noise prevents treating each small difference as an
isolated cost. Fixed-backend common-window construction occurs after foreground
timing, adding about 7 ms to mean call time in these runs. It has no online poller
or replay hook. Resource endpoint differences are below this series' variability;
the slightly higher measured rate does not imply instrumentation speeds execution.

Three online telemetry-on/off pairs, same trace, 10 ms polling, manual migration at
ID 200129, resources enabled: telemetry off mean 4,552,757 ops/s (SD 132,298), on
4,473,454 (SD 240,921), about 1.7% lower; mean foreground 88.02 vs 89.70 ms and mean
call 161.13 vs 172.70 ms. This combines replay callbacks, polling and windows and
does not isolate each component. Three pairs are insufficient for a precise small
overhead claim. Keep telemetry/resource runs labelled separately from primary
latency runs and recalibrate on the actual write-heavy trace.

Scheduled mode additionally pays FIFO/notification/producer cost. At 100k zero-spin,
dispatcher non-wait wall was 23.77 ms over about 705 ms; at 2M it was 531.77 ms over
about 701 ms. The residual includes preemption and is **not CPU instruction cost**.
Pacing/sleep time cannot be interpreted as slowdown versus an unlimited run.
Foreground OS CPU, explicit spin, sleep section and dispatcher residual are separately
exported; no fabricated pure scheduler cost is inferred by subtracting paced runtimes.

One unchanged checked-mode control with the identical 400,512-operation fingerprint
passed strong reference/read-result validation: 16,470 ops/s, 24.317 s foreground.
The lightweight timestamped mean was about 308 times that checked throughput.
This is a harness-cost comparison, not an index-speed or migration-benefit result.

## G-I. Telemetry and mutation accounting

Seven new CSV schemas: run, latency, operations, windows, migrations, controller,
replay. Existing CSVs are unchanged. Windows contain scheduled/dispatched/started/
completed counts, successful writes and replay applications, lambda/mu, mutation
classes, cumulative producer/client backlog, source/candidate sequences and lag,
queued/detached entries/estimated bytes, stage, model/preparation activity and
observation timestamps. A separate active global sequence uses a separate locked
read; it is not an atomic pair with sampled migration status. Missing observations
remain blank. Partial last windows divide by their actual duration.

Lambda counts successful foreground API returns; mu counts successful candidate
replay applications, including work subsequently discarded on cancellation. Both
use the same half-open wall interval. Sequence lag includes detached unapplied work,
even if the pending queue is empty. Lambda < mu is a diagnostic, not a convergence
proof. Short migrations can finish between polls; terminal status and replay events
remain, but transient lag peaks are not reconstructed. Tests include a synthetic
window with zero queued mutations and lag three from detached work.

Post-run actual-order replay distinguishes new inserts, overwrites, successful and
failed deletes; reinserts after successful deletion are a subset of new inserts.
The one-client 512-operation update phase produced 64 new inserts, 64 overwrites,
65 successful deletes, 63 failed deletes and one reinsert: 193 successful mutations.
Four-client outcomes can differ legally with actual lock acquisition order.

Trustworthy stage measurements reuse core snapshot, construction, active replay,
catch-up wall, preparation, gate wait, publication, reader drain, reclamation and
temporary-state-clear timers. Overlapping stages are not summed into a fabricated
total. Ready dwell and cancelled-candidate destruction are unavailable. PGM target
preparation/rebuild activity is measurable; preparation is blank for B+Tree targets.
Fixed PGM foreground rebuild count is available, but all online active-generation
foreground model work is not separately attributed.

OS working set, lifetime peak, private commit and process CPU remain process-wide
OS metrics from the unchanged wrapper, including trace/oracle/sample buffers.
Queued/detached payload bytes are logical estimates, not allocator or OS memory.
Never combine them into one generic migration-memory number.

## J. Cancellation configurations

Manual, controller with cancellation, and controller with workload-reversal
cancellation disabled are selectable. Disabled reversal retains core failure,
deadline/backlog, teardown and settlement cancellation. Default policy thresholds
are unchanged. Deterministic paused-building tests demonstrate enabled cancellation
versus disabled completion on the same reversal and retain a core backlog abort.
Three four-client CLI controls passed functional checks; their natural timings did
not force reversal during a long migration, so they do not measure cancellation
effectiveness. One additional PGM-to-B+Tree four-client smoke completed with exact
final state. No final ablation/direction sweeps were run.

## K. Prototype scale

Three single-point sizes, timestamps/telemetry/resources enabled, one client,
unlimited mode. Read/update/read phases increase with size; the update phase stays
512 operations. Thus these are practical-size checks, not an asymptotic complexity
study or matched cross-size workload. Manual online start is first-phase length+129.

| Initial keys / operations | Fixed B+Tree foreground ms | Fixed PGM foreground ms | Online manual foreground ms |
|---|---:|---:|---:|
| 256 / 100,512 | 17.98 | 21.65 | 21.82 |
| 1,024 / 400,512 | 77.43 | 160.80 | 85.11 |
| 4,096 / 800,512 | 176.90 | 1,696.48 | 202.54 |

Fixed PGM had 128 foreground rebuilds in each case. Foreground time per operation
grew about 10 times from smallest to largest despite retaining a small update phase.
The previous balanced 4,096-key/96,000-operation run took roughly 94 seconds; that
limitation is preserved in RESOURCE_CALIBRATION_RESULTS.md, not hidden by these
read-heavy measurements. No PGM optimization or official adapter was introduced.

Recommend **1,024 keys / 400,512 read-heavy operations** as a repeatable mechanics
calibration baseline, rather than retaining the previous 24,000-operation trace.
At 100k scheduled zero-spin, supplemental B+Tree/PGM/online runs each lasted about
4.006 seconds with about 40 full 100 ms windows and exact validation. That is a
usable prototype calibration duration. It is not a publication G5 write-pressure
workload: its short update phase is too small to establish sustained convergence.
Choose update-heavy/reversal phase durations separately after calibrating the
educational PGM cost; do not extrapolate read-heavy throughput to mutation load.

## L-N. Tests and verification

Two CTest registrations added (six small C++ test functions and two Python CLI
test methods). Tests cover schedule math/client assignment, timestamp ordering and
latency identities, schema widths/quoting/non-overwrite, same-window lambda/mu and
detached sequence lag, actual mutation classification/final-state verification on
all backends with one/four clients, ablation wiring, retained backlog safeguard,
exception/thread cleanup, disabled timestamps and child failure propagation.
No publication-sized workload was added to CTest. No index/protocol correctness
bug was exposed; runner input/telemetry hardening did not require core changes.

- Release: root documented configuration/build, **19/19 passed**, 10.17 s.
- Debug: documented debug preset/build, **19/19 passed**, 82.72 s.
- Runtime and both executable SHA256 hashes remained unchanged across final runs.
- git diff --check passed. Only source/tests/docs/configuration staged; generated
  outputs, binaries, CSVs, logs and the pre-existing literature DOCX excluded.

## O-P. Reproducibility and remaining work

Final evidence is retained locally under ignored
build/openloop_calibration_20261013_ce6420f8/:

- final-overhead-v2: 36 fresh-process overhead runs.
- final-scheduler: eight arrival/client/spin cases.
- final-scale: nine sizes/backends, six online telemetry runs, three control smokes.
- final-supplement: overload, three recommended-duration checks, reverse smoke.
- final-checked-control: one unchanged checked-mode run.
- *_plan_final.json, overhead_plan_v2.json: exact argument arrays; each child also
  records its full command, exit status, validated schemas and results in manifests.
- source_hashes_final.json, final_analysis.json, final_supplement_analysis.json:
  hashes and validated summaries. Earlier pilot/final-overhead outputs are preserved
  separately and excluded from these tables.

There are 67 successful final performance children (469 performance CSV files) plus
one checked child (four CSV files). Performance executable SHA256:
5970b520ebe9eaf32764fbd9f06d765f31108aa1122c32542f035c4d5cf2107b.
Source label is 5a737ac-openloop-final2-working-tree; the checkpoint contains the
measured runtime source. The commit hash is supplied by Git in the final report;
no self-referential committed hash is fabricated.

Reproduction uses the documented CLI, or a JSON list of {name, arguments} passed
to run_performance_cases.py. For the overhead series use the six table variants,
same 1024/200000,512,200000 trace, rotate their order left once per repetition, and
set raw operation CSV false. Rate/scale tables state the full trace rule; online
start ID, polling, source label and spin are above. Use fresh output directories.
analyze_performance_calibration.py validates selected manifests/schemas and produces
fresh JSON, without launching experiments. Local raw outputs are not a replacement
for packaging the eventual publication artifact.

Before publication sweeps: repeat rate/jitter/overhead calibration on the intended
write-heavy/reversal traces; predefine delivered-load and queue-growth acceptance
criteria; repeat both migration directions with meaningful overlap and uncertainty;
calibrate polling width to migration duration; separate primary latency from resource
runs; define controlled cancellation triggers and compare identical offered traces;
report CPU contention, startup/warmup, backend limitations and instrumentation cost.
Finite prepared queues consume trace-sized memory and provide no infinite-service
stability result. Closed-loop comparisons can hide overload; scheduled mode exposes
queue growth but does not make producer delay disappear. No race-detector/formal
proof, exhaustive allocator attribution or broader thread scalability claim exists.
No ADWIN/CUSUM, RL, hazard pointers, bulk loading, official PGM adapter, StorageEngine
integration, controller retuning or final research sweeps were added.
