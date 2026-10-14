# AdaptiveCore implementation status

Updated: 2026-10-14

## Final pre-sweep telemetry and matrix

Schema3 records raw status read spans and per-window coverage; delayed observations
are bucketed by actual read end and missed polling deadlines are skipped using a
separate zero-spin high-resolution timer. Freeze10ms common windows and conservative
publication/load outcome classification. Existing core/controller/native/generator
semantics remain unchanged.145 bounded pilot children passed exact-state validation.
The two-second new-insert pilot naturally reached backlog cancellation; write-only
reverse diagnostics converged through800k offered mutations/s without identifying
a capacity threshold. Short migration trajectories remain unavailable.

Current proposed manifest: configs/research_final_manifest.json,720 primary runs
(G2=80,G4=400,G5=240),20 paired seeds, independent two-second G5 offered exposure.
This supersedes the preserved880-run proposal. Estimated execution15.4min, with
19.2min planning reserve; not a measured final sweep. Full Release22/22 (13.55s)
and Debug22/22 (98.73s) passed; final helper-only checks also run after reporting
changes. See [PRE_SWEEP_TELEMETRY_RESULTS.md](PRE_SWEEP_TELEMETRY_RESULTS.md).
Final sweeps remain unexecuted and coverage/scheduler claims launch-gated.

## Research workload freeze and pre-sweep pilots

Numeric workload specifications, deterministic per-client mutation ownership,
phase metadata and explicit latency/convergence profiles are implemented. The user
authorized only the narrow sampling/window extension; migration/controller/native
semantics, checked mode and resource implementation remain unchanged. Captured-source
rates are separated from all foreground writes after timing. Stage-controlled reversal
uses the same OnlineAdaptiveIndex, not another migration framework.

71 pilot/calibration children passed validation, including an intended backlog abort.
Final Release/Debug passed 21/21 (10.18s/73.19s). Choose 2048 keys/4000 operations as
a proposed prototype scale; mutation shapes remain separate. PGM preparation dominates
some forward migrations, reverse replay capacity remains unidentified, and nominal
1ms status polling can cluster. The proposed final matrix is specified but not run
and trajectory/capacity claims retain explicit launch gates. See
[RESEARCH_WORKLOADS.md](RESEARCH_WORKLOADS.md) and
[RESEARCH_PILOT_RESULTS.md](RESEARCH_PILOT_RESULTS.md).

## Open-loop performance runner milestone

The separate performance executable now uses prepared WorkloadTrace inputs with
one/four persistent clients, scheduled arrivals or unlimited execution, in-memory
samples and exact post-run write-order/final-state validation. Checked mode, its
stronger read checks/waves and CSVs remain unchanged. Common windows align lambda,
mu, sequence lag, queue/detached estimates and actual observation timestamps.
The requested cancellation ablation adds only a default-enabled reversal option;
core safeguards, thresholds, migration protocol and native indexes are unchanged.

Release and Debug both passed 19/19 checks (10.17 s and 82.72 s). Calibration includes
67 performance children and one identical-trace checked control. Timestamp sampling
roughly doubles bare execution cost; zero-spin arrivals are bursty; spin improves
lateness at substantial CPU cost. Overload queue growth is observable. A 1024-key,
400512-operation read-heavy calibration at 100k lasts about four seconds, but cannot
establish sustained write-pressure convergence. PGM scaling remains a limitation.
See [PERFORMANCE_RUNNER.md](PERFORMANCE_RUNNER.md) and
[OPEN_LOOP_CALIBRATION_RESULTS.md](OPEN_LOOP_CALIBRATION_RESULTS.md).
Final G2/G4/G5 sweeps remain unstarted.

## Resource measurement and calibration milestone

Windows process CPU, working set, private commit, and lifetime peak working set
are available through a separate measurement wrapper. Instrumented runs execute
one configuration/trace in a fresh child process, with recorded cyclic ordering.
Migration status exposes retained log estimates, preserved-value estimates,
sequence lag, detached replay state, capture/replay rate intervals, and existing
stage/model diagnostics. Native indexes and controller policy are unchanged.
See [RESOURCE_MEASUREMENT.md](RESOURCE_MEASUREMENT.md) for metric definitions and
the remaining closed-loop/PGM/scheduler limitations. Measured calibration and
17/17 Release/Debug validation are recorded in
[RESOURCE_CALIBRATION_RESULTS.md](RESOURCE_CALIBRATION_RESULTS.md).
Final G2/G4/G5 sweeps are not begun.

## Scope

