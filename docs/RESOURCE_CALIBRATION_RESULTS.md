# Resource measurement and calibration checkpoint

Date: 2026-10-13. Branch: feature/online-migration. Base commit: 331d5bc.
This is calibration evidence, not final G2/G4/G5 experimental evidence.
The checkpoint commit message is Add resource measurement and experiment calibration.

## A. Measurement audit

Before editing, the matched executable ran all configurations in one process.
It had latency/stage timing but no OS CPU/memory measurements. The isolated target
excluded the unsafe legacy global allocation overrides. Those overrides have
unsynchronized global state and broken collision-chain deletion; their outputs
cannot support concurrent memory claims. Process CPU time can be differenced;
process lifetime peak memory cannot be meaningfully reset/subtracted between runs.
Fresh-process isolation is required for attribution to one configuration.

## B. Files and preserved architecture

New files:

- src/benchmark/ProcessResources.h and .cpp
- src/benchmark/ResearchMeasurement.h and .cpp
- scripts/run_isolated_experiments.py
- scripts/analyze_resource_calibration.py
- tests/ResourceMeasurementTests.cpp
- tests/IsolatedRunnerTests.py
- docs/RESOURCE_MEASUREMENT.md
- docs/RESOURCE_CALIBRATION_RESULTS.md

Updated files:

- .gitignore, CMakeLists.txt, README.md, docs/PROJECT_STATUS.md
- src/benchmark/MatchedExperimentMain.cpp
- src/benchmark/MatchedExperimentReporter.cpp
- src/benchmark/MatchedWorkloadExperiment.h and .cpp
- src/benchmark/WorkloadTrace.h and .cpp
- src/migration/OnlineAdaptiveIndex.h and .cpp

Migration modifications are additive diagnostic accounting, using existing locks
and an atomic applied-sequence observation. Candidate publication, sequence parity,
ordered replay, cancellation, generation ownership and reclamation architecture
remain intact. BPlusTree, PGMIndex, AdaptiveIndex and OnlineMigrationController
have no changes. Trace request representation and fingerprint are unchanged;
mutation classification uses its existing reference-map preparation.
No correctness failure requiring an index/protocol repair was discovered.

## C-D. OS metrics versus logical estimates

Windows GetProcessMemoryInfo supplies current/peak working set and private commit;
GetProcessTimes supplies user/system CPU deltas, summed across all process threads.
Working-set and private-commit endpoints are bytes, CPU fields are milliseconds.
Unsupported/error fields are blank with an explicit status. These are OS-reported
process values, not index memory. Peak working set is the lifetime peak observed
at the end sample and includes startup, runtime, prepared trace, oracle, indexes,
and temporary state. It excludes later CSV output. CPU deltas bracket the complete
experiment call after trace preparation, including initialization and validation.

Logical metrics distinguish retained mutation records, queued entries, detached
retained/unapplied entries, log payload estimates, snapshot entries/estimated
bytes, preserved-value current/peak estimates, checkpoint candidate entry counts,
used PGM segment bytes, and facade-owned retired-generation presence. Queued byte
estimates can be derived as total retained estimated bytes minus detached estimated
bytes. No allocator/RSS estimate is mixed with OS measurements. Formula caveats,
inline-string double counting, missing capacity/node/allocator costs, and frozen
terminal versus live status semantics are in RESOURCE_MEASUREMENT.md.

## E. Run isolation and reproducibility

One instrumented child executes one configuration, one deterministic trace, and
one result set. Python's standard-library subprocess API passes an argument array
with shell=False, captures diagnostics, propagates exit status, and optionally
kills/waits for timed-out children. Parent and child reserve fresh directories;
existing directories/results are refused. Commands, rotation positions and exit
statuses are recorded. The original multi-configuration executable mode remains
available for checked smoke runs, but cannot claim per-run lifetime peaks.

Evidence directory (ignored; preserved locally):

`build/resource_calibration_20261013_4e91c1d8/`

- calibration_source.json records runtime source/executable SHA256 hashes,
  base commit, compiler and processor identity.
