# Migration backend construction

Current integration starting point: `89b6997189f0876f984d05fd1c2f29898b082322`, on
`feature/pluggable-migration-backends`; updated 2026-12-08. The research checkpoint remains
`fe6e2386e1338d3f932d4ed6c88878e156a5baf1`. No primary sweep is rerun, and no
historical result, configuration name, construction label or research gap is changed.

This engineering milestone adds official Dynamic PGM through the existing backend
strategy. All six directed migrations are supported when the optional adapter is
enabled. OnlineAdaptiveIndex.cpp, its public header and the migration protocol are
unchanged. Existing automatic policies continue to choose their original families.

## Historical hardcoding audit and extraction

Line references and dispositions below record the original extraction at
`bc66f3728a1614da37f21a3848b6e3a256c36551`, before `89b6997`. They describe that
two-family refactor; the additional identity/factory support is documented below.

| Category | Audited occurrences | Disposition |
|---|---|---|
| A. Identity | Generation choice at line 23; constructor/status initialization at 84–89; choice validation at 241–242; choice/status reads elsewhere. Header defaults remain BPlusTree and options retain B+Tree order/PGM epsilon. | Keep IndexChoice/status identity. Move supported-choice validation to the two-family strategy lookup. Keep the same rejection diagnostic and validation before lifecycle locks. |
| B. Construction | Concrete includes at 3–4; make_generation at 99–106; candidate creation at 440. | Move concrete constructors into MigrationBackend.cpp. Generation still uniquely owns an Index, with a non-owning immutable strategy pointer. |
| C. Snapshot loading | PGM sorted/bulk loading and B+Tree incremental loop at 441–455. | Move only loading into the corresponding strategy. Snapshot boundary, preservation, merge scanning and vector assembly at 385–434 remain protocol-level. |
| D. Readiness/preparation | PGM prepare_for_reads at 515–521, after replay and before Ready. | Strategy preparation remains a separate phase before Ready and the guarded publication check. B+Tree remains a no-op. |
| E. Foreground dispatch | Lease find/range/size at 69–80; active insert at 191 and erase at 223. The generation mutex comment notes PGM's mutable read preparation. | Already uses Index; keep dispatch, admission and per-generation locking unchanged. |
| F. Replay | Candidate insert/erase at 493–495; adjacent contiguous-sequence check and replay accounting. | Already uses Index. Keep the replay loop and counters unchanged; do not invent another mutation interface. |
| G. Cooperative cancellation | PGM load callback at 443–447; per-entry B+Tree check at 450; PGM preparation callback at 520. stop_requested/check_stop at 310–322 own deadline/cancellation decisions. | Preserve backend checkpoint order and frequency. Keep deadline, backlog, shutdown, cancellation reason and candidate-discard decisions in the protocol. |
| H. Telemetry | PGM model bytes/rebuild getters at 524–526. Generic candidate size at 371/460/555, preparation timing at 373/515–523, snapshot/log/preserved-value estimates elsewhere. Public candidate_pgm_model_* fields remain unchanged. | Extract only optional model-stat getters. Keep timers, counters, observation positions, estimates and public field names in the protocol. |
| I. Tests/controller assumptions | Existing migration tests exercise both families, PGM-specific construction checkpoints and preparation. OnlineMigrationController's binary policy recommends BPlusTree/PGM; IndexChoice and reporting preserve Hash/BPlusTree/PGM labels. | Leave existing tests, controller, policies, enum, parsers and reporting code unchanged. Add one focused preservation-test target. |

There were no concrete-family branches in foreground mutation dispatch or replay.
Extracting those protocol paths would add scope without resolving the hardcoding.

## Before and after

Before:

```text
OnlineAdaptiveIndex
  protocol + concrete constructors
           + B+Tree incremental candidate loading
           + PGM sorted/bulk loading, preparation and model getters
```

After:

```text
OnlineAdaptiveIndex protocol
        |
        v
migration_backend_for(IndexChoice)
        |
        +-- BPlusTreeBackend
        |     incremental insert loading; no-op preparation; no model stats
        |
        +-- PGMInspiredBackend
              existing sorted bulk loading; existing read preparation; model stats

        +-- OfficialDynamicPGMBackend (only with official adapter enabled)
              incremental upserts; synchronous readiness; unavailable model stats
```

The new `IndexChoice::OfficialDynamicPGM` is appended after the existing enum values.
Its label is `OfficialDynamicPGM`; `Hash`, `BPlusTree` and `PGM` keep their previous
values and labels. `PGM` still means AdaptiveCore's educational PGM-inspired index.
The factory provides the official strategy only with
`ADAPTIVECORE_ENABLE_OFFICIAL_PGM=ON`. With OFF, explicit factory, initial-index or
start_migration requests fail with an unavailable-backend diagnostic naming the
required build option, before changing lifecycle state. There is no fallback.

The existing default B+Tree initial generation and controller's B+Tree/PGM/Hold
policy are unchanged. Official backend migrations use explicit manual requests.
If an application attaches the unchanged controller to an official generation,
that controller can still recommend B+Tree or educational PGM; it cannot choose
the official backend. Its reversal logic was designed for the original binary
pair and is not validated as a three-family selector. Use manual lifecycle control
for official migrations, without a competing observing controller. Official
integration does not retune that policy or claim three-family controller support.

## Minimal strategy contract and ownership

[`MigrationBackend.h`](../src/migration/MigrationBackend.h) defines only the
operations not already supplied by Index:

- Existing backend identity and empty-index construction using the existing order
  and epsilon options.
- Loading the protocol's sorted unique snapshot, with a stop predicate and optional
  build-progress callback.
- A separate readiness/preparation operation.
- Optional model bytes and rebuild count.

The implementations live in [MigrationBackend.cpp](../src/migration/MigrationBackend.cpp).
They are stateless immutable descriptors with stable lifetime. Each generation
retains a non-owning pointer to its descriptor and the existing unique_ptr<Index>.
The index must be created by the same strategy used to load/prepare/query model
stats; this is an internal pairing precondition, not an arbitrary public adapter
interface. Concrete casts occur only in the paired PGM-inspired strategy.

No registration service, external backend injection API, mutable global registry,
new canonical state or new per-generation allocation is introduced for strategies.
Descriptor initialization uses normal C++ static initialization. Generation admission,
data locking, lease ownership and lifecycle locking remain in OnlineAdaptiveIndex.
The extra strategy pointer is non-owning; reclaiming a generation destroys its
owned Index as before.

Upsert, erase, find, range and size continue through the existing Index interface.
Neither Index nor the public OnlineAdaptiveIndex header changes. There is no new
bulk-loading API in Index and no factory dependency in StorageEngine.

## Exact backend behavior retained

B+Tree construction still inserts snapshot entries one at a time, checks the
protocol's stop predicate before each insertion, then reports the current size
after insertion. It does not gain a bulk loader or new index synchronization.
Its preparation operation returns true without calling the stop predicate, retaining
the previous no-op and checkpoint behavior. Model stats remain unavailable.

PGMIndex remains the educational PGM-inspired implementation. Its strategy calls
the existing bulk_load_sorted without sorting again or changing the model algorithm.
The existing native checkpoints invoke the progress callback first and the protocol
stop predicate second, including during model construction. A false load/preparation
result becomes the same internal migration-stop path and discards the candidate.
Callback exceptions continue into the existing worker failure handling.

PGM preparation calls the existing prepare_for_reads with the same stop predicate.
Value-only updates still dirty the model; no optimization is introduced. Model
telemetry delegates to the same model_memory_bytes and model_rebuild_count_for_testing
getters. Neither native implementation is modified.

## Official Dynamic PGM strategy