The user confirmed faculty approval for the proposed online, bidirectional,
abortable B+Tree/PGM migration direction. The final deliverable is a research
paper supported by a working implementation and reproducible experiments.
Migration work is now authorized; correctness and measurement prerequisites
still apply. New selection-policy research is separate from the migration study.

The implementation and paper roadmap is in [RESEARCH_PLAN.md](RESEARCH_PLAN.md).
Deadline, venue, team resources, and any faculty amendments are awaiting details.

## Reference baseline

- Reference commit: `550763a` (`Add adaptive effectiveness evaluation`).
- Existing design: in-memory C++17, one canonical map and one active index,
  synchronous rebuilding, operation-count policy.
- The historical Release run reported 9/9 targets passing, but its standard
  assertions were disabled by `NDEBUG`.
- Rechecking that commit with assertions enabled found 7/9 targets passing;
  PGM expectations and the changing-workload CSV header test failed.
- Historical performance data is preserved. A passing test suite is not
  evidence that AdaptiveIndex is faster or that memory measurements are valid.

## Milestone 1: trustworthy test execution — completed

Changes:

- Replace standard test assertions with checks that are active in every build.
- Verify successful checks evaluate once and false checks fail with a diagnostic
  even when `NDEBUG` is defined.
- Correct PGM expectations to preserve lazy rebuilding and the inserted value.
- Validate the changing-workload CSV header and all three row types, including
  empty optional fields and field ordering.
- Respect absent post-switch measurements when switching on the final request.
- Provide separate Release and Debug CMake presets under the ignored `build/`
  directory.

Acceptance: all nine project test executables and both helper checks pass in
Release and Debug. No index or policy implementation is changed by this milestone.

Validation on 2026-10-07: Windows, MSYS2 MinGW GCC 15.2.0, CMake 4.4.3, Ninja.
Both preset builds succeeded. `ctest --preset release` and `ctest --preset debug`
each passed 11/11 checks. The false-expectation subprocess exited with the required
failure status and diagnostic. This validates the existing suite's execution;
broader differential correctness coverage and measurement validation remain open.

## Next milestones

1. Shared logical contract and deterministic differential correctness tests for
   HashIndex, BPlusTree, PGMIndex, and AdaptiveIndex.
2. Validate workload configuration, CSV metrics, and allocation tracking.
3. Repeated baseline experiments with explicit initial population, request
   distributions, run metadata, and overhead attribution.
4. Build the approved migration mechanism in independently verified milestones.
5. Evaluate it against matched fixed and synchronous baselines, complete the
   literature comparison, and assemble the research paper and artifact.

## Online protocol: first implementation

`OnlineAdaptiveIndex` now implements incremental boundary-consistent snapshot
capture, sequence-ordered replay, background B+Tree/PGM candidate construction,
PGM model preparation before publication, zero-residual-replay cutover,
reference-counted old-reader safety and pre-cutover cancellation. Queue and
deadline aborts retain foreground service. The historical synchronous facade
remains separate. See [ONLINE_MIGRATION.md](ONLINE_MIGRATION.md).

Shared contract tests cover seeded traces and full integer boundaries. Migration
tests use deterministic stage handshakes and small concurrent-history checking.
An integer overflow in PGM segment key-span calculation was corrected. PGM
construction gained cooperative cancellation without replacing its model algorithm.

Release checks passed 13/13, and the migration test passed 20 repeated runs.
The runnable demo completed both directions with foreground clients and retained
the B+Tree on reversal cancellation. Debug checks also passed 13/13; affected
contract and migration tests were rerun after final worker/observer hardening.
The new migration, demo and test translation units pass GCC syntax checks with
`-Wall -Wextra -Wpedantic`. No race detector or formal proof has been completed.
Smoke timings do not establish performance benefits; paper-grade evaluation
remains the next milestone.

## Open limitations

- PGM is educational and model construction can be quadratic.
- B+Tree deletion does not merge or rebalance nodes.
- Key-distribution metrics do not affect the current selection policy.
- Analysis-window delay is not an implemented statistical change detector.
- The existing false-switch diagnostic is policy agreement, not a false-alarm
  guarantee.
- Allocation-tracker collision handling and scope cleanup require validation.
- Persistent pages, WAL, buffer pools, and crash recovery are a separate faculty
  scope decision, not assumed deliverables of the indexing experiment.

## Prototype baseline hardening — 2026-10-13

The existing 27-file uncommitted prototype was preserved while creating
`feature/online-migration`. `OnlineAdaptiveIndex` remains separate from the
synchronous `AdaptiveIndex`; neither B+Tree nor PGM was redesigned.

