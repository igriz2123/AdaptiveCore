# Open-loop research performance runner

Full timing remains the default. The later research milestone adds an explicitly
selected reduced timing profile, version-2 performance metadata, and captured-source
rate accounting; see [RESEARCH_WORKLOADS.md](RESEARCH_WORKLOADS.md). Checked-mode
schemas remain unchanged. Reduced-profile unavailable fields must not be read as zero.

The existing matched executable is **Correctness / Checked Mode**. Its conflict-
preserving waves, per-request oracle checks, final-state checks, CSV schemas and
tests are unchanged. Its throughput measures that deterministic harness and must
not be the primary publication throughput path.

AdaptiveCorePerformanceExperiment is a separate execution path using the same
prepared WorkloadTrace, seed, operation IDs, workload definition and fingerprint.
It calls the existing indexes/controller/migration implementation; it does not
introduce another migration framework. Native indexes, synchronous AdaptiveIndex,
OnlineAdaptiveIndex protocol and ProcessResources implementation are unchanged.

## Retained correctness evidence

Native BPlusTree/PGM/historical operations use an external mutex because those
indexes are not thread-safe. Online reads use the existing lease/generation path.
Online foreground writes use a wrapper writer mutex around the API call and a
preallocated operation-ID journal. Core writes are already serialized by its
admission gate; this wrapper adds measurable admission/journal overhead and makes
the journal reflect actual successful API ordering. It does not impose trace-ID
order across clients. Different backends can produce different legal interleavings.

No harness reference-map/set lookup or update occurs on the timed foreground path.
After clients stop, migration settles and background sampling stops, replay the
write journal against a reference map. Classify inserts/overwrites/deletes/reinserts,
verify delete return values, and compare the full final index contents exactly.
Also verify every operation executed once and migration terminal parity/failure
conditions. For online runs, the final global mutation sequence must equal the
initial insertion count plus successful foreground insert/overwrite/delete count.
The backend's own canonical map/policy work remains normal index work.

Performance mode does **not** prove concurrent read linearizability or compare a
read with one predetermined sequential oracle value. It discards returned read
values after the ordinary API call. SequentialOracleEqualDiagnostic is informative,
not a success criterion with reordered concurrent writes. Strong read-result and
deterministic synchronization validation remains in checked mode and existing tests.
Publication workloads must retain both validation and performance runs.

## Execution and scheduler

- DirectCalibration executes one client inline. It is a fixed-backend calibration
  control, with optional timestamp sampling; it still validates final journal state.
- UnlimitedClosedLoop uses one or four persistent threads, each consuming positions
  client, client+clients, ... without wave barriers or a producer. There is no
  independent offered rate. Scheduled/dispatch timestamps equal actual start for
  each operation, so queue delay is zero by definition in this mode.
- ScheduledOpenLoop has one producer and a preallocated FIFO per client. Operation
  position p goes to p modulo clients. The producer continues offering arrivals
  while clients are busy, with no wait for request completion. Queues can retain up
  to that client's finite prepared trace; no requests are silently dropped. Clients
  drain after the producer finishes. It is a finite-trace experiment, not an
  infinite bounded-buffer overload service.

All times are relative steady-clock nanoseconds from the single experiment start
latch, after initialization/thread setup. Scheduled time for zero-based position p
is floor(p * 1e9 / offered_rate). The same nominal schedule is regenerated for all
backends. It does not force identical dispatch/completion or lock acquisition order.

Windows uses an unnamed high-resolution waitable timer when available, otherwise
an explicitly recorded steady-clock sleep fallback. Relative timer durations are
rounded upward to 100 ns units; this representation is not an accuracy promise.
Waits use chunks no larger than 50 ms for failure-stop responsiveness. An optional
0..1000 us near-deadline spin region is recorded; default is zero. Spinning may
consume a full producer core at high rates. Never infer precision from the API flag:
calibrate actual lateness and CPU cost before choosing a rate/spin configuration.

