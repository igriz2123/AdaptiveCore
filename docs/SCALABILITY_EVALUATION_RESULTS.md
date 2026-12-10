# Dataset and multi-client scalability

This study measures scheduled throughput and migration cost as offered pressure and index population change on one Windows host. Client count, aggregate request rate, and initial population are treated as distinct experimental factors. The [real-world key study](REAL_WORLD_DATASET_RESULTS.md) uses a separate design. This study uses dense synthetic keys.

## Experimental design

| Axis | Initial keys | Clients | Aggregate offer (ops/s) | Request mix |
|---|---:|---|---|---|
| Equal aggregate offer | 16,384 | 1, 2, 4, 8 | 16,000 | 50% point, 10% range, 40% overwrite |
| Growing aggregate offer | 16,384 | 1, 2, 4, 8 | 16,000 / 32,000 / 64,000 / 128,000 | 17% point, 3% range, 80% overwrite, hot live-key access |
| Population | 4,096 / 16,384 / 65,536 / 262,144 | 4 | 20,000 | 85% point, 10% range, 5% overwrite |
| Educational reference | 4,096 | 1 | 16,000 | Same mix as equal aggregate offer |

The first three axes use fixed B+Tree, fixed Official Dynamic PGM, and both migration directions between them. The educational reference compares fixed B+Tree with fixed educational PGM. Mutation is overwrite-only and every working set uses the same initial contents and trace across matched arms. The generator runs independently of client count. A dispatcher routes request positions round-robin to separate FIFO lanes. It invokes migration at the scheduled dispatch of request 769. Earlier requests can still be queued, so the trigger defines a common offered boundary and the snapshot sequence still reflects actual completed mutations. No controller or migration protocol tuning was used.

Each timed run offers 3,072 arrivals. Response latency starts at scheduled arrival, service latency starts when the worker dequeues the request, and queue wait is measured from actual dispatch to that dequeue. Queue wait includes backlog and wake-up effects. Service latency also includes index synchronization and cannot isolate mutex wait. Fixed-window throughput counts completions before `3,072/rate`. Drain throughput includes queued requests after that boundary. Per-client counts use the same window. Windows process CPU and peak working set include the harness. Peak memory also includes setup and validation structures, limiting attribution to the index itself.

The bounded preflight used seed 10190. All four million-key arms exceeded the 700 MiB live peak-working-set guard in both passes, which excludes that size from final inference. Maximum observed peak outside the excluded size and actual time and bytes are recorded in campaign ledgers. The fixed backend concurrency diagnostic below was investigated before confirmation. The final [manifest](../configs/scalability_study.json) selected ten paired seeds 10200–10209 under the raw-output budget and rotated and reversed arm order within each block. It predeclared 500 timed jobs and 30 single-client checked companions. Budgets were 12 seconds and 16 MiB per job, 700 MiB peak working set, 1,800 seconds and 1,792 MiB final aggregate output. The prelaunch estimate including margin was 530 seconds and 1,632,103,966 job bytes. The monitor checks the Windows lifetime peak periodically and compares the recorded peak afterward.

Use within-run nearest-rank percentiles and seed-level paired mean differences with 10,000 deterministic bootstrap resamples and pointwise 95% intervals. Timing pairs require both arms to have dispatch p99 ≤1 ms. Every valid outcome remains in the all-pairs data and the validity ledger. The equal-offer rate ratio measures delivered throughput relative to one client at identical demand. Dividing by client count gives achieved-rate efficiency at that offer. Neither quantity estimates maximum throughput speedup. The growing-offer axis changes demand and client count together, and supplies no comparable speedup estimate.

## Concurrency and preflight failure

The timed online arms call the existing generation wrapper directly. Successful writes return their assigned sequence from inside the existing write gate. The harness orders those records offline and verifies exact final contents, sequence continuity and replay parity. It adds no second write gate. Fixed mutable backends use exclusive writes, fixed B+Tree and official reads can share the lock, and fixed educational PGM uses one client because its read path can rebuild models. This design retains existing online gate, per-generation synchronization, and reader leases.

The first screen observed a Windows access violation (`0xC0000005`) in fixed Official Dynamic PGM at 8 clients and 128,000 ops/s. The same configuration reproduced it. An instrumented Windows debugger located the fault in an official upsert while the harness was using MinGW's pthread-backed reader-writer lock. A bounded standalone exclusion probe observed no overlap, so the experiment does not establish a specific defect in MinGW or the official index. The Windows fixed benchmark now uses native SRW locking with shared read admission and exclusive write admission. Thirty exact reproducer executions passed with the replacement. A regression test exercises the affected configuration. The original failing receipt, reproduction logs, and both preflight ledgers are retained. Historical experiments used different harness configurations and keep their own provenance. [Initial preflight](../build/real_scalability_20261209/scale_preflight/ledger.jsonl) · [Reproduction](../build/real_scalability_20261209/scale_reproduction) · [Confirmation](../build/real_scalability_20261209/scale_confirm/ledger.jsonl)

