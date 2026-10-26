# Official Dynamic PGM backend adapter

This milestone checks whether an established dynamic learned-index implementation
can satisfy AdaptiveCore's existing backend contract. It adds a separate optional
`OfficialDynamicPGMIndex`; the educational `PGMIndex` keeps its name and behavior.
This is backend compatibility work, not a new performance study or migration result.

Development starts from StorageEngine integration commit
`06d62ba1888d5036a96e0db212ed1ea27a8fc213` on `feature/official-pgm-adapter`.
The frozen research checkpoint is
`fe6e2386e1338d3f932d4ed6c88878e156a5baf1`. Its data, analysis, manifests,
configurations, controller and migration/native-index semantics remain unchanged.

## Official upstream and provenance

- Project: [gvinciguerra/PGM-index](https://github.com/gvinciguerra/PGM-index), not a fork.
- Exact pinned revision: [`c6fcf3d34e55eb0061b01e2f49dfcbdb711f1407`](https://github.com/gvinciguerra/PGM-index/tree/c6fcf3d34e55eb0061b01e2f49dfcbdb711f1407).
- License: Apache-2.0, preserved byte-for-byte in [the vendored license](../third_party/pgm-index/LICENSE).
- Original header copyright/license comments and the LoserTree attribution are
  retained. The latter identifies Boost-licensed adapted code; its license text
  is additionally preserved in [LICENSE-BOOST-1.0.txt](../third_party/pgm-index/LICENSE-BOOST-1.0.txt).
- No upstream NOTICE file is present in the pinned archive. No upstream source
  file is modified. [UPSTREAM.json](../third_party/pgm-index/UPSTREAM.json) records
  source archive identity and SHA-256 hashes; local Git attributes preserve bytes
  across Windows line-ending conversion.

The original algorithm and implementation are upstream work. The official project
identifies DynamicPGMIndex as its insert/delete container. AdaptiveCore supplies
only the contract adapter and compatibility tests.

Original paper: Paolo Ferragina and Giorgio Vinciguerra. “The PGM-index: a
fully-dynamic compressed learned index with provable worst-case bounds.” PVLDB
13(8), 1162–1175, 2020. [DOI](https://doi.org/10.14778/3389133.3389135).
See also the [official project website](https://pgm.di.unipi.it/).

## Audited AdaptiveCore contract

The existing `Index` interface has integer keys, owned string values and a virtual
destructor. Inspection of HashIndex, BPlusTree, PGMIndex and the existing contract
tests establishes the following behavior:

| Method | Return type | Required behavior |
|---|---|---|
| `insert(int, const std::string&)` | `void` | Insert or overwrite; duplicate keys retain one logical entry |
| `find(int) const` | `std::optional<std::string>` | Owned value copy on hit; `std::nullopt` on miss |
| `erase(int)` | `bool` | True only when a live key was removed; false on missing/repeated delete |
| `range(int lower, int upper) const` | `std::vector<Index::Entry>` | Inclusive endpoints, ascending unique live keys and copied values; empty when lower > upper |
| `size() const` | `std::size_t` | Distinct live logical-key count; overwrites do not increase it |

`Entry` is `std::pair<int, std::string>`. Negative keys, `INT_MIN`, `INT_MAX`,
empty strings and strings containing NUL bytes belong to the tested contract.
Changing an input string or returned copy does not change the stored value.
The interface itself provides no synchronization or transaction guarantee.

StorageEngine forwards put/get/remove to an exclusively owned Index; default
construction still creates HashIndex. It has no separate canonical value store,
and no facade range/size API. It requires no backend-specific change here.

## Include closure and compiler requirements

Only these upstream headers are needed and vendored:

```text
pgm/pgm_index_dynamic.hpp
  -> pgm/pgm_index.hpp
       -> pgm/piecewise_linear_model.hpp
```

Their standard-library include closure uses algorithm, assert, math, integer and
size types, iterators, limits, memory, placement-new support, set, exceptions,
string, type traits, utility and vector. `omp.h` is conditional on `_OPENMP`.
No SDSL, tuner, upstream test framework or unrelated PGM header is required.

The pinned upstream CMake specifies C++17. These headers use C++17 constructs,
GNU-compatible `__int128`, `__builtin_clzll` and `__builtin_prefetch`, as well as
packed layout. This integration is validated with Windows x86-64 MinGW/GCC 15.2.0
in C++17 mode. It does not establish MSVC or arbitrary-platform compatibility.

OpenMP is optional. The adapter target does not enable it; upstream's serial
fallback emits an informational compilation message. No OpenMP flags, native-CPU
flags, macros or upstream build settings are added to other AdaptiveCore targets.
The private implementation keeps upstream headers/macros out of the public adapter
header. There is no library download or network request during configure/build.

## Backend type and key representation

The private backend is:

```cpp
pgm::DynamicPGMIndex<std::int64_t, std::string>
```

Its default PGM type is upstream `pgm::PGMIndex<std::int64_t, 16>` (with upstream
defaults for the remaining template parameters). AdaptiveCore's public keys remain
`int`. The wider key type is necessary because the maximum upstream key is reserved
as a sentinel; a direct `DynamicPGMIndex<int, ...>` would not safely cover `INT_MAX`
through model construction and ordered traversal. Widening preserves values,
equality and signed order exactly. A static assertion requires an integer domain
strictly narrower than the backend key domain. Returned keys are narrowed only
from keys originally supplied through the int-only interface.

Construction uses typed `uint8_t` parameters: base 8, buffer level 0 (upstream
automatic selection), index level 4. Base/buffer are upstream defaults. Upstream's
automatic index level for base 8 is 8; the adapter explicitly selects 4 to exercise
actual PGM construction with a small compatibility dataset. The buffer contains
585 entries before its first overflow/merge, which then builds a level-4 model.
This is a documented adapter configuration, not a tuned performance recommendation.
No comparison to the default indexing threshold or to the educational backend is
reported. Typed arguments also avoid selecting upstream's iterator-pair constructor
with plain integer literals.

## Explicit semantic mapping

| AdaptiveCore requirement | Audited official API | Adapter behavior |
|---|---|---|
| Upsert, void return | `insert_or_assign(key, value)` inserts or updates | Widen key and call directly |
| Optional owned value | `find(key)` returns iterator; miss is `end()` | Compare with end, then copy `second` into optional |
| Boolean successful deletion | `erase(key)` has void return and inserts deletion state | Find first; return false if absent, otherwise erase and return true |
| Inclusive sorted range | `range(lo, hi)` returns copied sorted live pairs and rejects lo > hi | Return empty for reversed bounds; otherwise call the official range API and format int/string entries |
| Distinct live size | `size()` traverses live ordered iteration | Delegate to upstream size; it is not promised to be O(1) |
| Arbitrary string values | The non-arithmetic value representation uses a separate deletion flag | Store std::string directly; no reserved string/tombstone value |

No iterator, reference or upstream value pointer escapes the adapter. Mutation can
invalidate upstream iterators, so the adapter keeps them only within a method call.
The official range implementation merges relevant levels and removes tombstones
and superseded entries. No unrelated shadow scan or persistent second map is used.
The temporary vector is result formatting, not canonical storage.

The adapter owns one upstream container through a private implementation. It adds
no canonical shadow copy, auxiliary value table, size cache or internal lock.
Upstream exceptions propagate; no stronger allocation-failure/transaction rollback
guarantee is added. Successful-operation semantics are checked against std::map.

## Synchronization and ownership

No internal thread-safety guarantee was found in the audited upstream API/source,
and the adapter adds no synchronization. Use one caller or external synchronization
for access that can overlap mutation. Existing native backends also have no internal
mutexes, and educational PGM find may rebuild mutable model state. No lock-free or
new concurrent-execution guarantee is claimed for this adapter.

StorageEngine owns an injected implementation via `unique_ptr<Index>` and destroys
it virtually. `OfficialDynamicPGMIndex` uses scoped ownership and no global state.
Callers must finish requests before destroying it. StorageEngine itself remains
unchanged and does not select a special path for this backend.

## Optional build integration

`ADAPTIVECORE_ENABLE_OFFICIAL_PGM` defaults to OFF. When enabled, CMake creates the
standalone `AdaptiveCoreOfficialPGM` static library and
`OfficialDynamicPGMIndexTests`. Existing online/control/research libraries do not
link this target and do not gain a third backend. Applications using the adapter
link `AdaptiveCoreOfficialPGM`; StorageEngine callers keep its existing dependency
on StorageEngine.cpp/HashIndex.cpp for default construction.

Use separate build directories to preserve prior research and integration binaries:

```powershell
cmake -S . -B build/official_pgm_adapter/release -G Ninja -DCMAKE_BUILD_TYPE=Release -DADAPTIVECORE_ENABLE_OFFICIAL_PGM=ON
cmake --build build/official_pgm_adapter/release --parallel 4
ctest --test-dir build/official_pgm_adapter/release --output-on-failure --timeout 120

cmake -S . -B build/official_pgm_adapter/debug -G Ninja -DCMAKE_BUILD_TYPE=Debug -DADAPTIVECORE_ENABLE_OFFICIAL_PGM=ON
cmake --build build/official_pgm_adapter/debug --parallel 4
ctest --test-dir build/official_pgm_adapter/debug --output-on-failure --timeout 120
```

The default OFF configuration leaves the existing 23 CTest targets. Enabling the
adapter adds one target with four focused semantic scenarios:

1. Empty/hit/miss behavior, duplicate updates, repeated updates, deletes/reinsertion,
   clustered/sparse/negative/boundary keys, inclusive/reversed ranges, empty strings,
   embedded NULs and independent value copies.
2. 642 live keys exceeding the 585-entry buffer, model construction, multilevel
   updates/tombstones, deletion to empty and reinsertion. The official container
   remains the only backend state.
3. One pre-generated 531-operation mixed trace applied to std::map, educational
   PGMIndex and the official adapter. Operation results, live sizes and exact final
   contents must agree; this is semantic differential testing only.
4. Injection into the unchanged StorageEngine, point updates/removes/misses, boundary
   values and scoped destruction through Index ownership.

The original contract, migration, controller, integration and research tests remain
unchanged. Full CTest runs include their existing bounded fixtures, not a primary
sweep or a throughput comparison.

Completed validation on Windows x86-64 MinGW/GCC 15.2.0 (2026-10-26), with the
optional backend enabled:

| Configuration | CTest targets passed / total | Total CTest real time | New adapter target time |
|---|---:|---:|---:|
| Release | 24 / 24 | 7.31 s | 0.08 s |
| Debug | 24 / 24 | 44.81 s | 0.21 s |

Both full builds succeeded without upstream patches. The default-OFF configuration
was separately configured, confirmed to exclude the adapter library/test, and used
to build the original application. It was not an additional full test-suite run.
These are correctness-test runtimes, not throughput or latency comparisons.

## Evidence boundary and remaining integration work

Compatibility results apply to this adapter, pinned upstream revision, configuration
and compiler. They do not establish performance equivalence, general thread safety,
production readiness or exhaustive correctness. AdaptiveCore remains single-process,
in-memory, non-persistent, non-ACID and not crash-recoverable.

The completed G1–G5 study used the educational PGM-inspired PGMIndex. Its measurements,
directional asymmetry, readiness observations and limitations do not transfer to
official DynamicPGMIndex. No previous result or research gap is rewritten here.

The adapter is not an OnlineAdaptiveIndex migration target. Making it one would
require a separately approved backend-selection/factory change, snapshot/candidate
construction strategy, cancellation/checkpoint review, replay/readiness integration,
and bidirectional synchronization/cutover/lifetime validation. Upstream exposes
different construction and update behavior; parity with Index alone does not supply
the migration worker's cooperative preparation/cancellation hooks. Such work and any
new performance experiments remain outside this milestone.
