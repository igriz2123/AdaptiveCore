# Workload drift detection results

## Why the earlier cost controllers held

The prior binary evaluation produced 2,400 candidate scores, of which 1,260 forecast positive conservative foreground savings. The earlier three-way evaluation produced 1,600 scores for each learned backend. Positive savings occurred in 722 educational PGM scores and 80 Official Dynamic PGM scores. All 5,600 scores had insufficient conservative net benefit. Missing scores, replay-pressure and resource-limit rejection did not explain these holds. The uncertainty allowance reduced projected foreground savings, and the migration estimate was charged in full. Under those recorded windows and thresholds, the lowest model-implied horizon to break even was about 23,715 operations in the binary trial and 13,135 for educational PGM in the three-way trial. Official Dynamic PGM's lowest implied horizon was about 175,737 operations. These are retrospective model break-even values, with costs held fixed, and do not establish an optimal horizon or actual benefit. The earlier configured horizon was 4,096. [Binary decisions](../build/intelligent_adaptation_20261210/binary_analysis/decision_costs.csv) · [Three-way decisions](../build/intelligent_adaptation_20261210/three_analysis/decision_costs.csv)

## Design and calibration

The sensitivity sweep replayed three seeds (11000–11002), seven workloads, and three entrance/exit pairs (0.15/0.09, 0.20/0.12, 0.25/0.15) for 63 detector-only jobs. All three avoided alarms on the stable calibration traces. The lowest threshold detected more gradual and skew changes, with one duplicate alarm per gradual trace. It was selected before the independent confirmation and held-out runs. A first 147-job preflight plan reached its conservative byte admission cap with 101 jobs executed. The partial outputs are retained. The confirmation at the revised cap validated all 147 performance jobs and 14 detector replays on seeds 11050–11051.

The frozen evaluation uses 20 seeds 11100–11119, seven workloads and seven arms, with 980 timed runs, 98 reply-checked companions on two prespecified seeds, and 140 independent detector replays. Every arm starts with matched 768-key contents and offers identical scheduled requests in each block. For the sustained cell, a 512-operation write-heavy prefix is followed by 32,768 point lookups. A 32,768-operation horizon models roughly 0.68 seconds of persistent demand at the 48,000 op/s offered rate. That horizon applies to both cost-aware baselines and drift in this cell. All other cells use the earlier 4,096-operation configuration at 8,000 offered ops/s. Both cost estimates and the minimum net benefit remain frozen. [Frozen manifest](../configs/drift_study.json) · [Cost table](../configs/three_cost_calibration.txt)

The peak-working-set guard is 384 MiB, the child watchdog is 12 seconds, and per-job output is limited to 12 MiB. The study reserves a 10-second migration deadline and keeps the 4,096-record backlog cap. The frozen estimate was 694 seconds and 1,220,809,703 raw bytes against the final runner ceiling of 1,400 seconds and 1,184 MiB. All outcome-valid traces stay in the results. Timing sensitivity also uses paired jobs whose dispatch p99 is at most 1 ms. Inference uses 10,000 seed-paired bootstrap replicates and pointwise 95% intervals.

## Detector-only results

| Workload | Fixed hits / false / missed | Drift hits / false / missed | Mean delay, fixed / drift (operations) |
|---|---:|---:|---:|
| Stable | 0 / 0 / 0 | 0 / 0 / 0 | — / — |
| Abrupt | 20 / 0 / 0 | 20 / 0 / 0 | 127 / 127 |
| Gradual | 20 / 0 / 0 | 19 / 21 / 1 | 373 / 511 |
| Brief | 40 / 0 / 0 | 40 / 0 / 0 | 127 / 127 |
| Sustained | 20 / 0 / 0 | 20 / 1 / 0 | 127 / 127 |
| Reversals | 80 / 0 / 0 | 80 / 1 / 0 | 127 / 125 |
| Skew | 0 / 0 / 20 | 20 / 0 / 0 | — / 223 |

Across cells the detector had 199/200 recall (99.5%) and 199/222 precision (89.6%). The fixed rule had 180/200 recall (90%) and 180/180 precision. The detector finds the skew change that the counts-only rule cannot express. On gradual traces it took longer to report the first acceptable alarm, and continued moving features generated additional alarms after reference resets. Features and detector evaluation used about 108–119 ns/op versus 32–35 ns/op for the fixed rule. These small clock-inclusive measurements include key bookkeeping. [Detector summary](../build/drift_demo_20261210/final_detector/detection_summary.csv) · [Paired detector estimates](../build/drift_demo_20261210/final_detector/paired_detection.csv)

Within the 19 gradual traces detected by both rules, the drift detector added a mean 138 operations of delay, with paired 95% interval [115, 162]. Each skew trace had exactly one additional matched hit. In the brief cell the extra feature and detector cost was 81.7 ns/op [78.4, 85.1] in the detector-only replay.

![Paired difference in matched detections](figures/workload_drift_detection_hits.svg)