The pinned adapter owns `pgm::DynamicPGMIndex<int64_t, std::string>`, widening int
keys to preserve both INT_MIN and INT_MAX despite the upstream sentinel. Empty
construction uses the adapter's existing base/buffer/index settings (8/0/4).
The official PGM template retains epsilon 16. `pgm_error_bound` continues to
configure the educational PGM-inspired strategy only; no existing option is
silently reinterpreted as an official-backend tuning parameter.
The upstream revision and its source are unchanged. The adapter gains only a
scalar live-entry count for constant-time size reporting, as described below. See the
[original adapter audit](OFFICIAL_PGM_ADAPTER.md) and
[vendored provenance](../third_party/pgm-index/UPSTREAM.json).

Snapshot loading uses one public Index upsert per sorted unique snapshot entry.
No bulk loader, second canonical map or value cache is introduced. The strategy
checks the existing protocol stop predicate before each upsert and reports the
successfully loaded entry count afterward. Build progress uses the known
sorted-unique snapshot count.

The protocol records candidate size under its admission/publication gate. The
original adapter delegated size to upstream's traversal, which would add an O(N)
scan inside that gate. This milestone keeps the protocol unchanged and adds one
scalar live-entry count to the adapter. Upserts check prior presence and increment
only after a successful insertion of a new key; successful erases decrement after
the upstream call. Duplicate updates and missing deletes leave it unchanged.
No keys or values are duplicated. Size reporting is now O(1), preserving the
existing publication-path complexity. No stronger rollback guarantee after a
throwing upstream mutation is added; the protocol retains its existing fail-closed
source and candidate-discard handling. Existing differential/size tests plus the
new migration tests validate count/content agreement on successful operations.

An individual official insert/erase can synchronously merge levels or build models.
There is no callback into such an upstream operation, so cancellation/deadline
checks occur between calls and at existing protocol checkpoints. Cancellation
can be delayed by a call or destruction/allocation/scheduling. It is not a bounded
wall-time interrupt. The unchanged publication gate still rejects a cancelled
generation; requesting cancellation after committed publication returns false.

The adapter's updates complete model work synchronously. Official preparation is
an explicit strategy operation that checks cancellation and returns; it performs
no invented rebuild, read probe or additional model work. Parity and readiness
remain separate protocol steps. Educational PGM still requires prepare_for_reads.
No official rebuild counter or equivalent model-byte metric is exposed through
the adapter, so both optional model statistics stay unavailable. Upstream's
size_in_bytes estimates are not relabeled as these educational-model metrics.

All six directions use the same snapshot/capture/replay/publication protocol:

| Source | Targets |
|---|---|
| BPlusTree | PGM-inspired; OfficialDynamicPGM (ON) |
| PGM-inspired | BPlusTree; OfficialDynamicPGM (ON) |
| OfficialDynamicPGM (ON) | BPlusTree; PGM-inspired |

OFF builds retain only the original BPlusTree/PGM pair. Hash remains unsupported
by online migration. StorageEngine stays backend-agnostic and unchanged. Concrete
adapter synchronization still comes from the existing per-generation mutex and
admission gate; the official library itself is not claimed internally thread-safe.

## Protocol, readiness and telemetry

The following remain protocol responsibilities: source authority; canonical values;
snapshot/version boundary and preservation; ordered capture and mutation sequencing;
detached replay and continuity checks; applied candidate sequence; guarded final
parity/pending/deadline/cancellation checks; irreversible publication; leases; reader
drain; reclamation; cleanup; and backlog/deadline safeguards.

Logical parity does not imply backend readiness. The worker still drains replay,
performs target preparation, records model stats, observes ReadyToCutover, then
enters the guarded publication check. Writes arriving during preparation still
force another replay/preparation round through the unchanged gate check.

All existing timer endpoints remain around the corresponding protocol phases.
Model-stat collection remains inside the same gate-protected status update after
preparation. Optional strategy stats map to the unchanged candidate_pgm_model_bytes
and candidate_pgm_model_rebuild_count fields. B+Tree and official Dynamic PGM supply null optionals rather
than fabricated zero-valued PGM observations. The generic model_prepare_time field
still measures the preparation phase, including its B+Tree no-op, as before.
For the official target it measures only the readiness check/phase overhead; it
is not a claim of deferred official model work. Candidate entries, sequence/lag,
mutation counts and retired-generation presence retain their original meanings.
Existing status source/target identities and the additive OfficialDynamicPGM label
identify the backend. No CSV columns or schema version change is required.
Historical research parsers/manifests are unchanged and do not enroll the new backend.

