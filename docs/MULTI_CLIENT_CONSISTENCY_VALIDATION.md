# Multi-client migration consistency validation

Starting checkpoint `415eb9957616be2a31dbc58664f0de89cac052bd` on `feature/pluggable-migration-backends`. This optional follow-up tests foreground consistency and reader lifetime during migration with up to eight clients. The historical primary, matched-baseline and pressure studies retain their original source and executable provenance. See the [final research compliance report](FINAL_RESEARCH_COMPLIANCE.md).

## Synchronization and test boundary

`OnlineAdaptiveIndex::gate_` serializes successful foreground mutations, canonical state and log updates, read admission, cancellation, and publication. One acknowledged insert or overwrite advances the sequence once. A delete advances it only when the key existed and was erased. Each generation has a `data_mutex` around backend operations, including reads that may trigger model work. A read lease owns a shared reference to its generation and increments its reader count under a separate reader mutex. This is a generation lifetime guarantee. A lease acquired while a generation is still active can see later changes to that generation, so successive calls under one lease have no point-in-time snapshot guarantee. [Migration implementation](../src/migration/OnlineAdaptiveIndex.cpp)

The migration worker builds a private candidate from the versioned canonical snapshot. The snapshot scan preserves values or absence for post-boundary writes to keys it has yet to scan. Replay detaches bounded ordered batches under the gate, applies them outside the gate and checks sequence continuity. The worker performs backend read preparation before signaling Ready. Publication takes the gate, rechecks cancellation and lag, and exchanges the active generation only when the pending queue is empty and the candidate sequence matches the source. The worker then waits for outstanding old-generation leases and references. The lifecycle mutex serializes worker creation and joining. [Migration implementation](../src/migration/OnlineAdaptiveIndex.cpp) · [Backend strategies](../src/migration/MigrationBackend.cpp)

Previous tests already exercised both native directions, partial build and replay, a small concurrent history, cutover ordering, and reader lifetime. The optional suite also exercised all six directed paths and two foreground clients on the four official-backend edges. This follow-up applies one oracle and one controlled schedule to the larger client matrix. [Prior native tests](../tests/OnlineMigrationTests.cpp) · [Prior optional-backend tests](../tests/OfficialMigrationBackendTests.cpp)

## Harness and oracle

- Each schedule begins with exactly 1,024 seeded keys and verifies the initial range and sequence. Each wave releases 1, 2, 4 or 8 client threads through a start barrier. A client performs one operation per wave. Operations include point queries, inclusive ranges, inserts, overwrites and deletes.
- The oracle records invocation and return event ordinals and enumerates candidate orders of up to eight operations. A return preceding another invocation imposes a precedence constraint. Overlapping calls can appear in either order if their replies and resulting contents match the reference map. Per-wave key projection keeps the search small. A full-range check independently rejects duplicate, unordered or unexpectedly altered keys. The accepted terminal state becomes the next wave's starting state. Exceptions fail the run. A separate sequence check counts every acknowledged put and every successful delete, including operations whose values are later overwritten or erased.
- Controlled schedules explicitly pause the worker or delayed writer at existing test hooks. Stress schedules use natural OS scheduling between client barriers. Seeds reproduce operation selection and values. Invocation and return records capture the schedule that actually ran.
- The trace records each starting map, wave intents, event ordinals, exact replies, map deltas, lease range replies, and migration state samples. It flushes state and operation records as the schedule progresses. State fields read from separate APIs are taken at controlled quiescent checkpoints for timing-sensitive assertions. Stress samples are diagnostic. The runner stops on a failure and records its schedule number and reason. The optional schedule argument reruns that case in isolation with a fresh trace path.

The checker establishes legal results for these bounded histories, with quiescent boundaries between waves. It does not establish formal linearizability, monotonic observations across retained leases, continuous-load behavior, or safety under arbitrary schedules, allocation failures, shutdown races or thread counts. A backend accessed directly has its own synchronization requirements. Multiple clients here means simultaneous callers of the wrapper. [Harness source](../tests/MultiClientMigrationTests.cpp)

