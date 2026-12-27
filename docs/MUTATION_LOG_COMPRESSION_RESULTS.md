# Mutation-log compression results

The campaign compared ordered replay and detached compression, using the same starting contents, request trace, schedule, batch size of 64, logical pending guard of 4,096, and 4.5 s migration deadline. Each arm used fresh child processes. The 48-job preflight used seeds 12000–12001. The frozen final plan specifies 320 timed and 32 exact-reply jobs on 20 held-out seeds, 12025–12044. It covers hot and uniform overwrites, distinct new keys, delete-heavy traffic, mixed insert/erase/reinsert, read-heavy reverse migration, write/read reversals, and a construction-pressure cell. The reversal trace changes the operation mix under a fixed manual migration trigger. Its controlled cancellation evidence comes from tests. A 12 s watchdog, 384 MiB peak working-set check, and 12 MiB output ceiling apply per child. The preflight estimate was 288 seconds and 509,695,423 bytes. [Frozen manifest](../configs/mutation_log_compression_study.json)

Outcome validity requires exact final state, one execution per operation, matching trace fingerprints and schedules, ordered mutation accounting, correct source authority and cleanup, and publication parity where applicable. The checked companions additionally verify replies. Backlog cancellations remain valid observations. Timing eligibility requires both jobs in a pair to have dispatch p99 at most 1 ms. Effects use matched seed blocks and pointwise 95% percentile bootstrap intervals with 10,000 replicates. Given scheduling noise, recorded replay calls are reported alongside the logical coverage actually observed in each arm.

## Results

All 352 held-out jobs passed the outcome validator. Each arm published in 140 of 160 timed attempts. The other 20 per arm were backlog cancellations in the 16K construction cell, before replay. The detached log mode could neither reduce that queue's 4,096 logical pending mutations nor rescue those attempts. The bounded concurrent tests exercised all six directions, later writes overlapping detached replay, injected failure and recovery, cancellation and reclaim. The full Release suite with Official PGM enabled passed 28/28.

| Workload | Calls avoided as a share of compressed logical work | Paired replay-time change, ms [95% interval] |
|---|---:|---:|
| Hot overwrite | 4.54% | +0.391 [0.334, 0.445] |
| Uniform overwrite | 0.60% | +0.362 [0.312, 0.412] |
| Write/read reversals | 4.46% | See paired table |
| Read-heavy | 0% | See paired table |
| Distinct inserts | 0% | See paired table |
| Delete-heavy | 0.14% | See paired table |
| Mixed insert/erase/reinsert | 26.49% | −3.705 [−3.826, −3.589] |
| Construction pressure | No replay | 0 |

In the mixed cell, compression reduced candidate calls from 72,991 to 53,655 across 20 runs and lowered active replay time. Total migration duration changed by −0.318 ms [−1.448, 0.935], and response p99 by −0.002 ms [−0.036, 0.031]. In the hot overwrite cell, response p99 changed by +0.006 ms [−0.023, 0.033]. Uniform overwrite had a pointwise p99 reduction of −0.047 ms [−0.080, −0.010] alongside higher replay time. These measurements do not establish a general foreground benefit. Neither hot nor mixed workloads resolved an estimated peak log-memory reduction. Physical calls saved depend on repetition inside a detached batch. Mixed versus overwrite differences also depend on the backend and measured capture timing.

The final execution used 189.296 seconds and 363,460,506 job bytes. [Per-job data](../build/migration_extensions/compression_analysis/per_job.csv) · [Paired effects](../build/migration_extensions/compression_analysis/paired.csv) · [Validity](../build/migration_extensions/compression_analysis/validity.csv) · [Provenance](../build/migration_extensions/compression_analysis/provenance.json)

![Paired physical replay effects](figures/mutation_log_physical_replay.svg)

## Reproduce

Use C++17, GNU C++ 15.2, Python 3.11 and Ninja. Build at the compression milestone for an equivalent option and telemetry surface. The frozen manifest preserves the exact benchmark executable and source hashes. A fresh build requires freshly generated manifests.

```powershell
$r = 'build/reproduce_compression'
$b = "$r/release_on"
cmake -S . -B $b -G Ninja -DCMAKE_BUILD_TYPE=Release -DADAPTIVECORE_ENABLE_OFFICIAL_PGM=ON
cmake --build $b --parallel 4 --target AdaptiveCoreResearchPilot OnlineMigrationTests
ctest --test-dir $b -R '^OnlineMigrationTests$' --output-on-failure
python -B scripts/plan_migration_extensions.py compression preflight $b "$r/preflight.json"
python -B scripts/run_optional_study.py "$r/preflight.json" $b "$r/preflight"
python -B scripts/plan_migration_extensions.py compression final $b "$r/final.json" --confirmation "$r/preflight/ledger.jsonl"
python -B scripts/run_optional_study.py "$r/final.json" $b "$r/final"
python -B scripts/analyze_migration_extensions.py "$r/final" "$r/analysis"
```