- analysis_source_final.json records the later analysis-only grouping revision.
- calibration_summary_final.json validates and summarizes all saved runs.
- final-small, final-medium, final-larger are serial Release size calibration.
- overhead-repetitions contains six rotating repetitions per tier.
- reverse-medium and reverse-larger calibrate PGM-to-BPlusTree.
- overlap-medium exercises real capture/replay during the update phase.
- debug-medium is serial Debug size calibration.
- resource-smoke-4clients checks historical/forced/online resource paths.

Final measurements: 36 successful isolated runs, 144 CSV files, valid schemas,
reference equality, exact-once execution and no detected parity violations. Nine
earlier exploratory runs are retained separately; they are excluded from the
tables below. Builds/tests did not overlap final calibration runs. Runtime source
and both binary hashes were rechecked after measurement and remained unchanged.
No measured artifacts, executables, logs or unrelated documents are committed.

Host: Windows/MSYS2 MinGW GCC 15.2.0, C++17; AMD Ryzen 7 7435HS, 16 logical CPUs.
No CPU affinity, thermal/frequency control, or suppression of unrelated machine
activity was imposed. Single-point calibration is not an estimate of repeatability.

## F. Harness/resource overhead

Same seed 2026, 1,024 initial sequential keys, 24,000 operations (8,000 per phase),
fixed BPlusTree, one client. Six repetitions per tier, cyclic rotation of the three
tiers; each tier occupies each position twice. All tiers retain per-request clocks,
sample storage and final equality validation. Direct has no wave scheduler or
per-request oracle checking. Checked retains the existing harness; instrumented
adds process sampling. CSV writing is outside measurement.

| Tier | Mean throughput ops/s | Mean request ns | Mean p95 ns | Mean p99 ns | Mean complete call s |
|---|---:|---:|---:|---:|---:|
| Direct | 4,189,019 | 185.95 | 350 | 683 | 0.007219 |
| Checked | 17,957 | 1,222.65 | 2,400 | 4,217 | 1.339897 |
| Instrumented | 17,909 | 1,199.79 | 2,400 | 4,133 | 1.343797 |

Checked complete-call time is 185.6 times direct; direct throughput is 233.3 times
checked. This is combined scheduler/control-flow/cache/checking overhead, not an
isolated cost of one individual check. One-client wave handoff is a clear ceiling
in the current path. Small per-request service samples do not include parent/client
handoff wait. Throughput must not be described as raw index throughput.

The instrumented mean call is 0.291% above checked, while throughput CV is 2.20%
instrumented and 1.95% checked. These trials do not resolve a sampling-induced
slowdown. Directly measured envelope-minus-call cost for instrumented runs averages
24.47 microseconds, range 21.9-28.6 microseconds, about 0.00182% of mean call time.
It includes sampling and resource-result assembly. Migration/log/sequence counters
remain enabled in both matched tiers; their concurrent overhead is not isolated
by fixed-index calibration. Keep tier labels in every future result set.

## G. Timing and convergence diagnostics

Steady-clock nanoseconds, guarded zero denominators, deterministic nearest-rank
percentiles and negative-sample rejection were verified. Zero durations are valid.
Online operation/frontier IDs remain approximate. Snapshot/cutover mutation
sequences remain exact; no sampled operation ID replaces a sequence boundary.

Stage fields cover snapshot, candidate construction, active replay, candidate
PGM preparation, admission gate wait, publication, old-reader drain, old-index
reclamation and temporary-state clearing. CatchupWallNs is an overlapping composite
and must not be added to its components. Separate ready dwell, cancelled-candidate
destruction, initial-build model-only time and foreground model rebuild durations
remain unavailable.

The overlap calibration starts after operation 8,128, inside the update phase:

| Measurement | Observed value |
|---|---:|
| SnapshotSequence / CutoverSequence | 1,074 / 4,009 |
| Captured and replayed successful mutations | 2,935 |
| New-key inserts / overwrites / successful deletes | 984 / 984 / 967 |
| Maximum observed sequence lag / maximum queued backlog | 13 / 13 |
| Peak retained log entries / estimated bytes | 13 / 805 |
| Capture interval | 500.333 ms |
| Catch-up wall interval | 498.531 ms |
| Active replay interval | 5.101 ms |
| Arrival lambda | 5,866.10 mutations/s |
| Active replay mu | 575,399.94 mutations/s |
| Effective catch-up replay rate | 5,887.30 mutations/s |
| Candidate preparation interval / rebuild count | 490.972 ms / 575 |
| Final sequence lag / current retained log | 0 / 0 |

