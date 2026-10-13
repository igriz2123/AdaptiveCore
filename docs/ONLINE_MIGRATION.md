# Online migration implementation

Implementation milestone: 2026-10-08. This is a correctness-first protocol
prototype, not a completed performance study or publication claim.

## Scope and API

`src/migration/OnlineAdaptiveIndex.*` is a separate `Index` implementation.
The existing `AdaptiveIndex` retains its synchronous switching path for comparison.
The new layer supports B+Tree and the existing educational PGM-inspired index,
integer keys, string values, one migration worker, and one in-flight migration.

```cpp
OnlineAdaptiveIndex index(IndexChoice::BPlusTree);
index.insert(1, "value");
index.start_migration(IndexChoice::PGM);
// Other client threads may keep using insert/find/erase/range/size.
index.wait_for_migration(std::chrono::seconds(5));
auto result = index.migration_status();
```

`start_migration` rejects Hash/invalid choices, returns false for the active choice
or another in-flight migration, and joins a finished worker before reuse.
`cancel_migration` is the external response to an obsolete target/workload reversal;
it returns false after cutover. No drift detector or new selection policy is
implemented here. `wait_for_migration` waits for a terminal state, including old
reader drain on normal completion, and returns false when the caller's wait expires.
It does not itself cancel migration. Worker migration timeout is a separate option.

## Snapshot without an O(N) foreground copy

The canonical `std::map` holds current values. The worker traverses it by key in
configurable small batches. Map iterators never survive unlocking the admission
gate. The snapshot vector grows outside that gate.

At migration start, a short gate-protected operation records sequence S and enables
mutation capture and snapshot preservation together. Before the first successful
write to an unscanned key, the old logical value is saved. An absent old value
is an explicit tombstone. Keys already scanned need no saved value.

The worker merge-scans current keys and saved keys. For a saved key it copies the
saved boundary value, not its new value. This also retains keys deleted before
their scan turn. Keys inserted after S are skipped by their saved tombstones;
insertions behind the cursor are absent from the snapshot and later arrive through
replay. Saved values are removed as their keys are consumed.

This reconstructs the logical state at S without cloning the entire map under
one lock. Each batch still briefly blocks admission and copies up to the configured
number of values; bytes copied, allocation latency and scheduling are not bounded
by that key-count limit. Total snapshot duration and per-request impact still need
measurement. Under unbounded incoming keys, completion may fail and timeout/limits
must be reported rather than hidden.

## Ordered mutations and candidate construction

Successful upserts and deletes receive increasing 64-bit sequence numbers. Reads
and unsuccessful deletes do not advance that sequence. A log slot is allocated
before modifying the live source. Replay requires contiguous sequence numbers
and successful deletes matching the candidate's logical state.

The candidate is private to the worker. B+Tree construction uses normal insertions
with cancellation checkpoints. PGM receives strictly sorted unique snapshot entries
through `bulk_load_sorted`, avoiding a redundant sort and adding cooperative
checks during copying and the existing model-building algorithm. The educational
model algorithm is preserved; an integer-span overflow is corrected by converting
both endpoints before subtraction. Baseline timings must account for the shared
model builder's new callback checks.

Replay batches are detached under the admission gate and applied outside it.
The queue is bounded by `maximum_pending_mutations`; at most one additional replay
batch is detached. This is a mutation-count bound, not a byte/RAM bound. Snapshot,
candidate, strings, and source storage are additional memory consumers.

If the pending queue reaches its limit, migration is cancelled and foreground
writes continue against the original source. A checked migration deadline provides
another abort condition. Cancellation checks are cooperative; a single allocation,
string copy, insertion or scheduler delay can still delay worker response.

## Publication and old readers

Each generation owns its concrete index and a mutex. This serializes operations
on the current non-thread-safe implementations, including PGM `find`, which may
rebuild its model. Concurrent clients are supported; parallel execution inside
one concrete index and lock-free progress are not claimed.

Readers pin a generation briefly under the admission gate and then operate under
its data mutex. Writers hold the gate and the current generation's data mutex;
they cannot acknowledge a mutation on an obsolete generation after publication.

Before publication, the worker prepares any dirty PGM model outside the gate.
Writes arriving during preparation cause another replay/prepare round. Cutover
takes the admission gate, checks cancellation/deadline, and publishes only when
the delta queue is empty and candidate sequence equals the source sequence.
There is zero residual replay and no model rebuild inside that barrier. This is
bounded algorithmic publication work, not a hard real-time latency guarantee.

Readers admitted before publication retain shared ownership of the old generation.
The worker waits for their leases and ownership to drain, then releases its last
reference outside the gate. New readers/writers continue on the new generation
during drain. A long-held lease can delay normal migration completion.
Ownership handoff is checked with notifications and a 10 ms polling fallback;
this can add drain latency and is not an optimized reclamation mechanism.