Checked single-client companions validate point and range replies on their scheduled traces. The separate multi-client controlled and stress harness allows logical alternatives for overlapping operations and checks read replies, generation lifetime, cancellation and restart on bounded histories. This is stronger than forcing the concurrent traces into trace-ID order. It does not make the full timed history a read-reply proof. [Multi-client correctness method](MULTI_CLIENT_CONSISTENCY_VALIDATION.md)

## Client-count results

At 16,000 offered ops/s, all four arms delivered about 15,972–15,989 ops/s across the client-count cell means. The 8-to-1 achieved-rate ratios and 95% intervals were 1.00033 [0.99990, 1.00075] for fixed B+Tree, 0.99948 [0.99876, 1.00029] for fixed official, 0.99945 [0.99893, 1.00003] for forward, and 0.99964 [0.99909, 1.00020] for reverse. Equal-offer achieved-rate efficiency at eight clients was approximately 12.5% in each arm. That number reflects one client already meeting this particular offer.

| Arm | One-client service p99 (ms) | Eight-client service p99 (ms) | Paired change (ms), 95% CI |
|---|---:|---:|---:|
| Fixed B+Tree | 0.040 | 0.117 | +0.077 [0.073, 0.082] |
| Fixed official | 0.048 | 0.134 | +0.086 [0.079, 0.094] |
| B+Tree → official | 0.047 | 0.160 | +0.113 [0.105, 0.122] |
| Official → B+Tree | 0.047 | 0.170 | +0.123 [0.111, 0.136] |

At eight clients and 128,000 offered ops/s under the hot 80%-overwrite mix, mean fixed-window throughput was 127,967 for fixed B+Tree, 127,950 for fixed official, 127,925 for forward, and 127,325 for reverse. Mean response p99 was respectively 0.054, 1.176, 0.645 and 1.736 ms. Five forward and three reverse runs published after the final successful mutation at this endpoint. The other 12 published during writes. All 60 online runs in the lower growing-offer cells published during writes. These are short offers sharing the same aggregate operation count. A load increase also shortens the offered window and moves the trigger earlier in wall time. The response and service tails give more separation than completion throughput near the offer. No observation here defines sustained capacity.

More workers extend the service tail at the equal aggregate offer. Fixed writers must exclude each other and concurrent readers, and the online wrapper also serializes write admission and protects each generation's data path. The results are consistent with contention, but cannot partition the increase between synchronization, wake-up, scheduling, and backend work. An instrumented follow-up could separate write-gate and per-generation wait from backend service. Population-related work should be profiled before considering snapshot-memory or construction optimizations.

## Population results

The timed population arms ran at four clients and 20,000 offered ops/s. These are means over ten seeds per cell.

| Initial keys | Forward migration (ms) | Reverse migration (ms) | Forward peak working set (MiB) | Reverse peak working set (MiB) |
|---:|---:|---:|---:|---:|
| 4,096 | 3.842 | 3.324 | 11.46 | 11.53 |
| 16,384 | 14.591 | 10.616 | 26.34 | 27.22 |
| 65,536 | 66.242 | 44.793 | 82.52 | 86.27 |
| 262,144 | 298.792 | 164.314 | 299.17 | 324.51 |

Relative to 4,096 keys, the eligible paired increase at 262,144 keys was +294.95 ms [289.70, 301.59] forward and +160.99 ms [158.78, 163.28] reverse. At 262,144 keys snapshot and construction averaged 60.06 and 197.93 ms forward, and 50.17 and 102.40 ms reverse. Mean catch-up wall time was below 0.4 ms in either direction, and mean publication was below 0.5 µs. CPU grew from 180–189 ms at 4,096 keys to 1,053–1,131 ms across the online arms at 262,144 keys. These CPU values include the dispatcher and setup. At the largest evaluated size, fixed B+Tree and official averaged 286.15 and 267.06 MiB of peak working set.

At 4,096, 16,384 and 65,536 keys, all 60 timed population migrations published while successful writes were still completing. At 262,144 keys, all 20 published after the final successful write. Average maximum pending entries at the largest size were 114.5 in each direction. The result identifies the tested transition across population sizes under this short read-heavy workload. It does not resolve convergence under a sustained stream or infer a general memory limit.

