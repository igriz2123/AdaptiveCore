# StorageEngine facade integration

This milestone allows the existing StorageEngine point-operation facade to own
an injected Index implementation, including OnlineAdaptiveIndex. It demonstrates
facade integration only. It is not a new research experiment or an extension of
the completed study's performance claims.

The research source remains reproducible at
`fe6e2386e1338d3f932d4ed6c88878e156a5baf1`. Integration development starts from that
commit on `feature/storage-integration`. Primary data, analysis artifacts, frozen
configurations and manifests are preserved. Migration protocol, controller policy,
native index semantics and the synchronous AdaptiveIndex baseline are unchanged.

## Architecture before

```text
application (src/main.cpp)
        |
        v
StorageEngine --unique ownership--> HashIndex
     put/get/remove                  full int/string entries
```

StorageEngine already held `std::unique_ptr<Index>`, but its only constructor
always created HashIndex. `put` forwarded to `insert`, `get` to `find`, and
`remove` to `erase`. The facade did not hold a second value store or locating
records. HashIndex owned complete string values. There was no facade range API.
The basic demo and the existing StorageEngine test used default construction.

## Architecture after

```text
application --constructs and transfers unique_ptr<Index>--+
                                                        v
                                                  StorageEngine
                                                  put/get/remove
                                                        |
                                                        v
                                                      Index
                                                        |
                              +-------------------------+------------------+
                              |                                            |
                      HashIndex (default)                        OnlineAdaptiveIndex
                                                               canonical logical map
                                                               active generation
                                                               migration worker
```

The Index contract is unchanged. OnlineAdaptiveIndex already derives from Index
and implements `insert`, `find`, `erase`, `range` and `size`; no adapter is needed.
StorageEngine knows only the Index interface. It does not inspect a backend type,
migration state, controller or policy.

```cpp
#include "src/storage/StorageEngine.h"
#include "src/migration/OnlineAdaptiveIndex.h"

#include <memory>
#include <utility>

StorageEngine ordinary; // Continues to create HashIndex.

auto supplied = std::make_unique<OnlineAdaptiveIndex>(IndexChoice::BPlusTree);
auto& online = *supplied; // Non-owning reference for the application's control plane.
StorageEngine storage(std::move(supplied));

storage.put(1, "one");
storage.put(1, "updated");
auto value = storage.get(1);
bool removed = storage.remove(1);

if (online.start_migration(IndexChoice::PGM)) {
    storage.put(2, "two");
    // Use the public wait/status APIs to distinguish completion, cancellation
    // and failure. A successful wait alone means a terminal state was reached.
}
```

The asynchronous worker may finish before the illustrated put; this usage
fragment is not evidence of overlap. The integration test uses a handshake to
establish foreground operations during a live migration deterministically.

## Ownership and lifetime

`StorageEngine(std::unique_ptr<Index>)` transfers exclusive ownership. The default
constructor delegates to it with a new HashIndex. A null implementation is rejected
with `std::invalid_argument` at construction. Already populated implementations
retain their contents; there is no second initialization or replacement.

No shared facade ownership or global registry is introduced. Index has a virtual
destructor, so the supplied implementation is destroyed through its dynamic type.
Destroying an owned OnlineAdaptiveIndex uses its existing shutdown/cancellation
and worker-join behavior. Stop application requests before destroying StorageEngine;
do not race destruction with facade calls or control operations.

A typed reference acquired before transfer is non-owning. It remains valid while
the receiving StorageEngine owns the same index; it must not outlive that owner
or be used after its destruction. Moving a `unique_ptr` transfers ownership without
moving the allocated index object. An attached controller must be destroyed before
the owning StorageEngine. Declare it after StorageEngine in the same scope.
Migration hooks and any captured coordination objects must also remain alive until
the index and worker have finished using them. Facade `get` returns a copied value
and does not expose a long-lived lease. Direct old-generation read leases can delay
normal migration completion; their existing rules remain in
[the migration API documentation](ONLINE_MIGRATION.md).

## Point-operation and value contract

| Facade API | Index API | Preserved behavior |
|---|---|---|
| `put(key, value)` | `insert(key, value)` | Insert a new key or overwrite the value for an existing key; void return |
| `get(key) const` | `find(key) const` | Return an owned string copy, or `std::nullopt` on a miss |
| `remove(key)` | `erase(key)` | Return true for an existing deleted key and false for an absent key |

Empty strings are present values; embedded NUL bytes remain part of the string.
Input-string changes and changes to returned copies do not mutate stored values.
Duplicate puts are upserts. Exceptions propagate from the selected implementation;
StorageEngine adds no retry, rollback or error translation. The injected backend
must satisfy Index's established contract.

StorageEngine owns the index object, while the index owns its entries. With
OnlineAdaptiveIndex, the existing canonical `std::map<int, std::string>` and active
backend contain logical values; snapshot preservation and replay remain internal
to that implementation. The facade does not become another source of truth.

Range and size remain available through Index/OnlineAdaptiveIndex, rather than a
new StorageEngine API. The integration tests use typed size/full-range checks to
verify absence of unexpected keys; their point reads and all foreground mutations
go through StorageEngine.

## Controller layering