Explicit `ReadLease` handles represent already-admitted generation access. Reusing
such a handle after cutover intentionally observes the old generation; it is not
the live `Index::find` API. Destroying the owner joins its worker but does not wait
indefinitely for an external lease: the lease continues owning its generation.
As usual, callers must stop/join foreground operations before destroying their
`OnlineAdaptiveIndex` object.

## Cancellation, failures and instrumentation

Cancellation is permitted during snapshot, construction, catch-up and readiness.
The worker discards its private candidate and clears migration-only state outside
the admission gate. Cancellation cannot roll back an already-published generation.
Both directions use the same rules.

Pre-publication candidate/worker exceptions produce `Failed` and retain a usable
source. Existing concrete backends do not promise transactional rollback when a
foreground mutation throws; that case marks the facade fail-closed. This is not
crash recovery or a strong out-of-memory exception guarantee.

Status fields include source/target, boundary/candidate/cutover sequences, copied
and candidate entries, captured/replayed mutations, replay rounds, current queue
length and peak queued backlog. Durations cover snapshot, construction, replay,
model preparation, attempted cutover lock waits, publication work, reader drain,
reclamation, total migration, and request-to-cleanup cancellation latency.
Times are wall-clock durations, not CPU consumption. Aborted in-flight stage
work is included where tracked. These initial fields do not yet provide peak
bytes, individual request quantiles, or a full cancellation-efficiency analysis.

Optional stage, snapshot-batch, construction-progress and replay-progress hooks
run on the worker outside internal locks. `on_before_insert_gate` runs on the
foreground caller after value preparation and before acquiring the admission
gate. They enable deterministic tests and observation. They must return promptly and
must not call migration start/wait or destroy the owner. Hook time can affect
measurements; use unhooked runs for performance claims.
An observer exception before publication fails the migration. An observer error
after publication is recorded while reader drain continues; it cannot undo
publication or bypass safe reclamation. Other post-publication worker failures
are reported as `Failed` with `cutover_committed` still true.

## Verification and runnable smoke example

```powershell
cmake --build --preset release --parallel 4
ctest --preset release
.\build\release\AdaptiveCoreOnlineDemo.exe
```

The demo runs reader/writer clients during both directions and emits stage CSV
rows, then demonstrates an explicit reversal cancellation. It verifies logical
contents. Its small datasets, closed-loop clients, lack of repetitions and simple
trigger mean its timings are smoke outputs, not research results.

`IndexContractTests` runs seeded differential traces, integer boundaries,
deletion/reinsertion, range ordering, and duplicate updates against a reference
map for the four existing indexes and the online layer.

`OnlineMigrationTests` exercises both directions, repeated transitions, deleted
and updated unscanned snapshot keys, insertions behind/ahead of the cursor,
readiness-boundary writes, cancellation at each pre-publication stage, bounded
backlog, deadline abort, worker exception, surviving old readers, owner shutdown,
cooperative PGM cancellation, and concurrent foreground clients. Small six-operation
histories overlapping cutover are checked against legal sequential orderings
respecting completed-before-invoked edges. These sampled tests are not a formal
proof, exhaustive state exploration, or a race-detector result.

Remaining paper work includes matched concurrent fixed/synchronous baselines,
longer/open-loop workloads, p95/p99 measurements, byte-accurate memory accounting,
cancellation/convergence sweeps, and wider backend validation.

## Prototype baseline hardening — 2026-10-13

Four additional deterministic test functions cover twelve direction/phase/order
cases without changing the migration architecture:

- Foreground mutations after a candidate contains some, but not all, snapshot
  entries, in both directions. Exact final contents and replay sequences are checked.
- Foreground mutations after one mutation of a detached two-entry replay batch
  has been applied. New mutations require an extra replay batch; every applied
  sequence is checked for continuity, with exact final contents in both directions.
- Cancellation after partial construction or partial detached replay, in both
  directions, followed immediately by a successful migration. Checks cover the
  original generation, retained foreground writes, empty pending state, partial
  replay accounting and fresh restart sequences/counters. Candidate disposal is
  performed by the existing RAII cleanup path; these tests do not measure allocator
  reclamation or establish a general leak-free guarantee.
- Both publication/write admission orders, in both directions. The insert call
  is already in flight before publication. Handshakes permit either the writer
  or publication to acquire the gate first. An old-generation lease, cutover
  sequence, capture/replay counts and exact final contents verify the result.

Construction observation uses B+Tree insertion progress and PGM's existing
cooperative construction checkpoints. Replay observation runs after applying a
mutation, with the count still remaining in that detached batch. All new hooks
are optional and outside internal locks. Leave hooks unset for timing experiments.
The tests use condition-variable handshakes, not sleeps or scheduler luck.
