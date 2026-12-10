# Automatic three-backend adaptation results

## Study design

Each evaluation cell compares the counts-only legacy online controller, binary cost-aware online controller, three-backend cost-aware online controller, fixed B+Tree, fixed Official Dynamic PGM, and fixed educational PGM. Online arms start in B+Tree. The two cost-aware arms load the same independently calibrated table and settings. Their candidate sets differ. Runs in a block replay the same initial contents, fingerprinted trace and scheduled arrivals. Each arm runs 1,024 operations through one client. Arm order rotates by seed and reverses on alternating blocks to limit systematic order effects.

| Cell | Keys | Offered ops/s | Access pattern |
|---|---:|---:|---|
| Stable | 768 | 8,000 | Uniform point reads. |
| Long | 768 | 8,000 | 256 mutation-heavy operations, then 768 point reads. |
| Brief | 768 | 8,000 | 384 mutation-heavy operations, 128 light-mutation read-heavy operations, then 512 mutation-heavy operations. |
| Pressure | 2,048 | 16,000 | Hot-key workload with 256 point reads then 768 mutation-heavy operations. |
| Real ranges/reversals | 768 | 8,000 | Hot-key requests over the preserved USGS sample. Four 256-operation phases alternate point-heavy and range-heavy demand. |

Mutation-heavy phases use 45% points, 15% ranges, and 40% overwrites. Light-mutation read-heavy phases use 90%, 5%, and 5%. Range-heavy phases use 30%, 65%, and 5%. The USGS sample consists of event-time keys and the requests are synthetic. [Dataset preparation and provenance](REAL_WORLD_DATASET_RESULTS.md)

Calibration used 90 jobs at 768 and 2,048 keys with seeds 10600–10602. These include three fixed families under each of three workload classes and all six forced edges under mutation pressure. All 90 independent preflight jobs passed with seeds 10650–10651. Held-out seeds 10700–10719 were frozen for 600 timed runs and 120 additional exact-reply companions on four prespecified seeds. The planned execution estimate was 258 seconds and 698,586,560 job bytes. The stage ran under 850 seconds and 960 MiB, a 12-second child watchdog, and a monitored 384 MiB peak working-set limit. It used the core's 30-second migration deadline and 4,096-record backlog guard. The child watchdog is the stricter time limit. The first launch was stopped before any job by the source fingerprint check. The corrected manifest added hashes for the analysis tools and reused the same preflight receipt and experimental settings.

The primary endpoints are differences in cumulative foreground response time and fixed offered-window throughput, three-backend minus cost-aware binary. Outcome validity requires exact final state, one execution per request, ordered mutation continuity, correct authority, and any applicable publication parity and reclamation. Checked companions additionally compare each point, range, or mutation reply to a sequential oracle. The matched timing population requires both runs' dispatch p99 to be at most 1 ms. The complete outcome-valid population is also retained and tabulated. Effects use 10,000 deterministic paired bootstrap samples over seed blocks and pointwise 95% percentile intervals. [Frozen manifest](../configs/three_adaptation_study.json) · [Calibration table](../configs/three_cost_calibration.txt)

## Results

All 720 jobs were outcome-valid, including all 120 reply-checked companions. Of 600 timed jobs, 593 met the timing gate. The legacy arm completed all 120 attempts across its 100 timed jobs, with 80 B+Tree → educational PGM and 40 reverse transitions. Neither cost-aware arm started a migration or requested cancellation. Each held for 1,600 evaluated windows. The three-way arm scored both alternatives in each window and each score fell below the minimum net benefit. Its aggregate foreground duration was 11.544 s in B+Tree across 100 timed jobs. The binary cost arm spent 11.541 s in B+Tree. Legacy spent approximately 6.080 s in B+Tree and 5.551 s in educational PGM. Residence uses sampled publication upper bounds.

| Workload | Eligible pairs | Cumulative response difference (ms), 95% CI | Fixed-window throughput difference (ops/s), 95% CI |
|---|---:|---:|---:|
| Stable | 19 | +2.20 [−2.05, 8.81] | +2.06 [−3.29, 7.40] |
| Long | 20 | +0.29 [−2.21, 2.45] | −1.95 [−7.42, 3.52] |
| Brief | 20 | +1.71 [−1.87, 6.28] | +0.78 [−5.47, 6.64] |
| Pressure | 19 | +0.65 [−1.25, 3.04] | −2.47 [−31.25, 26.32] |
| Real ranges/reversals | 20 | +0.40 [−2.32, 2.93] | −2.73 [−9.38, 3.91] |

Every primary interval crosses zero. The response p99 intervals also cross zero across the five cells. This evaluation provides no evidence of an advantage from expanding the candidate universe. The two arms made the same backend choices across the tested cases. CPU and working-set estimates are secondary outcomes and their intervals are pointwise. For pressure, three-way minus cost binary was −8.22 ms process CPU [−15.65, −0.82] and +0.016 MiB peak working set [0.013, 0.019]. These resource deltas are measurements of two arms that stayed on the same backend.