Candidate preparation dominates this single observation. Active replay mu omits
that work; its large value is not proof of easy convergence. Lambda and effective
mu are interval-dependent diagnostics. This is instrumentation verification, not
a G5 result. Current metrics lack common-window time-series rate trajectories.

PGM model activity is measurable as candidate rebuild counts and existing
preparation intervals, plus fixed-PGM foreground rebuild counts. Fixed PGM performed
500, 2,000 and 8,000 foreground rebuilds at the three points below. Separate
foreground rebuild durations and all active online generation counts are unavailable.
No PGM optimization was made.

## H. Size calibration matrix

One serial Release observation per row, clients=1, seed=2026, controlled trigger
after operation 128. Call seconds include initialization/setup/final checking;
foreground-through-settlement total seconds exclude initialization/final checking.
Working-set MiB are whole-process peak values, not index footprints.

| Initial keys / operations | Configuration | Init ms | Call s | Experiment total s | Peak WS MiB | Migration ms | Candidate build ms |
|---|---|---:|---:|---:|---:|---:|---:|
| 256 / 6,000 | Fixed BPlusTree | 0.138 | 0.397 | 0.397 | 6.26 | unavailable | unavailable |
| 256 / 6,000 | Fixed PGM | 0.073 | 0.500 | 0.500 | 6.24 | unavailable | unavailable |
| 256 / 6,000 | Online BPlusTree to PGM | 0.170 | 0.366 | 0.366 | 6.05 | 0.414 | 0.104 |
| 1,024 / 24,000 | Fixed BPlusTree | 0.580 | 2.463 | 2.458 | 9.38 | unavailable | unavailable |
| 1,024 / 24,000 | Fixed PGM | 0.900 | 2.730 | 2.726 | 9.65 | unavailable | unavailable |
| 1,024 / 24,000 | Online BPlusTree to PGM | 0.596 | 2.599 | 2.596 | 9.80 | 1.832 | 1.239 |
| 4,096 / 96,000 | Fixed BPlusTree | 1.822 | 7.537 | 7.523 | 23.02 | unavailable | unavailable |
| 4,096 / 96,000 | Fixed PGM | 12.573 | 94.405 | 94.382 | 22.82 | unavailable | unavailable |
| 4,096 / 96,000 | Online BPlusTree to PGM | 2.738 | 84.490 | 84.476 | 23.09 | 20.914 | 19.200 |
| 1,024 / 24,000 | Online PGM to BPlusTree | 0.996 | 1.345 | 1.341 | 9.57 | 1.159 | 0.635 |
| 4,096 / 96,000 | Online PGM to BPlusTree | 13.593 | 4.860 | 4.838 | 23.32 | 3.127 | 2.256 |

The observed initial PGM candidate build rises from 1.239 ms to 19.200 ms for
four times the keys (15.49 times), consistent with its repeated-prefix fitting
implementation. This is neither an asymptotic proof nor a general PGM library
claim. The large update/read trace also causes repeated model construction and
makes PGM-serving configurations disproportionately expensive.

Medium Debug measurements, same trace/backend settings: fixed BPlusTree call
1.475 s, init 3.559 ms, peak working set 9.74 MiB; fixed PGM call 17.715 s,
init 8.756 ms, peak 9.43 MiB; online BPlusTree-to-PGM call 18.064 s,
init 4.487 ms, peak 9.75 MiB, migration 11.706 ms/build 10.317 ms.
Debug is practical for small correctness cases, expensive for repeated PGM runs
even at medium size. The largest Debug trace was not run; its duration is unknown.

## I. Recommended starting scale

Use 1,024 initial keys and 24,000 operations (8,000 per phase) as the first
repeatable experiment size for this implementation, with Release measurements
and small Debug correctness checks. Keep 256/6,000 for smoke and 4,096/96,000 only
as a limited upper calibration/stress point. These sizes were selected from
measured runtimes, not round-number prestige.