Candidate sizes, replay/capture counts, sequence lag, pending/in-flight records,
logical memory estimates and partial-work accounting retain their definitions.
Historical CSV labels and parsers remain untouched. This is source/semantic
compatibility, not a promise of ABI compatibility or identical measured timing.
The new dispatch calls and strategy pointer can affect instruction cost and internal
layout. Frozen numerical research results belong to the original source checkpoint;
no performance-equivalence claim follows from passing preservation tests.

## Focused preservation tests

[MigrationBackendTests](../tests/MigrationBackendTests.cpp) adds three scenario
groups without rewriting the existing core/controller/integration tests:

1. Both migration directions with 320 initial keys. Pause after actual positive
   candidate progress (PGM 256 entries; B+Tree one), perform a new insert, overwrite,
   successful delete, missing delete and reinsertion, then verify four contiguous
   replay applications, final parity, publication, reclamation and exact std::map
   contents.
2. In the same bidirectional scenario, pause at the last replay application. Lag
   is zero, state is CatchingUp and publication has not occurred. Release it, pause
   at Ready, and require the PGM rebuild count to be two: construction plus dirty
   post-replay preparation. B+Tree model stats remain unavailable. No new protocol
   hook or timing assertion is added.
3. Cancel during actual partial construction in each direction; retain source
   authority and exact contents, clear temporary records and successfully restart.
   A small factory check verifies native order/epsilon forwarding and rejection
   of Hash/invalid identifiers, including through start_migration.

Handshakes establish order; five-second waits only bound test failure. These are
functional checks, not exhaustive proofs or benchmark cases. Existing exhaustive
migration/cancellation/race/controller and research tests remain unchanged.

## Build and reproducibility validation

Use separate Ninja/C++17 Release and Debug build directories with the official
adapter OFF, then ON. For example:

```powershell
cmake -S . -B build/official_migration_20261208/release_off -G Ninja -DCMAKE_BUILD_TYPE=Release -DADAPTIVECORE_ENABLE_OFFICIAL_PGM=OFF
cmake --build build/official_migration_20261208/release_off --parallel 4
ctest --test-dir build/official_migration_20261208/release_off --output-on-failure --timeout 120
```

The equivalent directories are `debug_off` (Debug/OFF), `release_on` (Release/ON)
and `debug_on` (Debug/ON). OFF registers 25 targets; ON registers 26, including
the independent adapter test. The new OfficialMigrationBackendTests target checks
unavailability in OFF and all six directions in ON. Existing tests remain unchanged.
CMake defines ADAPTIVECORE_ENABLE_OFFICIAL_PGM=1 for the online target and its
consumers only when enabled, and links the existing adapter static library.

Consumers linking AdaptiveCoreOnline need no source changes. Manual builds that
list implementation files must also compile the new MigrationBackend.cpp; CMake
already includes it in the existing online library target.
With the official option enabled, manual link lines also need the adapter object
and its private vendored include path; CMake supplies those dependencies.

Prior refactor validation (89b6997), MinGW/GCC 15.2.0 on 2026-10-26:

| Configuration | Official adapter | Passed / total CTest targets | CTest real time |
|---|---|---:|---:|
| Release | OFF | 24 / 24 | 7.19 s |
| Debug | OFF | 24 / 24 | 44.92 s |
| Release | ON | 25 / 25 | 8.11 s |
| Debug | ON | 25 / 25 | 45.06 s |

All four full builds succeeded. These are test runtimes, not backend performance
comparisons. The new preservation target passed in every configuration. A source
comparison also verified eight unchanged protocol/lifecycle regions, including
snapshot/capture, replay, guarded cutover, drain and cleanup. Manifest readback
validated 36 cells and 720 existing run descriptors; all 26 configuration JSON
files parsed without regeneration or experiment execution.

