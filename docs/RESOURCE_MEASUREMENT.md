# Resource measurement and calibration contract

This milestone adds measurement to the existing architecture. It does not replace
OnlineAdaptiveIndex, its controller, the matched scheduler, or the historical
AdaptiveIndex. The native index implementations and policy thresholds are unchanged.
Migration edits add counters/timestamps under existing locks and an atomic applied
sequence observation. No new migration protocol or reclamation mechanism is added.

## Audit before implementation

The original matched executable executed four configurations (five in controlled
mode) sequentially in one process. It measured steady-clock latency and migration
stages, but no process CPU or process memory. Its target deliberately excluded
MemoryFootprintExperiment.cpp and continues to exclude it.

That legacy file overrides global new/delete using an unsynchronized pointer
table, tracking flag, and byte counters. Concurrent allocation/deallocation races
on those globals. Its open-addressed table also erases a slot without retaining a
tombstone, so a collision chain can be broken and a later release missed. Tracking
scopes do not establish complete process allocation lifetimes. Those results are
legacy single-thread diagnostics, not concurrent memory evidence. This milestone
does not repair or reuse that tracker.

A process peak cannot be attributed to a later configuration after earlier runs
have increased it. Working-set trimming is not a reliable peak-reset mechanism.
CPU counters are cumulative and can be differenced between samples; memory peaks
cannot be treated that way. Therefore resource runs use fresh processes.

## OS metrics and measurement boundaries

ProcessResources uses Windows GetProcessMemoryInfo and GetProcessTimes:

| CSV fields | Meaning |
|---|---|
| WorkingSetStartBytes / WorkingSetEndBytes | OS-reported current process working set |
| PeakWorkingSetBytes | OS lifetime peak working set observed at the end sample |
| PrivateCommitStartBytes / PrivateCommitEndBytes | OS PrivateUsage: process private committed memory |
| ProcessCpuUserMs / ProcessCpuSystemMs / ProcessCpuTotalMs | Differences of cumulative process CPU times across the measured call |

CPU sums all process threads, including foreground and migration threads.
FILETIME's 100 ns representation is converted by dividing by 10,000 to get ms;
it does not promise 100 ns effective accounting resolution. Small CPU deltas may
be zero or quantized. Working set includes shared pages, executable/runtime,
trace, oracle, samples, index, and temporary structures. Private commit is not
resident memory. Neither metric is named index memory.

Samples bracket run_research_measurement's experiment call: index initialization,
client/schedule setup, foreground, settlement, final validation, teardown, and
latency summarization. Trace construction occurs before the start sample; the
trace stays alive throughout the run. Thus the OS lifetime peak also includes
startup/trace construction, while CPU deltas exclude them. CSV writing and parent
logging occur after the end sample. The reported peak is not a peak restricted to
foreground time and does not include later CSV work.

Unavailable/failed API fields are empty, with ResourceMetricStatus describing the
reason. Non-Windows platforms explicitly return unsupported-platform, not an RSS
approximation. Unsupported-platform behavior is tested on Windows as well.