## Validation and resource accounting

All 530 final jobs were outcome-valid. All 30 scheduled single-client checked companions verified foreground replies, and all 252 migration attempts completed with exact mutation sequence, parity, source-to-target authority and reclamation. Two of 500 timed jobs crossed the dispatch gate. The paired plots use eligible samples. The maximum final process peak working set was 325.77 MiB. Final serial execution used 316.219 seconds and 1,181,150,190 job bytes. The initial and confirmation screens took 37.313 and 36.328 seconds and used 110,198,385 and 110,859,892 bytes, respectively.

The explicit multi-client correctness companion passed 48 controlled schedules and 120 natural-scheduling stress histories, totaling 9,196 foreground calls. Controlled schedules cover cancellation, publication races, and reader retention through reclamation across the six available migration edges. Stress used up to eight callers with a bounded reply oracle. Neither campaign ran as part of timed performance measurement. [Controlled history](../build/real_scalability_20261209/scale_multi_client_controlled_history.txt) · [Stress history](../build/real_scalability_20261209/scale_multi_client_stress_history.txt)

The educational reference at 4,096 keys achieved a mean of 667 fixed-window ops/s at a 16,000 ops/s offer, while matched fixed B+Tree delivered 15,986 ops/s. This is a fixed-index reference at one mixed workload. It supplies no educational multiclient or large-population extrapolation.

| CTest build | Official PGM OFF | Official PGM ON |
|---|---:|---:|
| Release | 26/26 | 27/27 |
| Debug | 26/26 | 27/27 |

The prior installed MinGW sanitizer-runtime limitation still applies. No sanitizer validation is claimed. SHA-256 checks verified the original 19,480-file backup, 31,775 unchanged protected baseline paths, and the retained study artifacts. The two final studies and their screening runs used 670.501 seconds and 2,137,677,495 job bytes. The isolated failure-reproduction files add about 108 MB. The dataset extracts and derived keys occupy about 20 MB. The earlier 2,032 research jobs were not rerun.

[Throughput versus clients at fixed offer](../build/real_scalability_20261209/scale_analysis/equal_offer_throughput.svg) · [Throughput versus clients at growing offer](../build/real_scalability_20261209/scale_analysis/growing_offer_throughput.svg) · [Tail latency](../build/real_scalability_20261209/scale_analysis/equal_offer_tail.svg) · [Migration versus size](../build/real_scalability_20261209/scale_analysis/migration_size.svg) · [Working set versus size](../build/real_scalability_20261209/scale_analysis/memory_size.svg) · [Per-client counts](../build/real_scalability_20261209/scale_analysis/per_client.csv) · [Paired effects](../build/real_scalability_20261209/scale_analysis/paired_effects.csv) · [Outcomes](../build/real_scalability_20261209/scale_analysis/outcomes.csv) · [Validity ledger](../build/real_scalability_20261209/scale_analysis/validity.csv) · [Raw checksums](../build/real_scalability_20261209/scale_final/SHA256SUMS.txt)

## Reproduction

The experiment uses C++17, Windows MinGW GNU 15.2.0, Ninja, CMake, Python 3.11 and the enabled vendored backend. The executed manifest captures exact executable and source hashes against base `538643c6bd1f8de95fba84a2236ce6177ab0ef40`. Recreate a fresh plan after building the recorded benchmark configuration. [Launch receipt](../build/real_scalability_20261209/scale_final/launch.json)

```powershell
$d = 'build/real_scalability_20261209'
$b = "$d/scale_release_on"
cmake -S . -B $b -G Ninja -DCMAKE_BUILD_TYPE=Release -DADAPTIVECORE_ENABLE_OFFICIAL_PGM=ON
cmake --build $b --parallel 4 --target AdaptiveCoreResearchPilot MultiClientMigrationTests
python -B scripts/plan_scalability_study.py preflight $b "$d/new_scale_preflight_manifest.json"
python -B scripts/run_optional_study.py "$d/new_scale_preflight_manifest.json" $b "$d/new_scale_preflight"
python -B scripts/plan_scalability_study.py final $b "$d/new_scale_final_manifest.json" --confirmation "$d/new_scale_preflight/ledger.jsonl"
python -B scripts/run_optional_study.py "$d/new_scale_final_manifest.json" $b "$d/new_scale_final"
python -B scripts/analyze_scalability.py "$d/new_scale_final" "$d/new_scale_analysis"
& "$b/MultiClientMigrationTests.exe" --controlled "$d/new_scale_controlled.txt"
& "$b/MultiClientMigrationTests.exe" --stress "$d/new_scale_stress.txt"
```
