# AdaptiveCore research implementation and paper plan

Status: research direction approved by the user following faculty approval.
Endpoint: a research manuscript plus the implementation, tests, raw measurements,
and scripts needed to reproduce its evidence.

Project title: **AdaptiveCore: Online Migration Between Classical and Learned
Indexes Under Workload Drift**.

The user specified Morphtree (The VLDB Journal, 2024) as the primary motivation
paper on workload-driven internal structural adaptation. AdaptiveCore does not
reproduce Morphtree; it studies complete B+Tree/learned-family replacement.
See [RELATED_WORK.md](RELATED_WORK.md) for the verified publication entry.

The initial online protocol is implemented and documented in
[ONLINE_MIGRATION.md](ONLINE_MIGRATION.md). The dependency gates below remain
the evidence requirements for the paper; implementation alone does not close
the measurement, formal argument or evaluation gates.

Deadline, venue/page limit, team size, hardware, required datasets, and faculty
amendments are pending. Milestones below are dependency-based, not promised
calendar estimates. Until clarified, plan for a single-process in-memory C++17
system with integer keys, one migration at a time, and controlled concurrency.

## 1. Research question and scope

Once a target index has been selected, can B+Tree/learned-index migration preserve
logical correctness while reducing foreground disruption, and can cancellation
avoid unnecessary cutover when a workload reverses before completion?

Selection and migration are separate. First test migration with explicit target
requests. Later integrate an unchanged, clearly specified trigger. Do not change
the selector while comparing migration implementations; otherwise improvements
cannot be attributed to the migration mechanism.

This study does not introduce a new learned-index algorithm. Snapshotting,
mutation replay, reference-counted lifetime protection, and online rebuilding
are existing techniques. The intended contribution must be grounded in the
comparison ledger in [RELATED_WORK.md](RELATED_WORK.md).

## 2. Questions and evidence

| Question | Experiment | Required evidence |
| --- | --- | --- |
| Is migration correct in both directions? | Deterministic interleavings plus concurrent stress | Legal operation histories, exact contents, replay completeness, no stale acknowledged writes |
| Does it reduce foreground disruption? | Matched synchronous and online migration at the same trigger | Stage-specific p50/p95/p99/max latency, snapshot and cutover pauses, throughput |
| When does catch-up converge? | Controlled mutation arrival rates and replay budgets | Backlog over time, observed arrival/replay rates, completion or explicit timeout/abort |
| Does cancellation help short-lived regimes? | Reverse the workload during candidate build and catch-up | Avoided cutovers, wasted build/replay CPU, cleanup time, total runtime and latency |
| Are directions asymmetric? | Replay equivalent logical workloads in each direction | Build, catch-up, cutover, memory and first-query costs |
| What is the cost of running the machinery? | Fixed wrappers, logging-only controls, non-cancelling online control | Monitoring, canonical-map, logging, locking and construction overhead |

These are questions, not expected positive findings. A reduction in one pause
does not imply lower total runtime or better throughput.

## 3. Milestones and exit gates

### M0 — Verified test execution: completed

The nine existing project executables and two test-helper checks pass in Release
and Debug. This establishes that expectations execute; it is not complete
correctness coverage or validation of benchmark methodology.

### M1 — Logical correctness and paper protocol specification

Implement deterministic differential tests following [INDEX_CONTRACT.md](INDEX_CONTRACT.md).
Fix demonstrated defects without replacing the index implementations. Define
snapshot boundaries, mutation sequence numbers, lifetime ownership, cancellation
points, and failure behavior before concurrent implementation.

Exit gate: seeded traces and boundary cases preserve the same logical results;
the proposed protocol has explicit invariants and linearization points.
Paper output: interface semantics, scope, invariant list, protocol pseudocode.

### M2 — Credible workload and measurement infrastructure