Holding with the three-way policy lowered cumulative response relative to legacy in the pressure cell by 17,777 ms [16,118, 19,455], summed over 1,024 requests. Fixed B+Tree and fixed Official Dynamic PGM both had lower cumulative response than the three-way arm there by 3.55 ms [0.94, 5.98] and 3.36 ms [0.66, 5.97], respectively. Fixed Official Dynamic PGM also had lower cumulative response in the stable and brief cells, and fixed B+Tree had lower cumulative response in the brief and real-key cells. Fixed educational PGM performed poorly in the mutation-heavy cells and had lower cumulative response than the three-way arm in the stable cell. The paired, per-job, and summary tables include CPU, memory, foreground p50/p95/p99, convergence and overhead.

In the first stable window, educational PGM showed 1.104 ms of conservative cumulative service savings, 3.442 ms of estimated migration cost, and −2.337 ms net. Official Dynamic PGM showed −0.575 ms savings, 1.159 ms migration cost, and −1.733 ms net. No accepted cost-aware forecasts could be compared with observed migration durations in the held-out study. The legacy migrations had a median total duration of 1.126 ms, with maximum pending and sequence lag both six. Their sampled publication bound places 108 during the offered window and 12 after. Relative to the final successful mutation, 80 completed during writes, 20 after writes, and 20 were in runs without mutations. No retrospective accuracy score was assigned to rejected opportunities.

The six deterministic automatic-start paths use synthetic calibrated tables and controlled timing. The held-out experiment establishes that this calibration selected neither learned family from the tested starting state. The calibration uses fixed-family operation costs and forced edge timings, with a configured persistence horizon and conservative uncertainty. Single-client scheduled workloads, two small dataset sizes, overwrite-based mutation phases and one real key sample limit generalization. Acceptance and forecast accuracy for natural three-way migrations remain unmeasured. Runtime was 178.063 seconds and raw job output was 499,470,784 bytes. [Per-job results](../build/intelligent_adaptation_20261210/three_analysis/per_job.csv) · [Paired effects](../build/intelligent_adaptation_20261210/three_analysis/paired.csv) · [Backend selection](../build/intelligent_adaptation_20261210/three_analysis/backend_selection.csv) · [Decision forecasts](../build/intelligent_adaptation_20261210/three_analysis/decision_costs.csv) · [Migration ledger](../build/intelligent_adaptation_20261210/three_analysis/migration_outcomes.csv)

The full test matrix passed with Official PGM OFF in Release and Debug (26/26 each), and with it ON in Release and Debug (27/27 each). Separate multi-client runs passed 48 controlled and 120 stress schedules through the existing migration wrapper. Across both milestones, the eight recorded experimental batches took 439.092 seconds and produced 1,340,452,053 bytes including manifests, ledgers and checksum inventories. Historical verification matched 57,400 workspace files and both prior backups' 45,935 payload files. [Historical verification](../build/intelligent_adaptation_20261210/after_verification.json)

![Paired cumulative response effects across five workloads](figures/three_adaptation_cumulative_response_ms.svg)

![Paired throughput effects across five workloads](figures/three_adaptation_scheduled_window_ops_s.svg)

## Reproduce

Use GNU C++ 15.2.0 with C++17, Ninja, CMake and Python 3.11 or later. Enable the vendored Official Dynamic PGM adapter. The frozen manifest records the source files, executable and sample hashes. Its checkout base is `cf3630890c5087edf0cbdc2c37cb32d4ccb4e390` with the three-backend changes from this checkpoint. Use a fresh manifest from the committed checkout or a rebuild. The original manifest is the record of the executed binary. Restore the saved USGS sample to `build/real_scalability_20261209/datasets/usgs.keys` before running the planner. [Launch provenance](../build/intelligent_adaptation_20261210/three_final/launch.json)

| Recorded artifact | SHA-256 |
|---|---|
| Final manifest | `4db7ea15924127731c451dd15a6e03026976c29b95d93ea1affa45719e44921c` |
| Research pilot executable | `3f5bba772976768325029efb14c029c044b1f476a8978bcb66b4f0140caa208b` |
| Raw output checksum inventory | `29de9ecdd261329f4b6e99a20beea0087015e1ff58af4367259101075c9c2263` |

```powershell
$r = 'build/adaptation_reproduction'
$b = "$r/release_on"
cmake -S . -B $b -G Ninja -DCMAKE_BUILD_TYPE=Release -DADAPTIVECORE_ENABLE_OFFICIAL_PGM=ON
cmake --build $b --parallel 4 --target AdaptiveCoreResearchPilot
python -B scripts/plan_adaptation_study.py calibration $b "$r/calibration.json" --study three
python -B scripts/run_optional_study.py "$r/calibration.json" $b "$r/calibration"
python -B scripts/plan_adaptation_study.py fit "$r/calibration" "$r/costs.txt"
python -B scripts/plan_adaptation_study.py preflight $b "$r/preflight.json" --study three --table "$r/costs.txt"
python -B scripts/run_optional_study.py "$r/preflight.json" $b "$r/preflight"
python -B scripts/plan_adaptation_study.py final $b "$r/final.json" --study three --table "$r/costs.txt" --confirmation "$r/preflight/ledger.jsonl"
python -B scripts/run_optional_study.py "$r/final.json" $b "$r/final"
python -B scripts/analyze_adaptation_study.py "$r/final" "$r/analysis"
```

Each stage writes a manifest, launch and execution receipts, a JSONL ledger, per-job CSVs and a SHA-256 inventory. The analysis writes validation, decision, residence, stage and paired-effect tables with vector figures. [Controller design](THREE_BACKEND_ADAPTATION.md)