## Controlled migration coverage

Every directed pair runs every client count with both gate outcomes. The native pair is B+Tree ↔ PGM-inspired. Optional builds also cover B+Tree ↔ Official Dynamic PGM and PGM-inspired ↔ Official Dynamic PGM. The harness requests those paths explicitly. Controller selection and the default build option are unchanged.

| Stage | Evidence checked |
|---|---|
| Snapshot scan | Pause after a positive partial batch. Distinct groups overwrite and delete unscanned keys. Assert the original family and snapshot boundary. Assert that candidate construction receives the original snapshot cardinality. |
| Candidate build | Pause at a positive construction checkpoint before all seeded entries are loaded. Insert new keys, issue mixed operations, and put and delete the same hot key from different clients. The source remains authoritative. |
| Detached replay | Pause after at least one record has applied while other detached records remain unapplied. Foreground clients add pending mutations. Check lag and subsequent parity. |
| Ready and catch-up | Reach Ready at zero lag with the source still active. A group of foreground writes advances the sequence and invalidates parity. Assert a further replay round and a second Ready at zero lag. |
| Cancellation wins | Cancel at the second Ready before publication. Assert the original family, exact contents and cleanup of retained log records, preserved values, pending/detached records and retirement state. Restart immediately and verify a fresh boundary, empty inherited capture and exact published contents. |
| Publication wins | Block an in-flight put before the foreground gate and resume the worker. While the put is still blocked, compare the published target's full contents and sequence to the expected source state at cutover. Verify that cancellation is rejected. Release the put and verify exactly one sequence increment and the expected live state. |
| Reader drain | Take separate prepublication leases and issue reads through those leases and the live API after the delayed put. Verify every returned range. Release all but the last lease, check that completion is still blocked, then release the final lease and verify reclamation. |

## Stress design and resource bounds

Native stress crosses two paths, four client counts, three mixes, two key distributions and seeds `20261` and `20262`. Each schedule has 16 waves. Read-heavy uses six reads and two writes per eight-operation recipe. Write-heavy uses two reads and six writes. Mixed uses four of each. Disjoint-key clients use separate eight-key windows. Hot-key clients share two mutable keys, with range queries allowed to include a neighboring read-only key. Official supplemental stress uses the four official edges, 2/4/8 clients, both key distributions, mixed operations and seed `20261`.

Bounds are eight clients per wave, at most 1,032 logical keys per schedule, five seconds for each controlled handshake or terminal wait, and a 20-second migration deadline for controlled schedules. The stress schedule uses the production default 30-second migration deadline. CTest applies a 60-second process timeout to the controlled test. The manual driver applies 90 seconds per campaign. There is no OS memory quota. The logical state bound, wave size and schedule counts limit the work. The reported peak working set is the Windows process high-water metric. Runtime includes tracing and the oracle and cannot be used to infer scalability or backend performance. [Resource sampler](../src/benchmark/ProcessResources.cpp)

## Results

The two Release ON campaigns completed with zero failures. Workload call counts exclude seeding, oracle reads, migration control calls and lease acquisition. Controlled counts include range calls through old leases and the live API.

| Campaign | Native schedules | Native calls | Official schedules | Official calls | Wall time | Peak working set |
|---|---:|---:|---:|---:|---:|---:|
| Controlled | 16 | 548 | 32 | 1,096 | 3.095 s | 6,164,480 bytes |
| Stress | 96 | 5,760 | 24 | 1,792 | 2.262 s | 6,922,240 bytes |

All controlled publication outcomes reached exact target contents at cutover. The delayed put then appeared in the live generation and advanced the source sequence once. Preadmitted leases returned the old generation's range while the live API returned the updated range. Retirement waited for the final lease. Every prepublication cancellation kept the original family active, preserved the foreground changes, and allowed a successful immediate restart. No migration-core defect was observed in the completed schedules. The stand-alone schedule selector also reproduced controlled case 8 successfully. [Harness source](../tests/MultiClientMigrationTests.cpp)

