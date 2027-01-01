# AdaptiveCore

AdaptiveCore is a C++17 research and teaching prototype for adaptive indexing. It implements three individual indexes, an adaptive facade that selects among them from recent workload counts, reproducible workload generation, benchmarking, CSV reporting, and Python visualization.

The online migration research prototype includes two independently opt-in extensions. Detached replay compression coalesces absolute effects by key and advances the logical watermark at complete batch boundaries. Latency-aware scheduling paces background work at cooperative checkpoints and gives priority to backlog and deadline pressure. Both options are available in the local demo. [Compression study](docs/MUTATION_LOG_COMPRESSION_RESULTS.md) · [Scheduler study](docs/LATENCY_AWARE_MIGRATION_RESULTS.md) · [Demo guide](docs/ADAPTIVECORE_DEMO_GUIDE.md)

The project is intended for controlled experiments and education. It is not a production database.

Resource measurements and isolated calibration runs are documented in
[`docs/RESOURCE_MEASUREMENT.md`](docs/RESOURCE_MEASUREMENT.md).

The matched harness is **Correctness / Checked Mode**. A separate scheduled-arrival
performance runner is documented in [`docs/PERFORMANCE_RUNNER.md`](docs/PERFORMANCE_RUNNER.md).
Checked-mode throughput is not the primary research performance measurement.

## Architecture

### Common Index Interface

[`src/index/Index.h`](src/index/Index.h) defines the common interface:

- `insert(int key, const std::string& value)`
- `find(int key)`
- `erase(int key)`
- `range(int lower_key, int upper_key)`
- `size()`

HashIndex, BPlusTree, PGMIndex, and AdaptiveIndex implement this interface. `PGMIndex::bulk_load()` is intentionally PGM-specific and is not part of the common interface.

### Individual Indexes

#### HashIndex

[`HashIndex`](src/index/HashIndex.h) stores entries in `std::unordered_map`.

- Point operations use hash lookup.
- Range queries scan all entries and sort matching results.
- Duplicate inserts update the existing value.

#### BPlusTree

[`BPlusTree`](src/index/BPlusTree.h) is a custom in-memory B+Tree with:

- Configurable maximum keys per node.
- Sorted leaf entries.
- Linked leaves for range queries.
- Parent pointers.
- Leaf splitting.
- Internal-node splitting and recursive propagation.
- Point lookup, range query, insertion, and simplified deletion.

Deletion currently removes entries from leaves without borrowing, merging, or full tree rebalancing.

#### PGMIndex

[`PGMIndex`](src/index/PGMIndex.h) is an educational PGM-inspired learned index. It is not the official PGM library.

It stores sorted entries and piecewise-linear segments that approximate key-to-position relationships. Point lookup uses a predicted position to create a bounded search window, then verifies the actual key in the sorted vector.

PGMIndex also provides:

- `bulk_load()` for constructing from a complete dataset.
- Deferred model rebuilding after normal inserts and successful deletes.
- Immediate model rebuilding after bulk loading.

The `error_bound` (epsilon) controls the maximum allowed absolute position
prediction error while building each piecewise-linear segment. Smaller values
generally require more segments; the epsilon experiment measures the actual
tradeoff rather than assuming that trend.

#### Official dynamic PGM adapter (optional)

