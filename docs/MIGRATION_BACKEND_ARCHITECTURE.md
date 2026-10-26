# Migration backend construction

Engineering starting point: `bc66f3728a1614da37f21a3848b6e3a256c36551`, on
`feature/pluggable-migration-backends`. The research checkpoint remains
`fe6e2386e1338d3f932d4ed6c88878e156a5baf1`. No primary sweep is rerun, and no
historical result, configuration name, construction label or research gap is changed.

This milestone extracts backend plumbing while retaining the existing two-family
protocol. It does not make official DynamicPGM an online migration target.

## Baseline hardcoding audit

Line references below refer to OnlineAdaptiveIndex.cpp at the engineering starting
commit, before extraction. The public header and existing tests are unchanged.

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

Future, NOT implemented:
        +-- official DynamicPGM strategy (requires separate review)
```

The optional OfficialDynamicPGMIndex adapter remains an independent Index used by
its own compatibility/StorageEngine tests. Neither the factory nor IndexChoice
gains an official-PGM target when its CMake option is enabled.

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
and candidate_pgm_model_rebuild_count fields. B+Tree supplies null optionals rather
than fabricated zero-valued PGM observations. The generic model_prepare_time field
still measures the preparation phase, including its B+Tree no-op, as before.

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
cmake -S . -B build/pluggable_migration_backends/release -G Ninja -DCMAKE_BUILD_TYPE=Release -DADAPTIVECORE_ENABLE_OFFICIAL_PGM=OFF
cmake --build build/pluggable_migration_backends/release --parallel 4
ctest --test-dir build/pluggable_migration_backends/release --output-on-failure --timeout 120
```

The equivalent directories are `debug` (Debug/OFF), `release_official` (Release/ON)
and `debug_official` (Debug/ON). OFF registers 24 targets; ON registers 25, adding
only the separate official-adapter compatibility test. MigrationBackendTests still
checks the same two supported families in both configurations.

Consumers linking AdaptiveCoreOnline need no source changes. Manual builds that
list implementation files must also compile the new MigrationBackend.cpp; CMake
already includes it in the existing online library target.

Full validation completed with MinGW/GCC 15.2.0 on 2026-10-26:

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

## Official DynamicPGM remains future work

Index compatibility alone does not supply sorted candidate construction, cooperative
stop opportunities or readiness semantics appropriate to the migration worker.
Adding official DynamicPGM requires a separately approved identity/strategy/factory
extension, construction/preparation and telemetry decisions, cancellation review,
and bidirectional replay/cutover/lifetime validation. No such target, policy change
or performance experiment is included here.
