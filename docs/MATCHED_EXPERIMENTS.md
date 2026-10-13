# Matched experiment harness

Milestone: 2026-10-13. This extends `ChangingWorkloadExperiment` with
`run_matched`, extends `BenchmarkRunner` with latency summarization, and extends
`BenchmarkReporter` with separate-schema output. Historical APIs and CSVs remain
supported. This is harness validation, not a publication experiment or speed claim.

## Inspection and reuse

The historical changing-workload runner generates a seeded operation stream but
starts empty, runs sequentially and reports phase averages. Its request and phase
types are reused. `DatasetGenerator::generate_sequential` supplies initial keys.
The existing steady-clock timing convention and reference-map contract are reused;
new per-request expected results are prepared before execution. Existing scripts
expect the historical flat schemas and cannot consume the new files unchanged.
The new executable intentionally does not link `MemoryFootprintExperiment.cpp`,
whose global allocation overrides would contaminate these runs. No allocator,
RSS or CPU accounting is added.

## Trace identity and reference correctness

`WorkloadTrace` contains initial key/value data, one-based operation IDs, phase IDs,
existing operation payloads, phase boundaries, expected point/delete/range results,
and the final `std::map` reference. `prepare_workload_trace` validates IDs, phase
ordering and initial-key uniqueness, then applies the complete trace to the map.
All this occurs before running any configuration. Never mutate a prepared trace.

The built-in generator is `PointUpdatePointV1`: sequential initial keys with
`initial-K` values; point-only phase, repeating upsert/delete/range/point phase,
and point-only phase again. MT19937 is seeded once. Modulo selection over twice
the initial key space gives reproducible hits/misses; this is not a claim of a
perfectly uniform access distribution. Upsert values identify their operation.
Custom phase lengths allow short reversals. No configuration draws random requests.

A defined little-endian FNV-1a fingerprint covers seed, initial entries and every
operation field. It is an identity check, not a cryptographic integrity check.
CSV metadata includes seed, generator, phase lengths, count and fingerprint.
Custom prepared traces must be archived by their caller; the four result CSVs do
not serialize arbitrary input traces. Preserve source/configuration with every run.

## Concurrent assignment and conflict order

Supported client counts in this milestone are one and four. Request assignment is
`(operation_id - 1) % clients`. Foreground threads are persistent for a run.

The scheduler builds contiguous waves of at most `clients` requests, never crossing
a phase boundary or the controlled trigger. Requests in a wave may run in any
order. Overlapping key/range accesses share a wave only if both are reads. Conflicts
end the wave, and every wave completes before the next begins. Thus independent
operations can be concurrent while every logically conflicting pair retains trace
order. Point results, delete returns, ranges and final contents remain comparable
to the same sequential reference. The scheduler is conservative and adds barriers;
it is not an unrestricted concurrency or scalability benchmark. Selection-window
observation order can still differ between concurrent clients.

## Configurations and synchronization

- Fixed B+Tree and fixed PGM: one external mutex covering each complete request.
- Historical `AdaptiveIndex`: the same external request mutex. Rebuild remains
  synchronous inside the request and blocks other callers. It retains its old
  three-way policy, including Hash. It is not a matched binary selector.
- Online AdaptiveCore: existing internal index synchronization, plus its optional
  controller. There is no harness mutex around online requests.
- Approved additional control: forced synchronous rebuild. A small facade maintains
  the source/canonical map, arms a replacement at the explicit boundary, then copies
  and builds the target under its mutex inside the next foreground request. This
  exposes the rebuild pause in foreground latency; other requests can wait on it.
  It uses the existing concrete backends and is not another online migration framework.

All configurations use the same backend order/epsilon, initial values and trace.
Fixed configurations naturally start in their fixed family. Requested initial family
and actual family are recorded separately. The historical constructor starts Hash;
untimed setup uses its public point/range API to reach the requested B+Tree/PGM family,
ending at an empty observation window. `LegacySetupOperations` records those
population/priming operations. Initial PGM model preparation is untimed for all
applicable configurations. These setup choices must remain explicit in comparisons.

The online source also serializes native requests per generation. Coarse wrappers
are therefore a defensible correctness reference for this prototype, while online
candidate construction/replay can overlap foreground work. There is no claim of
equivalent lock overhead, backend parallelism or production-grade comparators.

## Modes

Controlled mode starts online migration explicitly after the configured completed
trace prefix, and supports both B+Tree -> PGM and PGM -> B+Tree. No controller runs.
The forced synchronous control uses the identical boundary. Fixed controls remain
fixed; the historical adaptive configuration still follows its own policy and is
labelled separately. It cannot be used as an identical-trigger mechanical control.