Four new deterministic migration test functions cover actual partial candidate
construction, writes during detached replay, partial-work cancellation followed
by immediate restart, and both foreground-write/publication admission orders.
Every area exercises both migration directions. Three optional observation hooks
provide the necessary interleavings outside internal locks. No correctness bug
was exposed and no protocol correction was required.

This is a correctness/reproducibility checkpoint, not workload-trigger integration
or a research experiment. Allocation-failure coverage, race-detector evidence,
byte-accurate memory accounting, convergence measurements and matched comparative
experiments remain open.

Validation for this checkpoint on Windows with MinGW GCC 15.2.0, CMake 4.4.3
and Ninja 1.13.2:

- Release: `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release`,
  `cmake --build build --parallel 4`, and
  `ctest --test-dir build --output-on-failure`: **13/13 passed**, 8.91 seconds.
- Debug: `cmake --preset debug`, `cmake --build --preset debug --parallel 4`,
  and `ctest --preset debug`: **13/13 passed**, 71.45 seconds.

The four functions were added to the existing `OnlineMigrationTests` executable;
the number of registered CTest checks remains thirteen. Suite durations are
validation runtimes, not index-performance measurements.

## Workload-driven online control — 2026-10-13

An optional `OnlineMigrationController` now connects synchronized operation-count
observations to the existing start/cancel APIs. Its binary B+Tree/PGM/Hold policy,
window/persistence/cooldown rules and event semantics are in [ONLINE_CONTROL.md](ONLINE_CONTROL.md).
The analyzer is reused behind a controller mutex. The synchronous baseline,
three-way policy, concrete indexes and migration core are unchanged.

New deterministic controller tests cover read and write/range preferences,
pre-cutover reversal, duplicate-command suppression, Hold, start stability,
publication winning a cancellation race, subsequent reverse migration and
repeated real request phases. Boundary-policy and concurrent-observer tests
also cover the reused observation path. No performance experiment is included.

Validation on Windows/MinGW GCC 15.2.0:

- Root Release configuration/build succeeded; full CTest passed **14/14** in
  9.40 seconds.
- Documented Debug preset configuration/build succeeded; full CTest passed
  **14/14** in 76.58 seconds.
- The thirteen previous checks remain registered; one controller executable
  contributes the new check. Existing migration tests are unchanged.

These are validation durations. No throughput, latency-benefit or cancellation-
efficiency measurement is claimed. The controller requires explicit observations
and coordinated ownership of lifecycle commands; its policy thresholds are an
initial heuristic, with concurrency schedule and event-history limits documented.

## Matched experiment harness — 2026-10-13

`ChangingWorkloadExperiment::run_matched`, shared `WorkloadTrace` preparation,
`BenchmarkRunner` quantiles and `BenchmarkReporter` multi-schema output now support
matched initial data and operation streams for fixed B+Tree, fixed PGM, historical
synchronous AdaptiveIndex and online index/controller. An approved extra forced
synchronous rebuild control enables identical-trigger mechanical comparisons.
The locked migration core, controller, historical baseline and backends are unchanged.

One/four-client execution uses deterministic assignment and conflict-preserving
waves. Controlled mode forces either direction; workload mode records the actual
policy behavior. Metrics, frontier-ID caveats, reference checks, teardown, schemas
and commands are documented in [MATCHED_EXPERIMENTS.md](MATCHED_EXPERIMENTS.md).
No CPU/memory measurement or publication-scale sweep is included.

Checkpoint validation on Windows/MinGW:

- Root Release build and full CTest: **15/15 passed**, 8.26 seconds.
- Documented Debug preset build and full CTest: **15/15 passed**, 78.63 seconds.
- New matched-harness check: 0.20 seconds Release, 0.43 seconds Debug.
- Seven small test functions cover all four configurations with one/four clients,
  conflicting trace order, both forced directions, forced synchronous latency,
  workload decision history, partial-build reversal, normal/exception teardown,
  quantiles, schema/quoting/non-overwrite behavior and invalid input.
- Three checkpoint smoke invocations (192 operations/run, 64 initial entries,
  common seed 2026 and fingerprint) produced 14 configuration runs and 12 CSVs.
  All reference/result/execution checks passed and latency summaries were sensible.
  Both controlled online directions completed. The workload-driven online smoke
  observed B+Tree -> PGM -> B+Tree -> PGM, with no assertion that this outcome
  repeats under every concurrent schedule.

Smoke files are retained under ignored `build/` outputs and labelled as a working-
tree harness run. They are functional validation, not research findings. Source
and test/configuration files form the checkpoint; generated files are excluded.