The existing OnlineMigrationController naturally observes completed requests from
the calling layer. Its public `observe(OperationType)` method requires no hook in
StorageEngine. The controller keeps its existing non-owning OnlineAdaptiveIndex
reference, thresholds, window size, persistence and cooldown.

```text
application / workload observer
        |                         |
        | put/get/remove          | observe after completed request
        v                         v
StorageEngine              OnlineMigrationController
        |                         |
        | Index operations        | public start/cancel/status APIs
        +------------+------------+
                     v
             OnlineAdaptiveIndex
                     |
                     v
              active generation
```

```cpp
#include "src/adaptive/OnlineMigrationController.h"

// Continue the ownership construction above, with storage still alive.
OnlineMigrationController controller(online); // Destroy before storage.
auto result = storage.get(42);
controller.observe(OperationType::PointLookup); // A miss is still a lookup.
storage.put(42, "new");
controller.observe(OperationType::Insert);      // Includes overwrites.
bool erased = storage.remove(43);
controller.observe(OperationType::Delete);      // Includes missing deletes.
```

Observe exactly once after each completed request intended for policy accounting.
Initial population and verification reads may deliberately be excluded. A request
that throws has not completed this example's observation path. Observation order
is not mutation sequence order. Use one control owner; coordinate deliberate
manual control instead of competing with a controller. Do not observe from worker
hooks. See [existing controller contract](ONLINE_CONTROL.md).

`test_application_observes_storage_operations` is the executable end-to-end example.
It uses the unchanged controller defaults: 128 observed point reads trigger a PGM
migration, then 128 observed puts trigger migration back after completion of the
first migration. This is a composition check, not policy tuning or a performance
measurement. No automatic observation is hidden in the facade.

## Focused integration coverage

`StorageIntegrationTests` contains four small scenarios:

1. Default point semantics, injected pre-existing contents, value copies, empty and
   binary strings, null rejection and exactly-once virtual destruction.
2. B+Tree → PGM → B+Tree through the same StorageEngine, starting with 16 keys.
   Existing snapshot-batch hooks hold the worker after real progress, outside
   internal locks. Foreground gets, new puts, overwrites, removes, missing removes
   and delete/reinsert operations complete through the facade before release.
   Both completed generations are compared exactly against `std::map`.
3. Pre-publication cancellation while facade operations continue, retained source
   authority, temporary-state cleanup and a subsequent successful migration.
4. Application-side observation of facade operations using the existing controller,
   with both direction changes and exact final-state checks.

The tests use condition-variable handshakes rather than sleeps to establish overlap.
Five-second waits are failure bounds, not performance assertions. Final comparisons
reconstruct values through StorageEngine over the small key universe and verify
cardinality/full keyset using the typed index. Missing keys and deletion return
values are checked too. Scope-based destruction exercises owned online-index
teardown after completion/cancellation; the injected probe checks unique ownership
and virtual destruction. Exhaustive migration-core cases remain in the unchanged
OnlineMigrationTests suite.

The new test target links the existing online-control/core libraries and compiles
StorageEngine plus HashIndex. StorageEngine itself has no online/control dependency.
Other callers can compile `src/storage/StorageEngine.cpp` and `src/index/HashIndex.cpp`
and link the chosen implementation; online use additionally links AdaptiveCoreOnline
(or AdaptiveCoreOnlineControl when observing through the controller).

## Build validation without touching research binaries

Use the same Ninja/C++17 Release and Debug configurations as the documented presets,
with separate integration build directories:

```powershell
cmake -S . -B build/storage_integration/release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/storage_integration/release --parallel 4
ctest --test-dir build/storage_integration/release --output-on-failure --timeout 120

cmake -S . -B build/storage_integration/debug -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build/storage_integration/debug --parallel 4
ctest --test-dir build/storage_integration/debug --output-on-failure --timeout 120
```

The full suite includes the existing bounded research-harness tests. It does not
launch the primary manifest or any new benchmark sweep. Frozen primary outputs,
analysis and research configurations remain unchanged. Build/test outputs belong
only to the ignored integration directories.

Completed integration validation (2026-10-26):

| Configuration | CTest targets passed / total | CTest total real time |
|---|---:|---:|
| Release | 23 / 23 | 8.37 s |
| Debug | 23 / 23 | 78.30 s |

These counts include the 22 existing targets and one new integration target with
four scenarios. Both full builds succeeded. The new target took 0.06 s in Release
and 0.20 s in Debug; these are test runtimes, not performance-study results.

## Exact integration level and limitations

AdaptiveCore remains single-process, in-memory, non-persistent, not crash-recoverable,
not an ACID database and not a production storage engine. This milestone demonstrates
facade integration only. It adds no transactions, persistence, recovery, networking,
new index backend, migration protocol or controller policy.

StorageEngine adds no synchronization of its own. Thread safety depends on the
supplied implementation: default HashIndex has no internal synchronization, while
OnlineAdaptiveIndex uses its existing admission/generation locking. The integration
tests use one foreground caller overlapping the migration worker; they do not
establish new multi-client or read-history guarantees. Online migration supports
B+Tree and the educational PGM-inspired backend, not online HashIndex migration.

The integration test's deterministic pause establishes activity overlap, not
uninterrupted worker progress or a latency bound. No integration performance or
capacity claim is measured. Completed G1–G5 findings retain their frozen evidence,
qualifications and unresolved questions; they are not rewritten by this milestone.