Workload-driven mode runs the four required configurations. Only the online
configuration attaches `OnlineMigrationController`; the historical baseline keeps
its own existing selector. Policy thresholds are unchanged. Default CLI phases
are 256/256/256 operations, initial population 128, seed 2026, window 64,
persistence two, cooldown two. Small fixtures may configure window/persistence/
cooldown, never thresholds. Actual completion/cancellation is recorded rather than
forced to fit a narrative. Depending on phase duration and construction progress,
read/update/read can yield completed transitions or pre-publication cancellation.
The automated reversal fixture holds actual partial construction with existing
hooks until foreground completion; no such pause is imposed by the normal runner.

## Timing, events and limitations

Latencies use steady-clock nanoseconds from immediately before the backend call
through controller observation, when enabled. They include lock wait, legacy
rebuilds and control-window costs, but exclude result comparison and CSV output.
Samples are preallocated and stored by operation ID. Mean and nearest-rank p50,
p95, p99 and maximum are computed afterward; percentile rank is `ceil(p*N)`.

Foreground wall time includes wave coordination, explicit trigger calls and
per-request reference comparisons. Throughput is completed trace requests divided
by that wall time, not operations divided by summed service times. Total runtime
also includes foreground thread join, migration settlement and index/worker teardown.
Untimed setup, final validation (reported separately), quantile sorting and CSV
writing are excluded. Final validation duration is subtracted from the run interval.

Unavoidable instrumentation includes two clock reads/request, preallocated sample
stores, completion atomics, per-request comparisons, stage-status reads and event
allocation per migration/window. Controller decision history is copied after the
run. No synchronous per-request file writing occurs. These are instrumented,
closed-loop runs and can hide arrival-queue delay; open-loop studies are deferred.

Online stage records use the existing snapshot/drain hooks. Terminal status is
archived before a subsequent start resets it, or after final settlement. Cutover and
completion operation IDs are **observed contiguous completed-trace frontiers**, not
exact causal requests: a migration can cross requests within a wave, and terminal
completion can precede its observation. `BoundaryIdsExact=false` identifies this.
Start ID is the controlled prefix or the actual request whose controller issued
start. `SnapshotSequence` and `CutoverSequence` are exact core logical boundaries.
Synchronous IDs identify their triggering request/control prefix and are exact.

Migration rows include outcomes, direction, duration, available snapshot/build/
replay/barrier/drain times, replay count/batches/rate and maximum pending backlog.
Absent metrics are blank. Replay rate uses measured replay wall time, not CPU time.
Request/start/cancel counters distinguish attempted APIs from accepted controller
actions. Lost mutation count is blank: final-state differences do not establish
mutation provenance. Logical mismatch counts, exact result/reference equality,
exact-once trace execution and detected sequence/parity violations are separate.
No violation detected is not exhaustive proof of internal exactly-once application.

Every return follows foreground join, migration settlement, status collection and
index destruction (worker join). Foreground exceptions propagate after cleanup.
Timeout requests cancellation and waits again; cooperative core shutdown is not a
hard real-time guarantee. Supplied test hooks must return and cannot be left blocked.

## CSVs and invocation

`BenchmarkReporter::write_matched_csv` writes four files after execution and refuses
to overwrite them. Each row includes schema version, run/configuration/mode/source
label, trace identity, seed/phase lengths, requested/actual initial family, clients,
window/stability settings, backend parameters, snapshot/replay batch sizes, backlog
limit, migration/settlement timeouts, test-hook flag, compiler and C++ standard.

| File | Additional data |
| --- | --- |
| run_summary.csv | Runtime/throughput, validation time, migration outcomes/counts, controller actions/suppressions, exact correctness and teardown |
| latency_summary.csv | Samples, average, nearest-rank p50/p95/p99/max |
| migration_events.csv | One observed migration/rebuild; boundaries, phases, sequence/replay/backlog statistics, outcome/reason |
| controller_decisions.csv | One completed observation window; statistics, recommendation, action/reason, observed lifecycle |

`SourceLabel` defaults to `working-tree-unrecorded`; pass a frozen revision/patch
identity for research runs. `HooksEnabled` denotes user-supplied test hooks; normal
stage metrics are always instrumented. Historical analysis scripts are unchanged.

```powershell
.\build\AdaptiveCoreMatchedExperiment.exe --mode controlled --clients 1 --initial bplus --initial-size 64 --phases 64,64,64 --start-after 16 --run-id pilot-controlled --output build/pilot-controlled
.\build\AdaptiveCoreMatchedExperiment.exe --mode workload --clients 4 --initial-size 64 --phases 64,64,64 --window 8 --persistence 1 --cooldown 0 --run-id pilot-workload --output build/pilot-workload
```

Choose fresh output paths. The CLI emits all four configurations, plus the forced
synchronous control in controlled mode. It fails on correctness or teardown
violations. Small smoke results only establish that the harness runs, emits valid
schemas and preserves logical results. No performance findings are claimed.