Full CTest includes the existing bounded research fixtures. No final manifest or
720-run sweep is executed. Protected-file hashes cover the primary data/analysis,
frozen configurations/manifests, public API, native backends, official adapter and
dependency, StorageEngine, controller and existing tests. Manifest readback/count
validation and the unchanged CLI tests retain the historical configuration labels.

## Current integration validation and limitations

Full matrix completed on 2026-12-08 with MinGW/GCC 15.2.0 and C++17:

| Configuration | Official adapter | Passed / total CTest targets | CTest real time |
|---|---|---:|---:|
| Release | OFF | 25 / 25 | 7.80 s |
| Debug | OFF | 25 / 25 | 51.66 s |
| Release | ON | 26 / 26 | 7.82 s |
| Debug | ON | 26 / 26 | 56.29 s |

All four complete builds passed. The ON migration target includes all six
directions; OFF validates explicit unavailability. These are test-suite runtimes,
not research measurements. Logs and checks are isolated under
`build/official_migration_20261208`, outside the historical primary directory.

[OfficialMigrationBackendTests](../tests/OfficialMigrationBackendTests.cpp) adds
availability/identity/factory checks and, with ON, the following bounded scenarios:

- All six directions with a 642-entry snapshot, including INT_MIN/INT_MAX, crossing
  the official adapter's existing buffer threshold. Pause after real construction
  progress and during detached replay, then compare point/range/size/full contents
  against std::map. Writes after the first Ready observation force another replay
  and preparation round before publication. Old-generation leases remain valid
  while post-publication requests proceed on the new generation.
- Construction and detached-replay cancellation for every direction (12 cases),
  retained source authority, temporary-state cleanup and successful restart with
  no stale replay records.
- Injected construction-hook failure on all four official edges, unchanged source
  contents and successful restart.
- Empty and three-key snapshots on every direction, duplicate updates, missing
  deletes and copied binary/empty values.
- Two foreground writers on each official edge, disjoint deterministic operations,
  point/range checks, exact final-state comparison and replay accounting.

These scenarios reuse existing hooks and synchronization. They do not change the
protocol or prove arbitrary concurrent histories. Full suite tests retain the
original educational-PGM parity/preparation distinction. No additional preparation
API is invented for the official library.

The installed MinGW/GCC 15.2 toolchain cannot link ASan, UBSan or TSan probes:
libasan, libubsan and libtsan are unavailable. No sanitizer validation is claimed.
Existing concurrency tests and the new official-edge writer/lease cases provide
functional concurrency evidence only.

Historical primary data, analysis, graphs, datasets, configurations, manifests and
literature documents remain byte-for-byte protected. Previously protected engineering
files that this request explicitly authorizes changing (identity mapping, strategy,
build registration, constant-time adapter size reporting and documentation) are
reported separately from immutable hashes. The current baseline contains 6,819
files: 6,810 remain unchanged and nine authorized existing engineering files are
edited; one new test file is added separately. All 6,658 primary-directory files
retain their hashes and inventory. Of the preceding milestone's 6,812 protected
files, 6,808 match unchanged; the four authorized source deltas are IndexChoice.h,
the identity-only mapping in AdaptivePolicy.cpp, OfficialDynamicPGMIndex.cpp's
scalar size accounting and OfficialDynamicPGMIndex.h's descriptive comment.
There are no unexplained preservation mismatches. The protocol, public online
header, Index interface, original two strategies, controller, StorageEngine,
native B+Tree/educational PGM, vendored headers and all existing tests are unchanged.
No source file at the frozen Git checkpoint is rewritten, and no primary sweep is
rerun. Old adapter/integration milestone documents retain their dated evidence;
this document and README describe the current migration capability.

The completed G1–G5 results remain specific to the educational PGM-inspired backend.
Capability validation adds no throughput, latency, memory or capacity comparison.
AdaptiveCore remains in-memory, single-process, non-persistent and not crash-recoverable.