API semantics: [memory counters](https://learn.microsoft.com/en-us/windows/win32/api/psapi/ns-psapi-process_memory_counters_ex),
[process CPU times](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-getprocesstimes).

## Logical migration estimates and sequence observations

| Metric | Contract |
|---|---|
| LogCurrentEntries / LogPeakEntries | Retained mutation records, queue plus detached replay batch, including provisional records |
| LogCurrentEstimatedBytes / LogPeakEstimatedBytes | Sum of sizeof(Mutation) + optional stored value.size() |
| QueuedPendingEntries | Records in the pending queue, not the whole outstanding workload |
| InFlightReplayEntries / InFlightReplayEstimatedBytes | Retained records in detached replay, including applied records not yet destroyed |
| InFlightReplayUnapplied | Unapplied detached records, from sequence lag less queued records while migration is live |
| SnapshotEntries / SnapshotEstimatedLogicalBytes | Collected snapshot entries and sum of sizeof(Index::Entry) + value.size(); historical collected size, not current retained bytes |
| PreservedValueEntries / PreservedValueEstimatedBytes | Unscanned-key shadow-map entries (including tombstones), sizeof(map value_type) + stored value.size() |
| PreservedValuePeakEntries / PreservedValuePeakEstimatedBytes | High-water marks of that shadow state |
| CandidateEntries | Candidate size at construction/final/partial-stop checkpoints; no continuous candidate heap measurement |
| CandidatePgmModelBytes | Existing PGM segment-count times sizeof(segment); used segment records, not capacity/allocator/data bytes |
| RetiredGenerationPresent | Facade-owned retired generation during drain, not every external lease's ownership |

Object sizes include key, sequence, optional/discriminator, string object, and
padding where applicable. Value lengths are stored payload bytes, excluding a
terminator. Adding string lengths can double-count inline string storage. These
are explicitly estimates; deque blocks, vector capacities, tree/map nodes,
allocator metadata, and fragmentation are excluded. Do not sum overlapping
categories into a generic migration-memory figure. End-of-migration current
counters normally read zero; peaks preserve earlier occupancy. Live status can
observe nonzero shadow/in-flight/retired state. Terminal CSV is not a trajectory.
Record release is reflected when the worker reacquires the existing gate after
destruction; concurrent status may briefly retain the previous accounted occupancy.
These counters do not constitute an instantaneous inspection of the heap.

During capture, SourceSequence is the last successful captured source mutation.
It freezes when capture ends; later active writes are outside that interval.
CandidateSequence observes the last successfully applied candidate mutation via
an atomic store after each application. Internal batch bookkeeping and publication
parity checks are unchanged. SequenceLag = SourceSequence - CandidateSequence.
Cancellation retains the discarded candidate's last sequence as a historical
frontier; residual lag after cancellation is not a live backlog.

MaximumObservedSequenceLag samples the gap at successful source mutation commits.
It is an observed high-water mark, not a claim to reconstruct every transient
interleaving while the worker advances concurrently. MaximumBacklog remains the
maximum queued successful records. Detached progress can make queue size zero
while lag remains positive; a deterministic test verifies this case.

## Arrival, replay, stages, and PGM attribution

ArrivalMutationsPerSecond (lambda) = captured successful inserts/updates/deletes
divided by CaptureIntervalNs, from snapshot boundary creation until capture closes
at publication, cancellation, backlog limit, or failure. Reads and unsuccessful
delete attempts do not count. Writes after capture closes are outside the interval.

ReplayMutationsPerSecond (active mu) divides successful candidate applications by
the sum of active replay-batch times. These times include observers and retained
record clearing. EffectiveReplayMutationsPerSecond divides the same count by
CatchupWallNs: construction completion through publication or cancellation/failure
while catching up. This composite includes replay, preparation, hooks, and waiting.
Zero denominators leave rates unavailable. Lambda and mu use different intervals;
lambda < mu is a diagnostic comparison, never a formal convergence proof.

Trustworthy existing timings: SnapshotNs, BuildNs, ReplayNs, ModelPrepareNs,
CutoverLockWaitNs, CutoverBarrierNs, OldReaderDrainNs, ReclamationNs. Added
TemporaryStateClearNs times clear calls on temporary snapshot-shadow/log state,
including admission-lock reacquisition; it excludes later container-capacity
destruction and cancelled candidate destruction. CatchupWallNs overlaps replay,
model preparation, and gate/publication timing: never add it to those components.
Separate ready-state dwell and cancelled-candidate destruction are unavailable.
Stage hooks/waits are included where they fall within a stage's timer.

CandidatePgmModelRebuildCount uses PGM's existing counter after successful model
preparation. It includes construction rebuilds and later preparation rebuilds.
FixedPgmForegroundRebuildCount differences the same existing counter after initial
model readiness and after foreground. ModelPrepareNs measures candidate preparation
only. PGM construction's model work remains inside BuildNs; separate construction
model time and foreground rebuild duration are unavailable. Historical and active
online model generations are not inspected through new native-index APIs.
No PGM behavior/value-only-update optimization was introduced.

TraceNewKeyInserts, TraceExistingKeyUpdates, TraceSuccessfulDeletes and
TraceReinsertsAfterDelete are classified using the existing preparation oracle.
Reinsert is a subset of new-key insert, after a successful prior trace delete.
Migration event type counts cover only successful captured mutations. Trace IDs,
request representation, generation seed, and fingerprint are unchanged.

## Timing and calibration tiers

All wall/latency clocks use std::chrono::steady_clock and duration_cast<nanoseconds>.
Nearest-rank percentiles sort samples and use ceil(p*n)-1 deterministically.
Zero samples/durations are valid; rates guard zero denominators; negative input
samples are rejected. Latencies include backend admission/lock and controller
observation. Per-request reference comparison occurs after the latency sample but
inside foreground wall time. Online operation/frontier boundary IDs remain
approximate; mutation SnapshotSequence/CutoverSequence remain exact.

| Field | Boundary |
|---|---|
| TracePrepareNs | Trace/expectation generation only |
| InitializationNs | Index population and initial model readiness/legacy priming |
| ForegroundRuntimeNs | Scheduled requests and checks |
| TotalRuntimeNs | Foreground through settlement/destruction, excluding final validation |
| MeasuredCallNs | Entire experiment call including initialization, setup, validation, summarization |
| MeasurementEnvelopeNs | Measured call plus start/end resource sampling when enabled |

Direct tier is a calibration control: one client, same fixed backend/parameters,
same coarse admission mutex, same prepared trace, per-request timestamps/samples,
and final equality check. It executes directly without wave clients, completion
atomics, per-request oracle comparisons, or migration/controller events. Direct
OperationResultMismatchCount is unavailable, with OperationChecksEnabled=false.

Checked tier uses the existing matched harness, correctness checks and existing
migration/controller instrumentation. Instrumented tier additionally enables two
OS sample pairs. Migration/log/sequence counters remain baseline instrumentation
in both checked and instrumented runs; fixed-backend calibration does not isolate
their cost during concurrent migration. CSV writing is never foreground work.
Compare measured means of all three tiers, and also envelope minus call to bound
resource-sampling costs. Do not subtract a guessed constant from latency results.

## Isolation and execution order

The executable retains multi-configuration smoke mode, but instrumented mode
requires --configuration and executes exactly one run. It exclusively creates a
fresh output directory before running. The Python standard-library runner uses
subprocess argument arrays, shell=False, and hidden windows. It records commands,
repetition, execution-order positions, and child exit status in a manifest. Each
child independently regenerates the same deterministic seed/trace and writes one
result set. Fingerprints allow checking identity across processes. Failures retain
diagnostics and stop the parent; optional timeouts kill/wait for the direct child
and report exit 124. No automatic overwrite or parent heap measurement is used.

Rotate configuration/tier pairs left by repetition modulo pair count. For four
configurations, four repetitions put each in every position exactly once. Use full
cycles (e.g. 20 repetitions for four configurations) for later studies. Controlled
forced-rebuild comparisons can specify a fifth configuration and full five-run
cycles. This controls order, not temperature, caches, frequency, or background load.

Example (fresh output; preserve the source label of the actual build):

```powershell
python scripts/run_isolated_experiments.py --executable build/AdaptiveCoreMatchedExperiment.exe --output build/fresh-calibration --configurations bplus --tiers direct,checked,instrumented --repetitions 6 --initial-size 1024 --phases 8000,8000,8000 --mode controlled --clients 1 --source-label YOUR_CHECKPOINT
python scripts/analyze_resource_calibration.py build/fresh-calibration --output build/fresh-calibration-summary.json
```

## Before publication-scale G2/G4/G5 studies

Current clients are closed loop and conflict-ordered waves. Slow service delays
later requests and reduces achieved lambda. This can hide overload, soften backlog
growth, suppress cancellation, and omit queueing delay from service latency. A
non-growing backlog here does not establish convergence under independent arrivals.

The next benchmark extension should retain prepared operations and exact oracle
checks, add planned monotonic arrival timestamps and independent admission queues,
and record planned-arrival-to-completion plus service latency, queue wait/depth,
offered/achieved mutation rates and dropped/rejected admissions. Preserve necessary
conflict dependencies explicitly. Use a configurable finite admission bound and
schedule that continues while migration is slow. Do not implement a new controller.

Also needed: migration/log trajectories over common time windows, isolated
concurrent-instrumentation overhead calibration, repeated balanced seeds/trials,
multiple key/value distributions, direction and reversal/load studies, and
confidence intervals. The current PGM quadratic model construction and harness
handoff ceiling limit scale. This milestone documents those limits and does not
silently optimize them or run final sweeps.