Add explicit initial population, dataset size, operation mix, hit rate, range
selectivity, access distribution, duration, seed, and thread-count controls.
Decouple access drift, dataset-distribution changes, and operation-mix changes.
Retain the existing scenarios as historical tests, not the only study.

Record individual request observations, stage transitions and resource usage.
Validate CSV schemas and allocation tracking; isolate global allocation overrides
from ordinary timing experiments. The existing tracker is not thread-safe and
must not be used unchanged for concurrent memory measurements.

Exit gate: all systems receive matched workload specifications, measurements
have tested definitions, and one command reproduces a pilot result plus metadata.
Paper output: baseline tables, methodology and overhead attribution.

### M3 — Migration controller without background execution

Add a separate `OnlineAdaptiveIndex` implementing `Index`. Preserve the current
`AdaptiveIndex` as the historical synchronous baseline. Develop state transitions
and ordered replay deterministically before introducing worker threads.

Proposed states: Idle, Snapshotting, Building, CatchingUp, ReadyToCutover,
CuttingOver, DrainingOldReaders, Completed, Cancelled, Failed.

Record upserts and successful deletes with distinct mutation sequence numbers.
Capture a snapshot and enable delta recording under one protected boundary.
Replay into a private candidate, then verify exact logical parity at test hooks.

Exit gate: inserts, repeated updates, deletes, and reinsertion during the staged
transition cannot be lost or reordered; malformed replay fails safely.
Paper output: protocol state machine and replay correctness argument.

### M4 — Background construction and concurrent catch-up

Move candidate construction and replay to a managed worker. Add synchronization
to wrappers for the currently non-thread-safe indexes. PGM `find` can rebuild
its model; treating it as an unsynchronized read is unsafe.

Begin with a coarse-lock correctness reference and report serialization honestly.
Use identical synchronization for matched fixed and synchronous controls. More
granular locking is a separate optimization justified by measured contention.

Bound delta storage and specify behavior when replay cannot catch up: continue
within explicit limits or abort safely. Never silently drop mutations.

Exit gate: deterministic concurrent histories remain legal; candidate failure,
shutdown and backlog-limit paths retain an authoritative usable index.
Paper output: concurrency model and convergence measurements.

### M5 — Safe cutover and reclamation

Pin an index generation for readers using protected ownership; reference counting
is the initial candidate, not a claim to a novel epoch algorithm. Define lock
ordering and ensure writes cannot commit to an obsolete generation.

Restrict final residual replay work before taking the cutover barrier. If the
remaining work exceeds the configured limit, continue catch-up or abort.
Measure lock acquisition, residual replay and pointer-publication time separately.

The implemented online snapshot scan preserves boundary values on first writes
and copies small batches under the admission gate. Measure those admission
pauses independently: key-count limits do not bound value-copy or allocation time.
A cheap pointer swap does not make the whole migration nonblocking. Further
snapshot optimizations require matched controls and measured justification.

Exit gate: held readers survive cutover, post-cutover writes reach the new active
index, and old resources are reclaimed only after their owners release them.
Paper output: correctness argument and stage latency distributions.

Use 'measured cutover pause' rather than a hard real-time bound unless the design
and scheduler assumptions support such a bound. Record first-query PGM rebuilding
cost after replay; do not hide it outside the transition measurement.

### M6 — Cancellation and bidirectionality

Support B+Tree to PGM and PGM to B+Tree. Request cancellation during snapshot,
build, replay and readiness; define the race between cancellation and committed
cutover. Cancellation before publication discards the candidate, not live data.

Polling a cancellation flag around an existing monolithic bulk load does not
interrupt that bulk load. Either introduce cooperative builder checkpoints or
report deferred cancellation and its worst observed response time explicitly.

Exit gate: cancelled/failed candidates release worker, log and memory resources,
and both directions preserve the logical contract with subsequent writes.
Paper output: cancellation semantics, cleanup evidence, direction asymmetry.

### M7 — Controlled experiments and generality checks