The separate [`OfficialDynamicPGMIndex`](src/index/OfficialDynamicPGMIndex.h)
adapter wraps pinned official upstream headers. Enable it with
`-DADAPTIVECORE_ENABLE_OFFICIAL_PGM=ON`; it is disabled by default. When enabled,
`IndexChoice::OfficialDynamicPGM` is an explicit OnlineAdaptiveIndex source/target.
See [the adapter's original compatibility/provenance record](docs/OFFICIAL_PGM_ADAPTER.md)
and the [current migration integration](docs/MIGRATION_BACKEND_ARCHITECTURE.md).
The completed research results remain tied to the educational PGM-inspired backend.

### Adaptive Layer

The adaptive implementation is under [`src/adaptive`](src/adaptive):

- [`IndexChoice.h`](src/adaptive/IndexChoice.h) retains `Hash`, `BPlusTree`, and `PGM` and adds the distinct optional `OfficialDynamicPGM` identity. Existing policies retain their original choices.
- [`WorkloadAnalyzer.h`](src/adaptive/WorkloadAnalyzer.h) counts recent operations in fixed windows.
- [`AdaptivePolicy.h`](src/adaptive/AdaptivePolicy.h) deterministically selects an index choice.
- [`AdaptiveIndex.h`](src/adaptive/AdaptiveIndex.h) implements the common `Index` interface.

`AdaptiveIndex` maintains:

- A canonical `std::map<int, std::string>` containing all data.
- One active concrete index.
- The current index choice.
- A fixed-window workload analyzer.
- A deterministic policy.

The initial active index is `HashIndex`.

For every operation, AdaptiveIndex updates or queries the active index and records the operation type:

- Insert
- PointLookup
- RangeQuery
- Delete

When a window completes, the policy evaluates the counts:

1. Select `BPlusTree` when `range_queries >= point_lookups` and `range_queries >= writes`, where `writes = inserts + deletes`.
2. Otherwise select `PGM` when `writes == 0` and there is at least one point lookup.
3. Otherwise select `Hash`.

The default operation window is 64 operations. The default minimum interval between switches is two completed windows. This cooldown prevents excessive rebuilding and switching.

When a switch is allowed, AdaptiveIndex creates a fresh target index and rebuilds it from canonical data. It does not migrate directly between index implementations. PGM rebuilds use `bulk_load()`; HashIndex and BPlusTree rebuilds use normal inserts.

### Online migration prototype

`src/migration/OnlineAdaptiveIndex.*` adds a separate concurrent facade for
B+Tree ↔ educational PGM-inspired migration, plus all directed pairs with the
official Dynamic PGM backend when enabled. The source stays authoritative while a worker collects
a consistent snapshot in small batches, builds a private candidate, and replays
ordered mutations. PGM model preparation happens before publication. Cutover
requires an empty delta queue and sequence parity, then old readers drain through
generation leases. Pre-cutover cancellation, queue limits and a deadline abort
discard the candidate while retaining the source.

The existing concrete indexes are protected by per-generation mutexes. This
supports concurrent clients but does not claim lock-free or parallel index
execution. Snapshot batches and publication briefly require an admission gate;
there is no full-dataset clone or rebuild inside that gate. Workload reversal
currently requests cancellation explicitly; no new drift detector is introduced.

Run the correctness/smoke demonstration after building with the Release preset:

```powershell
.\build\release\AdaptiveCoreOnlineDemo.exe
```

It emits stage timings for both directions and a cancellation example. These
are smoke measurements, not publication-ready performance results. The protocol,
API contract, tests and current limitations are documented in
[`docs/ONLINE_MIGRATION.md`](docs/ONLINE_MIGRATION.md).

Backend construction, loading and preparation use the existing stateless strategy
interface. Official DynamicPGM snapshot loading uses incremental upserts with
cancellation checks between calls; upstream calls cannot be interrupted internally.
Its updates are synchronous, so it needs no extra model preparation and exposes
no matching rebuild statistics. OFF builds reject explicit official requests.
Default construction and automatic policy choices remain unchanged. See
[migration backend architecture](docs/MIGRATION_BACKEND_ARCHITECTURE.md) for the
audit, readiness/cancellation boundaries and preservation tests.

An optional `OnlineMigrationController` observes completed request types and uses
a deterministic B+Tree/PGM/Hold policy to start migration or request cancellation
on reversal. It synchronizes its private workload analyzer and applies window,
persistence and cooldown rules. The core and manual migration APIs are unchanged.
See [`docs/ONLINE_CONTROL.md`](docs/ONLINE_CONTROL.md) for the exact thresholds,
composition API, concurrency contract and decision events. This controller is
not a statistical drift detector or a performance result.

`AdaptiveCoreMatchedExperiment` extends the existing experiment/reporting code
with a shared pre-generated trace, synchronized fixed/historical baselines,
controlled and workload-driven modes, one/four clients, reference checks and
four result CSVs. Controlled mode also includes a forced synchronous rebuild
control. It is isolated from the old allocation tracker. See
[`docs/MATCHED_EXPERIMENTS.md`](docs/MATCHED_EXPERIMENTS.md) for invocation,
scheduling, metric definitions and comparison limitations.

### Optional migration optimization studies

The original controller and ordered replay remain available. The follow-up studies test feasibility admission before starting a candidate, selective detached replay, scheduling observation and pacing, and directional cost profiles. The studies found accurate resource screening in one controlled shadow experiment and conditional replay savings. They also found a pacing regression and gaps in transient memory coverage. See the [supplementary claim and evidence table](docs/FINAL_RESEARCH_COMPLIANCE.md#supplementary-migration-optimization-evidence) and [reproduction inventory](docs/RESEARCH_ARTIFACTS_AND_REPRODUCIBILITY.md#supplementary-migration-optimization-artifacts).

The [TLA+ model](formal/AdaptiveMigration.tla) checks the bounded abstract migration protocol and preserves traces for deliberately faulty variants. Opt-in [event-driven memory profiling](docs/EVENT_DRIVEN_MEMORY_PROFILING.md) measures logical component estimates at lifecycle events that periodic sampling can miss. The [evidence inventory](docs/RESEARCH_ARTIFACTS_AND_REPRODUCIBILITY.md#formal-and-event-memory-evidence) describes both studies.

## Workload Generation

[`DatasetGenerator`](src/benchmark/DatasetGenerator.h) creates deterministic integer-key datasets:

- **Sequential**: consecutive keys starting from a configurable value.
- **Random**: unique keys sampled with a fixed seed.
- **Clustered**: unique keys selected from separated key regions, shuffled with a fixed seed.

The benchmark currently uses fixed seeds `2026` for Random and `3030` for Clustered workloads.

## Benchmark System

[`BenchmarkRunner`](src/benchmark/BenchmarkRunner.h) measures individual operations with `std::chrono::steady_clock`:

- Insert
- PointLookup
- RangeQuery
- Delete

It also exposes a generic callable timing method used for PGMIndex BulkLoad. BenchmarkRunner does not know about AdaptiveIndex or PGMIndex-specific APIs.

[`BenchmarkReporter`](src/benchmark/BenchmarkReporter.h) writes CSV records with this header:

```text
DatasetSize,Index,Dataset,Operation,OperationCount,TotalNanoseconds,AverageNanoseconds
```

The benchmark executable is [`BenchmarkMain.cpp`](src/benchmark/BenchmarkMain.cpp). It benchmarks:

- HashIndex: Insert, PointLookup, RangeQuery, Delete
- BPlusTree: Insert, PointLookup, RangeQuery, Delete
- PGMIndex: Insert, PointLookup, RangeQuery, Delete, BulkLoad
- AdaptiveIndex: Insert, PointLookup, RangeQuery, Delete

BulkLoad is a separate PGMIndex-only operation and does not replace normal Insert.

## Controlled Experiment

Run the controlled experiment with:

```powershell
.\build\AdaptiveCoreBenchmark.exe --experiment --output experiment_results.csv
```

Dataset sizes:

```text
100
1000
5000
10000
```

Workloads:

```text
Sequential
Random
Clustered
```

Expected records:

```text
3 workloads * (4 indexes * 4 operations + 1 PGM BulkLoad) * 4 dataset sizes = 204 records
```

The extra operation is BulkLoad, which exists only for PGMIndex.

The experiment prints progress for each dataset size and workload and reports total orchestration wall-clock time. Large runs can be slow because normal PGM insertion and deletion still involve expensive sorted-vector/model work.

### Final Adaptation Effectiveness Evaluation

Run the continuous changing-workload evaluation with:

```powershell
.\build\AdaptiveCoreBenchmark.exe --changing-workload --output changing_workload_results.csv
python scripts/analyze_changing_workload.py --input changing_workload_results.csv
```

This is the direct comparison between fixed `BPlusTree`, fixed `PGMIndex`, and
`AdaptiveIndex`. All three replay the same deterministic request stream; no
construction or initial bulk-load time is included in request latency.

The stream has five contiguous 256-operation phases by default: `Uniform`,
`HighlySkewed`, `Sequential`, `Mixed`, and `UniformAgain`. The labels are
experiment metadata only: `WorkloadAnalyzer` receives operations and observed
keys, never phase labels.

The CSV preserves the earlier phase-summary and switch-event columns and adds
adaptation metrics. A phase change is the first operation after a phase's
`PhaseBeginOperation`. Detection is the first completed AdaptiveIndex analysis
window strictly after that boundary; `DetectionDelayOperations` is the distance
between those operation numbers. It is intentionally an operation-count metric,
not a wall-clock claim.

Each `Switch` row includes the old/new index, rebuild duration, and averages
over 32 requests immediately before and immediately after the triggering
request (the triggering request is excluded from both windows). The phase
summary latency includes switching work because it is a real cost paid while
serving the stream; one-time initial construction is excluded.

`UpdateThroughput` rows report insert and delete throughput as
`OperationCount / elapsed_seconds`, derived from the timed requests for each
phase and system. Adaptive-to-baseline percentage fields are latency
differences, so a positive value means AdaptiveIndex was slower.

A switch is classified as potentially false when either (a) the deterministic
policy choice for the following 32-request evaluation window differs from the
selected index, or (b) it immediately reverses to the old index within that
window with no intervening phase boundary. `FalseSwitchRate` is false switches
divided by evaluated switches. This is a small deterministic diagnostic, not a
statistical proof of causality.

The analysis script writes these research graphs under `results/graphs/`:

- `changing_workload_phase_latency.png`
- `adaptive_switch_timeline.png`
- `adaptive_pre_post_switch_latency.png`
- `changing_workload_update_throughput.png`
- `adaptive_relative_to_baselines.png`

The experiment is a single deterministic in-process run. Nanosecond timings
can vary across machines and runs, and the results do not establish that the
adaptive approach is universally better. In particular, rebuild costs, the
simple policy, and the educational PGM implementation limit any broader claim.

## Building

Requirements:

- C++17 compiler
- CMake 3.20 or newer
- Ninja

Configure and build:

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

## Testing

All test expectations use `tests/TestCheck.h`. Its `CHECK` macro evaluates the
expression exactly once and exits with a diagnostic on failure, including in
Release builds with `NDEBUG`. Standard `assert` must not be used for test
expectations: it can silently remove checks and operations from Release tests.

The suite includes thirteen project test executables and two checks of the test
helper, including differential index-contract, online migration and workload
controller tests. The helper is compiled with `NDEBUG` in every configuration. Its failure
test requires a deliberately false expectation to exit with status 1 and report
the expression and source location; an unrelated crash is not accepted.

For separate reproducible Release and Debug builds, use the checked-in presets:

```powershell
cmake --preset release
cmake --build --preset release --parallel 4
ctest --preset release

cmake --preset debug
cmake --build --preset debug --parallel 4
ctest --preset debug
```

These builds live under `build/release` and `build/debug`. Use Release binaries
for performance measurements; Debug is for correctness and debugging. The
existing `build/` commands below remain supported. If using the Release preset,
the benchmark executable is `.\build\release\AdaptiveCoreBenchmark.exe`.

Run all registered tests:

```powershell
ctest --test-dir build --output-on-failure
```

The current test targets cover:

- Core HashIndex and BPlusTree behavior.
- PGMIndex model construction, search, mutation, range queries, bulk loading, and deferred rebuilding.
- Dataset sizes, uniqueness, distributions, and reproducibility.
- Benchmark timing results and custom operations.
- CSV reporting.
- AdaptiveIndex workload analysis, policy decisions, switching, cooldown behavior, and data correctness.

Current foundation work and deferred research scope are recorded in
[`docs/PROJECT_STATUS.md`](docs/PROJECT_STATUS.md).

The approved research direction and evidence-driven paper roadmap are recorded
in [`docs/RESEARCH_PLAN.md`](docs/RESEARCH_PLAN.md), with the logical contract in
[`docs/INDEX_CONTRACT.md`](docs/INDEX_CONTRACT.md) and an initial primary-source
comparison in [`docs/RELATED_WORK.md`](docs/RELATED_WORK.md).

## Running Benchmarks

Default dataset size:

```powershell
.\build\AdaptiveCoreBenchmark.exe
```

Explicit dataset size:

```powershell
.\build\AdaptiveCoreBenchmark.exe 32
```

CSV output:

```powershell
.\build\AdaptiveCoreBenchmark.exe 32 --output benchmark_results.csv
```

The executable continues to print results to the console. CSV output is optional and is created or truncated when requested.

### PGM Epsilon Experiment

Run the controlled PGM error-bound experiment with:

```powershell
.\build\AdaptiveCoreBenchmark.exe --pgm-epsilon --output pgm_epsilon_results.csv
```

It evaluates epsilon values `1, 2, 4, 8, 16, 32, 64` on dataset sizes
`1000, 5000, 10000` using deterministic Sequential and Random datasets. Each
configuration uses the same bulk-load input and point-lookup workload for its
comparison. The CSV reports bulk-load and point-lookup timing, segment count,
model memory estimate, average prediction error, and maximum prediction error.
The prediction errors are calculated from the stored PGM segments and their
actual dataset positions. No memory metric beyond the segment-model estimate
is claimed.

### Memory Footprint Experiment

Run the memory experiment with:

```powershell
.\build\AdaptiveCoreBenchmark.exe --memory --output memory_results.csv
```

The experiment compares HashIndex, BPlusTree, PGMIndex, and AdaptiveIndex on
deterministic Sequential and Random datasets of sizes `1000`, `5000`, `10000`,
and `50000`. Each index receives the same keys for a given dataset. HashIndex,
BPlusTree, and AdaptiveIndex are populated with inserts; PGMIndex is populated
with one bulk load because that is its intended construction path.

Memory is measured with a scoped allocation tracker around index population.
`TrackedAllocationBytes` is the live dynamically allocated bytes remaining
after population, while `PeakTrackedAllocationBytes` includes temporary
allocations during construction. `TotalFootprintBytes` adds the concrete index
object size to the live tracked allocation count. `LogicalPayloadBytes` is a
separate estimate of key bytes plus value characters and is not subtracted from
the allocation totals. The tracker excludes allocations made before the scope,
including generated datasets and CSV records.

The tracker uses a fixed in-process pointer registry and measures allocations
made through the benchmark's C++ allocation path during the scoped population.
It is intentionally not a process working-set probe; allocator bookkeeping and
allocations made through unrelated APIs are outside the reported fields.

This is an allocation-footprint comparison, not an exact physical-RAM or
process-working-set measurement. Standard-library allocator metadata and
implementation details are not reported separately, and the experiment does
not claim an exact structure-versus-payload split for containers whose internal
allocations are private. PGM bulk load can have a substantially higher peak
than its steady-state allocation because of temporary construction vectors.

## Benchmark Analysis

The reproducible Python analysis script reads `experiment_results.csv` and writes five PNG graphs:

```powershell
python scripts/analyze_results.py
```

Required Python packages:

- `pandas`
- `matplotlib`

Generated files:

- `results/graphs/point_lookup_performance.png`
- `results/graphs/range_query_performance.png`
- `results/graphs/insert_performance.png`
- `results/graphs/delete_performance.png`
- `results/graphs/pgm_bulk_load_performance.png`

The graphs compare measured `AverageNanoseconds` values by dataset size and workload. They are descriptive benchmark outputs; they do not establish that one index is universally faster than the others.

## Project Structure

```text
AdaptiveCore/
  CMakeLists.txt
  README.md
  src/
    adaptive/
      AdaptiveIndex.*
      AdaptivePolicy.*
      IndexChoice.h
      WorkloadAnalyzer.*
    benchmark/
      BenchmarkMain.cpp
      BenchmarkReporter.*
      BenchmarkRunner.*
      DatasetGenerator.*
      PgmEpsilonExperiment.*
      MemoryFootprintExperiment.*
    index/
      Index.h
      HashIndex.*
      BPlusTree.*
      PGMIndex.*
    storage/
      StorageEngine.*
    main.cpp
  tests/
    AdaptiveIndexTests.cpp
    BenchmarkReporterTests.cpp
    BenchmarkRunnerTests.cpp
    DatasetGeneratorTests.cpp
    IndexTests.cpp
    PGMIndexTests.cpp
    PgmEpsilonExperimentTests.cpp
    MemoryFootprintExperimentTests.cpp
  scripts/
    analyze_results.py
  results/
    graphs/
```

`StorageEngine` defaults to HashIndex and also accepts an externally constructed
`std::unique_ptr<Index>`, including OnlineAdaptiveIndex. It exclusively owns the
supplied implementation and forwards put/get/remove without migration or policy
logic. The basic executable keeps its default behavior; the research harness and
AdaptiveIndex are unchanged. See [StorageEngine facade integration](docs/STORAGE_INTEGRATION.md)
for ownership, application-side controller observation, focused tests and limits.

Generated build files, executables, and benchmark result CSV files are ignored by Git. PNG graphs under `results/graphs/` are generated analysis artifacts.

Research workloads, profiles and controlled pilots are documented in
[RESEARCH_WORKLOADS.md](docs/RESEARCH_WORKLOADS.md). Measured pre-sweep results and
the prior unexecuted matrix are in [RESEARCH_PILOT_RESULTS.md](docs/RESEARCH_PILOT_RESULTS.md).
The current telemetry semantics,10ms calibration,reverse pressure results and
720-run proposed primary manifest are in
[PRE_SWEEP_TELEMETRY_RESULTS.md](docs/PRE_SWEEP_TELEMETRY_RESULTS.md).
The current manifest is `configs/research_final_manifest.json`; it has not been executed.