API reference: [CreateWaitableTimerExW](https://learn.microsoft.com/windows/win32/api/synchapi/nf-synchapi-createwaitabletimerexw).

## Latencies and scheduling error

Each sampled operation records ID, client, scheduled time, dispatch/enqueue time,
actual start (after dequeue, before backend admission), and completion (after backend
and controller observation). Mutation completion has a separate API-return timestamp.

| Definition | Nanosecond arithmetic |
|---|---|
| Scheduler lateness | dispatch - scheduled |
| Queue delay | actual start - scheduled |
| Queue wait after dispatch | actual start - dispatch |
| Service latency | completion - actual start |
| Response latency | completion - scheduled = queue delay + service latency |

Service includes backend/writer mutex waiting, core admission, migration initiation
on the designated operation, and controller observation. It excludes dequeue wait.
Foreground wall runtime includes client startup-latch release through client joining.
Latency arithmetic is exact for the captured timestamps, whose clock resolution is
finite. Nonnegative samples and deterministic nearest-rank percentiles are checked.
When timestamp sampling is disabled for overhead calibration, percentile/time fields
are unavailable, not synthetic zeros. Scheduled mode and telemetry require sampling.

DispatcherRuntimeNs spans the producer loop. DispatcherSleepSectionNs sums the
timer-setup/wait sections, including oversleep; DispatcherSpinNs sums explicit spin
sections. DispatcherNonWaitWallNs is their residual and includes schedule arithmetic,
queue locking, timestamp stores, notifications and OS preemption. It is wall time,
not CPU time or an isolated instruction cost. A paced run's deliberately longer
wall time must not be reported as scheduler overhead without accounting for pacing.

## Common-window telemetry

All half-open windows use the same origin and configured width, default 100 ms.
The last interval may be shorter and is explicitly marked partial. Scheduled,
dispatched, admitted and completed counts are assigned from their recorded event
timestamps. Successful foreground mutations use mutation API-return timestamps;
successful candidate applications use existing replay-hook timestamps. Thus lambda
and mu divide counts from the **same interval** by its actual width. Failed deletes
do not contribute to lambda. Candidate applications later discarded by cancellation
still count as work, not committed migration benefit. Lambda < mu is diagnostic,
not a convergence proof.

Mutation classifications are derived after timing by actual write-journal replay:
new-key insert, existing-key overwrite, successful/failed delete, and reinsert after
a successful earlier delete (a subset of new inserts).

Window cumulative counts expose:

- OfferedNotAdmitted = scheduled - started; includes producer lateness and client queue.
- DispatchedNotStarted = dispatched - started; isolates queued delivered requests.
- ActiveRequests = started - completed.

Online status is periodically sampled for source/candidate sequences, sequence lag,
pending and detached records/estimated bytes, stage, preparation cumulative time
and candidate model count. Actual read start/end and observation lateness are
recorded. Schema3 buckets state by actual read end, exports observation count and
first/last read coverage, and retains every raw read in performance_observations.csv.
The independent zero-spin high-resolution observer skips missed deadlines; no
catch-up polling, interpolation or carry-forward. A delayed observation is not a
reconstructed historical endpoint. The
observed migration ordinal is callback-derived and is not a core generation/epoch.
Missing endpoint observations remain blank; short migrations may finish between
polls. SourceSequence has the existing capture-boundary/frozen-terminal semantics;
it is not the later active index's global sequence after publication.
ActiveMutationSequence is a separate gate-protected global counter read within
the recorded observation span. These two reads are not an atomic pair; do not
subtract the global counter from CandidateSequence to reconstruct migration lag.

Replay timestamps and sequences are exported separately, allowing offline rebinning.
Do not derive mu from resettable per-migration batch counters or combine it with a
lambda computed over another stage's duration. The original logical-byte estimate
caveats and observed-versus-exhaustive lag maximum remain in RESOURCE_MEASUREMENT.md.

## Stages, control and resources

Terminal migration records retain exact snapshot/cutover sequences and existing
snapshot, build, active replay, catch-up wall, PGM preparation, gate wait, publication,
reader drain, reclamation and temporary-state clearing timings. Catch-up wall overlaps
its components. Ready dwell and cancelled-candidate destruction remain unavailable.
Start/terminal observed timestamps are observer times, not replacements for core
boundaries. Candidate model counts/preparation time are available where exposed;
foreground model counts are available for fixed PGM, not all active online generations.
PGM preparation timing is blank for a B+Tree target because no PGM work occurred.

Three online configurations use the existing controller:

1. Manual target: start before one designated operation ID, once.
2. ControllerCancellationEnabled: existing observation policy and thresholds.
3. ControllerReversalCancellationDisabled: the same policy with one default-enabled
   controller option set false to suppress only reversal-driven cancel calls.

This six-line additive controller change is necessary for the requested ablation.
Core backlog limits, deadline/failure cancellation, shutdown, and settlement cleanup
remain active. Disabled reversal does not disable all cancellation. Suppression is
explicitly recorded in controller decisions. No threshold retuning was introduced.

ProcessResources is reused unchanged. Whole-call CPU/endpoints include initialization,
post-run validation, latency sorting and window construction; CSV output is excluded.
Foreground CPU has a separate OS-query bracket around latch release/client joining,
including producer, foreground, sampler and migration threads. Query brackets differ
from wall boundaries by endpoint API work. CPU is milliseconds; core-equivalent
percent is CPU/wall * 100 and can exceed 100% for multiple threads. Short deltas can
be zero/quantized. Working set/private commit/peak remain whole-process measurements,
including prepared oracle/trace/sample buffers, never index memory.

## Outputs and reproducibility

One executable invocation is one run. Eight files are written only after timing:
performance_run.csv, performance_latency.csv, performance_operations.csv,
performance_windows.csv, performance_migrations.csv, performance_controller.csv,
performance_replay.csv, performance_observations.csv. Existing checked CSVs remain unchanged. Every row records
seed/fingerprint, backend, arrival/control mode, clients, rate, spin, sampling flags,
window size, source label, repetition/order, compiler and core options.
Schema3 also records publication hook bounds, last successful write return/planned
arrival/dispatch, cumulative exact event counts and target construction strategy.
See [PRE_SWEEP_TELEMETRY_RESULTS.md](PRE_SWEEP_TELEMETRY_RESULTS.md) for the selected
10ms window, outcome/coverage rules and proposed primary manifest. Earlier saved
schemas remain readable; the new offline manual-migration trajectory analyzer needs
schema3 raw observations and does not reinterpret old nominal bins as exact state.

scripts/run_performance_cases.py executes a supplied JSON plan serially using argument
arrays, shell=False, fresh output directories and child exit-status manifests. It
validates schemas, final checks, sample counts, window conservation and rate arithmetic.
It does not automatically run final research sweeps. Operation CSV can be disabled
for large calibration output while samples remain in memory and summaries persist.
scripts/analyze_performance_calibration.py reads selected validated output directories
and produces fresh JSON summaries without starting any experiments. Calibration
measurements and limitations are in [OPEN_LOOP_CALIBRATION_RESULTS.md](OPEN_LOOP_CALIBRATION_RESULTS.md).

```powershell
build/AdaptiveCorePerformanceExperiment.exe --backend bplus --arrival scheduled --rate 100000 --clients 1 --initial-size 1024 --phases 200000,512,200000 --spin-us 0 --source-label YOUR_CHECKPOINT --output build/fresh-performance
build/AdaptiveCorePerformanceExperiment.exe --backend online --control no-cancel --arrival scheduled --rate 100000 --clients 4 --initial-size 1024 --phases 8000,8000,8000 --source-label YOUR_CHECKPOINT --output build/fresh-ablation-smoke
```

This runner supplies experiment mechanics, not publication conclusions. Calibration
must distinguish nominal offered load from delivered load and report burstiness,
CPU cost, producer lateness, queue growth, and the educational PGM scaling limitation.