| CTest configuration | Passed | Controlled schedules included |
|---|---:|---:|
| Release, Official Dynamic PGM OFF | 26/26 | 16 |
| Debug, Official Dynamic PGM OFF | 26/26 | 16 |
| Release, Official Dynamic PGM ON | 27/27 | 48 |
| Debug, Official Dynamic PGM ON | 27/27 | 48 |

## Research preservation

The historical primary (720 jobs), matched evaluation (240 jobs), and pressure study (320 jobs) were preserved and were not rerun. SHA-256 verification of the existing local backup passed before and after validation, covering 19,480 files and 7,147,234,536 bytes. The original workspace files were reconciled to that inventory. All 19,477 unchanged workspace files, including the literature DOCX and final compliance report, matched. The backed-up CMake file matched the starting commit after normalizing checkout line endings. The two remaining inventory entries are the backup's copy of the review presentation and Git bundle. The backup inventory SHA-256 is `204a338a2968c1a31de490c200e013d9332f7c6420cb073c9c3646ef2c068bc8`.

Local validation traces, sanitizer logs and verification receipts are under the ignored `build/multi_client_20261209` directory. The full suite logs are `ctest_final.log` in each configuration subdirectory. The new evidence concerns wrapper correctness under bounded histories and leaves the historical performance conclusions and their measurement limits in place. [Preservation tool](../scripts/preserve_research_evidence.py) · [Research provenance](FINAL_RESEARCH_COMPLIANCE.md)

## Toolchain and reproduction

Validated with Windows MinGW-w64 GNU C++ 15.2.0 in C++17 mode, CMake 4.4.3, Ninja 1.13.2 and Python 3.11.9. The optional build uses the vendored official PGM sources. Configure each combination in a separate directory. The CTest command writes the complete suite log and a controlled history into that directory.

```powershell
$root = 'build/multi_client_20261209'
foreach ($type in @('Release', 'Debug')) {
    foreach ($official in @('OFF', 'ON')) {
        $dir = "$root/$($type.ToLowerInvariant())_$($official.ToLowerInvariant())"
        cmake -S . -B $dir -G Ninja "-DCMAKE_BUILD_TYPE=$type" "-DADAPTIVECORE_ENABLE_OFFICIAL_PGM=$official"
        if ($LASTEXITCODE) { throw "CMake configure failed: $dir" }
        cmake --build $dir --parallel 4
        if ($LASTEXITCODE) { throw "Build failed: $dir" }
        ctest --test-dir $dir --timeout 120 --output-on-failure --output-log "$dir/ctest_final.log"
        if ($LASTEXITCODE) { throw "CTest failed: $dir" }
    }
}
```

From the repository root, run the two Release ON campaigns with a process timeout and separate trace files. To isolate a case, append the schedule number printed in the trace and use a new output path.

```powershell
@'
from pathlib import Path
from subprocess import run

root = Path('build/multi_client_20261209').resolve()
exe = root / 'release_on' / 'MultiClientMigrationTests.exe'
for mode in ('controlled', 'stress'):
    with (root / f'release_on_{mode}.log').open('w', encoding='utf-8') as log:
        run([str(exe), '--' + mode, str(root / f'release_on_{mode}_history.txt')],
            cwd=root, stdout=log, stderr=log, timeout=90, check=True)
    print((root / f'release_on_{mode}.log').read_text(), end='')
'@ | python -B -
```

## Sanitizers

Fresh `g++ -std=c++17 -g -fsanitize=…` compile-and-link probes used a program that starts and joins a thread. ThreadSanitizer failed to link because the linker could not find `-ltsan`. AddressSanitizer failed for `-lasan`. UndefinedBehaviorSanitizer failed for `-lubsan`. None of the probes produced a runnable executable. No sanitizer validation was possible with the installed toolchain. Diagnostics are in `build/multi_client_20261209/sanitizer_*.log`.
