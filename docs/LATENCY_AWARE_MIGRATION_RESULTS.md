# Latency-aware migration scheduling results

The four arms are ordered replay with default scheduling, detached compression with default scheduling, ordered replay with adaptive scheduling, and both options together. The campaign uses six cells covering stable and mixed load, hot and uniform overwrites, read-heavy reverse migration, burst arrivals with read/write reversals, four concurrent clients, and a 16K construction-pressure cell. Incoming requests in the burst cell arrive in groups of eight at the same nominal time within each group. The four-client workload uses the existing serialized mutation journal and exact final-state oracle. The single-client companion jobs additionally check read and mutation replies.

All arms use the same lock-wait instrumentation, 4,096 logical pending limit, 4.5 s migration deadline, 12 s child timeout, and 384 MiB monitored peak working set. The 20 µs service latency target was fixed before preflight as a tight operating target and carried forward into the corrected study.

The initial 68-job confirmation used seeds 12100–12101. After an initial launch rejected missing dashboard source hashes, the first 520-job execution used seeds 12125–12144 and passed its outcome checks. Its telemetry exposed a timing defect. The MinGW implementation returned almost immediately from sub-millisecond sleeps. A standalone reproduction issued 424 requests for 100 µs and completed in 102 µs total. The Windows implementation now uses a high-resolution waitable timer with a 1 ms sleep fallback. The result affects pace fidelity and observed worker costs in the first scheduling campaign. Compression and historical experiments did not turn this scheduler on. The first campaign is retained as diagnostic evidence and is excluded from corrected effect estimates. [Original execution](../build/migration_extensions/scheduler_final/execution.json) · [Minimal reproduction](../build/migration_extensions/scheduler_sleep_repro.cpp)

The corrected confirmation uses seeds 12200–12201, and its frozen final plan specifies 480 timed runs and 40 checked jobs on the independent seeds 12225–12244. The workload, analysis, and timing target follow the original design. [Frozen corrected manifest](../configs/latency_migration_scheduler_study.json)

Timing estimates are paired by seed with pointwise 95% percentile-bootstrap intervals and a 1 ms scheduler-lateness p99 eligibility requirement. Valid outcomes stay in the all-pairs sensitivity population. Scheduler/ordered minus default/ordered estimates the effect of scheduling alone. Combined minus compressed isolates scheduling with compression enabled. Combined minus original describes the joint intervention. Scope and exact timing definitions are in the design document. [Scheduler design](LATENCY_AWARE_MIGRATION_SCHEDULER.md)

## Corrected results

All 520 jobs passed outcome and replay coverage validation, including all 40 checked companions. Of 480 timed jobs, 459 met the dispatch gate. Each arm published in 100 of 120 timed runs. The 20 remaining attempts per arm reached the construction-time backlog guard. There was no convergence gain under the tested guard. The corrected final execution used 287.750 seconds and 651,785,377 job bytes.

| Workload | Eligible pairs | Adaptive minus default response p99, ms [95% interval] | Migration duration, ms [95% interval] |
|---|---:|---:|---:|
| Hot overwrite | 20 | +0.004 [−0.013, 0.021] | +0.134 [−0.628, 0.906] |
| Uniform overwrite | 20 | +0.019 [0.001, 0.037] | +0.459 [−0.313, 1.198] |
| Bursty reversals | 18 | −6.368 [−17.750, 5.225] | −0.417 [−0.897, 0.060] |
| Read-heavy reverse | 20 | −0.032 [−1.283, 1.067] | +1.998 [0.517, 3.884] |
| Four clients | 14 | +27.748 [6.932, 50.782] | +29.032 [7.031, 53.188] |
| Construction guard | 20 | −0.002 [−0.031, 0.025] | −0.500 [−0.827, −0.187] |

The four-client result is a regression, with fixed-window throughput unresolved at −2.79 ops/s [−10.04, 4.46]. The service target-violation fraction changed by −0.28 percentage points [−0.98, 0.30]. The measured index-lock acquisition p99 changed by +5.6 µs [−0.2, 11.8]. With compression enabled, adding the scheduler raised four-client response p99 by 40.665 ms [13.051, 69.808] and migration duration by 42.860 ms [13.725, 73.651] among 10 eligible pairs. These outcomes do not support the proposed scheduling policy as a tail-latency improvement.

Ordered adaptive pacing activated in 7/20 four-client runs and all 20 construction-pressure runs. Mean recorded pause wall time was 23.398 ms and 9.033 ms in those two cells. In the hot overwrite cell only one adaptive run paced, but the worker still spent a mean 11.289 ms in scheduling decisions per run. The high-backlog override permits progress while pressure persists. It cannot fix a construction path that accumulates 4,096 pending mutations before replay. The results are specific to the tested targets, timer, checkpoints, hardware and workloads. [Per-job results](../build/migration_extensions/scheduler_corrected_analysis/per_job.csv) · [Paired results](../build/migration_extensions/scheduler_corrected_analysis/paired.csv) · [Validity](../build/migration_extensions/scheduler_corrected_analysis/validity.csv) · [Executable and data provenance](../build/migration_extensions/scheduler_corrected_analysis/provenance.json)

Across both extensions, 872 jobs belong to the final outcome-valid research sets. Another 704 jobs were preserved across confirmations and the initial scheduler diagnostic campaign. All six execution batches used 862.998 seconds and 1,897,047,586 bytes including their raw manifests, ledgers and inventories. [Historical verification](../build/migration_extensions/historical_verification.json)

![Paired response p99 change](figures/latency_scheduler_response_p99.svg)

![Paired migration-duration change](figures/latency_scheduler_migration_duration.svg)

## Reproduce

Use C++17, GNU C++ 15.2, Ninja, and Python 3.11. Set the MSYS2 MinGW64 runtime on PATH on Windows. Build the checkpoint with Official PGM enabled and generate fresh manifests for that executable.

```powershell
$r = 'build/reproduce_scheduler'
$b = "$r/release_on"
cmake -S . -B $b -G Ninja -DCMAKE_BUILD_TYPE=Release -DADAPTIVECORE_ENABLE_OFFICIAL_PGM=ON
cmake --build $b --parallel 4 --target AdaptiveCoreResearchPilot OnlineMigrationTests
ctest --test-dir $b -R '^OnlineMigrationTests$' --output-on-failure
python -B scripts/plan_migration_extensions.py scheduler preflight $b "$r/preflight.json"
python -B scripts/run_optional_study.py "$r/preflight.json" $b "$r/preflight"
python -B scripts/plan_migration_extensions.py scheduler final $b "$r/final.json" --confirmation "$r/preflight/ledger.jsonl"
python -B scripts/run_optional_study.py "$r/final.json" $b "$r/final"
python -B scripts/analyze_migration_extensions.py "$r/final" "$r/analysis"
```