## Natural cost-selected migrations

In the sustained cell, each cost-aware configuration completed a naturally selected B+Tree → educational PGM migration in all 20 timed runs. The cost-binary and cost-three controllers started after observation 640, and the drift-aware policy started after observation 768. The shared estimate was 3.442 ms. Observed median total migration durations were 0.921 ms for binary, 0.819 ms for three-way, and 0.838 ms for drift-aware. The estimates were conservative for these executions. The change from the earlier all-hold result followed from the longer configured horizon and sustained point-read exposure. The binary and three-way arms both demonstrate that the drift detector was unnecessary for obtaining a positive cost decision in this cell.

All 1,078 planned performance jobs and 140 detector replays passed. Of 980 timed jobs, 975 met the scheduler gate. The legacy arm made 269 timed migration attempts. Each cost-aware arm made 20, all in the sustained cell. There were no accepted natural cancellations in this study, so there is no new cancellation-cost estimate. All 98 exact-reply companions passed. The full Release ON suite passed 27/27 before the drift checkpoint.

| Workload | Eligible pairs | Drift minus cost-three cumulative response (ms), 95% CI | Fixed-window throughput (ops/s), 95% CI |
|---|---:|---:|---:|
| Stable | 18 | −0.65 [−2.79, 1.67] | +0.29 [−4.05, 4.92] |
| Abrupt | 20 | +0.09 [−1.69, 1.98] | +4.69 [1.30, 8.33] |
| Gradual | 20 | +1.27 [−0.36, 2.99] | 0.00 [−2.93, 3.13] |
| Brief | 20 | +0.63 [−1.16, 2.45] | −1.56 [−5.99, 2.61] |
| Sustained | 20 | −20.13 [−64.70, 7.53] | −0.07 [−0.22, 0.00] |
| Reversals | 19 | +6.37 [−1.29, 13.51] | −0.49 [−2.30, 1.15] |
| Skew | 20 | +0.09 [−2.47, 2.84] | −3.39 [−7.55, 0.78] |

No cumulative-response or response-p99 interval separated drift from cost-three. The abrupt throughput interval is positive, a small pointwise effect in a cell where neither cost arm migrated. In the sustained cell, cumulative response differences against fixed B+Tree and fixed Official Dynamic PGM were unresolved. The drift arm had lower cumulative response than fixed educational PGM by 12,113 ms [10,952, 13,510] summed over 33,280 requests. The fixed educational arm also served the initial write-heavy phase using PGM. The study demonstrates a naturally accepted migration, while a performance benefit of natural migration over staying on B+Tree remains unresolved. The single initial family, one cost-positive trace design and one-client workload limit those claims. [Paired results](../build/drift_demo_20261210/final_analysis/paired.csv) · [Migration outcomes](../build/drift_demo_20261210/final_analysis/migration_outcomes.csv) · [Validity](../build/drift_demo_20261210/final_analysis/validity.csv) · [Execution provenance](../build/drift_demo_20261210/final/launch.json)

![Paired cumulative foreground response effects](figures/workload_drift_cumulative_response_ms.svg)

## Reproduce

Use C++17, CMake/Ninja, GNU C++ 15.2, Python 3.11+, and the vendored Official PGM adapter. Build a fresh Release directory with `ADAPTIVECORE_ENABLE_OFFICIAL_PGM=ON`. The recorded trial used base `e309495a91f8f1f0736102d58c0bdfa4d804fa68` plus the benchmark source captured by SHA-256 in the manifest. Generate new manifests against the built checkout.

```powershell
$r = 'build/drift_reproduction'
$b = "$r/release_on"
cmake -S . -B $b -G Ninja -DCMAKE_BUILD_TYPE=Release -DADAPTIVECORE_ENABLE_OFFICIAL_PGM=ON
cmake --build $b --parallel 4 --target AdaptiveCoreResearchPilot
python -B scripts/plan_drift_study.py calibration $b "$r/calibration.json"
python -B scripts/analyze_drift_study.py "$r/calibration.json" $b "$r/calibration"
python -B scripts/plan_drift_study.py preflight $b "$r/preflight.json"
python -B scripts/run_optional_study.py "$r/preflight.json" $b "$r/preflight"
python -B scripts/plan_drift_study.py final $b "$r/final.json" --confirmation "$r/preflight/ledger.jsonl"
python -B scripts/analyze_drift_study.py "$r/final.json" $b "$r/final_detector"
python -B scripts/run_optional_study.py "$r/final.json" $b "$r/final"
python -B scripts/analyze_adaptation_study.py "$r/final" "$r/final_analysis"
```

Each run preserves per-job CSVs, execution and validity ledgers, manifest, and checksum inventory. The timed summary includes latency quantiles, CPU, process memory, backlog and paired comparisons. The detector summary preserves delays, precision, recall, missed and false alarms by trace. [Detector design](WORKLOAD_DRIFT_DETECTION.md)