This is an implementation-specific initial research setting, not a claim that
1,024 keys represent database-scale workloads. Larger publication-scale settings
must be justified after scheduler/load controls and PGM cost characterization.

## J-K. Repeatability and future repetition count

Six isolated instrumented fixed-BPlusTree trials at the recommended setting:

| Statistic | Mean | Sample SD | CV | Min-max |
|---|---:|---:|---:|---|
| Throughput ops/s | 17,909.49 | 393.42 | 2.20% | 17,351.40-18,476.87 |
| Complete call s | 1.343797 | 0.029466 | 2.19% | 1.301893-1.386217 |
| p50 service ns | 1,016.67 | 40.82 | 4.02% | 1,000-1,100 |
| p95 service ns | 2,400.00 | 63.25 | 2.64% | 2,300-2,500 |
| p99 service ns | 4,133.33 | 103.28 | 2.50% | 4,000-4,300 |

These p-values are means/variations of per-run quantiles, not a pooled percentile.
The earlier singleton fixed-BPlusTree medium calibration was much slower (2.463 s)
than this series. Do not silently pool distinct calibration series or trigger
positions. Short stable trials do not establish immunity to machine-state drift.

Start future studies with 20 repetitions per setting across balanced seeds/order,
then increase if confidence intervals, tail variation or drift require it. Twenty
is a conservative initial design, not a sample-size proof from six observations.
Report distributions/intervals and investigate outliers; do not discard them by
default. Recalibrate after scheduler or arrival-process changes.

## L. Balanced order

Rotate the ordered configuration list by repetition modulo list length; record
Repetition and ExecutionOrder in every CSV and the exact command in the manifest.
Four-configuration studies use complete four-repetition cycles; five-way controlled
studies can include the forced rebuild comparator and use five-repetition cycles.
Twenty repetitions is divisible by both four and five. Calibration tiers used
six repetitions, a complete number of three-position cycles. If tiers are jointly
rotated with configurations, choose a full cycle of that larger product instead.

## M-O. Tests and validation

Added two small CTest targets. ResourceMeasurementTests checks valid/nonnegative
OS sampling, unsupported and invalid-delta contracts, retained log byte arithmetic,
non-falling peaks, cleanup/restart, preserved-value accounting, exact detached
sequence lag, mutation classification, zero quantiles, metric units and CSV
overwrite refusal. IsolatedRunnerTests checks deterministic balanced rotation,
real child success/failure, exit propagation, timeouts, paths with spaces, fresh
outputs, and refusal to measure multiple configurations in one process.

- Release: cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release;
  cmake --build build --parallel 4; ctest --test-dir build --output-on-failure.
  **17/17 passed, 11.78 seconds.**
- Debug: cmake --preset debug; cmake --build --preset debug --parallel 4;
  ctest --preset debug. **17/17 passed, 85.10 seconds.**
- git diff --check passed. All 144 final CSVs passed width/unit/metric/reference
  validation. Online terminal records passed sequence/type/log/parity consistency.

## P-Q. Checkpoint and remaining limits

The commit is identified by git log for this document; its message is fixed above.
No push is performed. Only source, tests, documentation and configuration are
included. An unrelated untracked AdaptiveCore_Literature_Audit_Report.docx appeared
during this work and is preserved outside the checkpoint.

Process resource attribution is now defensible, but throughput/convergence
experiments are not yet publication-ready. Next prerequisites are a calibrated
low-overhead request scheduler, independent scheduled arrivals with admission and
queueing metrics, common-window lag/arrival/replay trajectories, concurrency-specific
telemetry-overhead measurement, balanced repeated seeds/distributions/value sizes,
and the planned direction/reversal/load studies. Closed-loop backpressure can hide
overload and make migration look easier to converge. Peak process memory includes
the oracle/trace; logical byte estimates are not allocator usage. Sequence-lag
high-water marks are explicitly observed rather than exhaustive. Foreground online
PGM model duration/count attribution is still incomplete. No ADWIN/CUSUM, RL,
hazard pointers, B-link changes, new BPlusTree bulk loading, official PGM adapter, StorageEngine
integration, controller retuning or final publication sweeps were added.
