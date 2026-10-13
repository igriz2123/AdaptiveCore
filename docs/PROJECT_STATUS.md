# AdaptiveCore implementation status

Updated: 2026-10-08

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