Integrate a documented trigger after mechanism-only experiments work. Freeze
source/configuration for each experiment batch and keep the same trigger between
synchronous and online variants. The changing-workload phase label is evaluator
metadata, not input to an online policy.

Preserve the educational indexes for transparent internal comparisons. Before
claiming benefits for learned indexes generally, repeat key results with an
established learned-index implementation and a credible classical comparator,
using adapters to the same protocol. The official PGM construction algorithm
differs substantially from this prototype. Choose adapters after hardware and
deadline constraints are known; do not replace the historical backend silently.

Exit gate: results can be regenerated from saved inputs and support the exact
claims made. Unsupported generality is narrowed in the manuscript.
Paper output: main figures, ablations, negative findings, reproducibility package.

### M8 — Manuscript and artifact verification

Write the problem, related work, design and methodology during M1-M6. Draft
results only from actual measurements. Write abstract and conclusion after the
main claims are stable. Match the venue template once selected.

Exit gate: every claim maps to a proof argument, test, source or experiment;
figures match raw records; a clean checkout reproduces the documented study;
limitations, failed migrations and negative findings are retained.

## 4. Experimental design

Required internal controls: fixed B+Tree, fixed PGM, matched synchronous migration,
online migration without cancellation, and online migration with cancellation.
The original AdaptiveIndex is an additional historical reference; it alone is
not a fair concurrent baseline because it is currently unsynchronized and also
selects Hash. Fixed Hash is useful for broader context, not the central migration
comparison. An offline oracle may be explanatory but is not an implementable
online competitor.

Use initial populations selected by a scaling pilot, then vary dataset size,
read/update/delete/range mix, uniform versus hotspot access, and reader/writer
counts. Independently vary phase duration relative to measured migration time.
Include long regimes, brief reversals, repeated reversals, and sustained writes
that prevent catch-up. Use paired seeds and balanced execution order.

For rate experiments, distinguish offered mutation arrival rate from achieved
throughput. Include an open-loop/request-scheduled workload where resources allow;
a closed-loop client can hide stalls by reducing requests during blocking.
Report latency from scheduled arrival as well as actual service start when using
that mode. Retain timed-out and cancelled migrations as outcomes, not missing data.

Report request count and latency histograms with quantiles. Do not infer stable
p99 behavior from five tiny 256-request phases. Use sufficiently long measured
intervals established by a pilot and report variability across independent runs.
Set repetition and stopping rules before the final experiment batch.

Throughput is completed requests per measured wall-clock interval; report setup,
snapshot, construction, catch-up, cutover, reader drain and cleanup separately
while also retaining end-to-end costs. Report live and peak migration allocations
and, separately if available, process memory with clearly different definitions.

Synthetic traces are the initial controlled study. Choose real public datasets
after resource limits are known. Preserve meaningful key distributions: the
current 32-bit interface cannot silently truncate 64-bit keys or replace them
with ranks while claiming equivalent learned-index behavior.

## 5. Artifact structure and paper organization

Keep manuscript work under `paper/` once a format is selected. Save final runs
under `results/research/<run-id>/` with immutable raw data, configuration, trace
identifier, source revision/patch, compiler flags, hardware/OS, seeds, thread
counts, timing method, and analysis-script version. A commit alone is insufficient
when local changes exist. Separate pilot, correctness and performance records.

Paper organization: introduction and contributions; related work; scope and
semantics; migration design; correctness argument; experimental methodology;
results and ablations; limitations; conclusion. Include pseudocode and architecture
figures before implementation-specific class listings.

## 6. Working priorities

Seeded differential tests and the first protocol implementation now exist.
The next milestone is M2 and stronger protocol validation: matched concurrent
baselines and trusted request/resource measurements before performance claims.
Literature review and early
paper writing proceed alongside implementation. Calendar assignments and team
ownership will be added after the requested deadline and resource details arrive.
