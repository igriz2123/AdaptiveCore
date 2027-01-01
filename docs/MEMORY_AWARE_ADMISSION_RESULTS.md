# Event-driven memory and admission study

The held-out design uses 20 seeds per cell (14025–14044). Matched arms run with profiling disabled, periodic observation, event-driven observation, event observation with tight and roomy budgets, and a fixed source index. Every online arm uses the same replay mode. The six cells cover all six directions, 4,096/16,384/65,536 initial keys, and 1/2/4/8 clients. The large cancellation cell requests cancellation after snapshot completion. The other cells allow publication subject to existing guards. The 16,384-key educational-PGM source cell uses read-only foreground input after pilot watchdogs under write load. Independent calibration used 14000–14001, and the confirming preflight used 14010.

Each budget arm sees a fixed opportunity at the trigger operation and uses the same memory feasibility function as the controller. Its pre-replay log forecast comes from separate calibration. A matched event-profile run without admission supplies the estimated peak for the shadow label. Compare the label with the configured budget and retain false admissions and false rejections. This measures agreement with the logical estimator, and it does not validate process memory limits or natural controller decisions. The budget settings are deliberately separated at 72% and 140% of the calibrated forecast. These tests do not estimate accuracy near the threshold.

The outcome checks require matching traces, exact operation execution and final contents, publication parity, source authority or target authority as appropriate, terminal cleanup, and old-generation reclamation for published attempts. Foreground comparisons report seed-paired pointwise percentile-bootstrap intervals. The all-valid population is preserved. Timing sensitivity includes only pairs whose scheduler dispatch p99 is at most 1 ms in both arms.

## Results

All 720 held-out jobs passed outcome validation. Disabled, periodic, event-driven and roomy-budget arms each published 100 times and cancelled 20 times at the scripted boundary. The tight-budget arm rejected all 120 opportunities. Each frozen plan included the experimental limits and the expected job count. The final estimate was 522 seconds and 245,421,596 job bytes. Actual held-out execution took 317.766 seconds and produced 174,027,768 job bytes.

Periodic sampling missed all nonzero observations in **40/120** matched cases with event-observed snapshot bytes, **14/94** with event-observed pending bytes, and **67/74** with event-observed detached bytes. These are contrasts across matched executions, so exact retention and capture timing can differ between the periodic and event arms.

| Direction and cell | Median simultaneous estimate, MiB | Median incremental peak, MiB | Median terminal release, MiB | Median time above threshold, ms |
|---|---:|---:|---:|---:|
| B+Tree → educational PGM | 1.126 | 0.564 | 0.281 | 241.9 |
| Educational PGM → B+Tree | 4.500 | 2.250 | 1.125 | 9.6 |
| B+Tree → Official Dynamic PGM | 18.010 | 9.010 | 4.500 | 68.5 |
| Official Dynamic PGM → B+Tree, cancellation | 13.552 | 4.552 | 4.500 | 6.3 |
| Educational PGM → Official Dynamic PGM | 1.125 | 0.563 | 0.281 | 7.5 |
| Official Dynamic PGM → educational PGM | 4.613 | 2.363 | 1.125 | 343.5 |

The controlled screen agreed with the matched logical limit on **200/240 cases**. It flagged **80/80** over-budget shadows and allowed **120/160** within-budget shadows. The 40 false rejections include all 20 early-cancellation shadows and all 20 official-to-educational PGM tight-budget shadows. The stage-neutral forecast assumed more overlap than those runs exhibited. Median absolute forecast error by cell was **63,564 to 6,109,160 bytes**. Accuracy is conditional on the spread between tested budget levels, stage of cancellation and configured logical accounting.

Against disabled profiling, the response p99 and throughput intervals included zero in all six eligible comparisons. CPU use increased in the eight-client Official Dynamic PGM → educational PGM cell by **21.09 ms [3.13, 38.28]**, and migration duration increased by **22.68 ms [10.21, 36.20]**. Its process working-set contrast was **−0.142 MiB [−0.261, −0.040]**. These outcomes measure the complete harness, including sampling, dispatch, and the backend itself. They cannot establish the allocation effect of instrumentation alone.

Tight admission reduced response p99 by **0.512 ms [0.271, 0.829]** in the 65,536-key, two-client forward cell, while staying on the educational PGM source increased it by **1,061 ms [1,019, 1,105]** in the 4,096-key write-heavy forward cell on eight eligible pairs. Blocking migration can avoid construction work or retain an expensive foreground backend. The held-out measurements do not support making the new policy the default.

[Per-job data](../build/formal_memory_followup/analysis/per_job.csv) · [Paired comparisons](../build/formal_memory_followup/analysis/paired.csv) · [Shadow labels](../build/formal_memory_followup/analysis/shadow.csv) · [Missed component observations](../build/formal_memory_followup/analysis/periodic_misses.csv)

![Paired foreground response p99](figures/event_memory_response_p99.svg)

![Paired process CPU](figures/event_memory_process_cpu.svg)

## Provenance and resource use

The frozen manifest records base commit `aa50f3808e230f01792b4a3e568579e8bff3735b` and the exact working-source digests. The archived research pilot matches launch SHA-256 `fe276491a0ff1e981e688fb04ea59d0f2284dd1be0cfd690de71fabe56e6634d`. The checked analysis includes a missing-metric handling adjustment made after the run launched. Calibration and all preflight attempts used 132.329 seconds. The full memory campaign, including the held-out run and unsuccessful preflights, used 450.095 seconds and 205,118,852 raw job bytes. The model checks separately used 372.547 seconds and produced 904,794,309 bytes of evidence including the retained incomplete state search. [Launch receipt](../build/formal_memory_followup/final/launch.json) · [Frozen source digests](../build/formal_memory_followup/frozen_memory_sources/file_map.json) · [Analysis provenance](../build/formal_memory_followup/analysis/provenance.json)

Verification matched 140,205 protected local paths and 128,808 entries across six existing backups. Earlier resources and manuscripts remain under their original checksum inventories, with pre-edit copies of the shared documentation retained separately. [Historical verification](../build/formal_memory_followup/historical_verification.json)

The next experiment should calibrate by phase and expected cancellation horizon, then estimate classification near the budget boundary. Before using the screen to manage process memory, measure backend allocator high-water marks independently of the logical profile.

## Final validation

| Build | CTest | Extended multi-client schedules |
|---|---:|---:|
| Release, Official PGM OFF | 27/27 | 8/8 |
| Debug, Official PGM OFF | 27/27 | 8/8 |
| Release, Official PGM ON | 28/28 | 24/24 |
| Debug, Official PGM ON | 28/28 | 24/24 |

The Official-PGM Release build also passed 120/120 stress schedules. Fresh MinGW probes failed to link `-ltsan`, `-lasan`, and `-lubsan`. No sanitizer result is available.

## Reproduction

Build the C++17 research pilot in Release with Official Dynamic PGM enabled. Use GNU C++ 15.2, Ninja and Python 3.11 on Windows. The planner writes the executable digest, checkout base, exact file hashes, calibrated forecasts, per-job options, seeds and limits.

```powershell
$r = 'build/reproduce_event_memory'
$b = "$r/release_on"
cmake -S . -B $b -G Ninja -DCMAKE_BUILD_TYPE=Release -DADAPTIVECORE_ENABLE_OFFICIAL_PGM=ON
cmake --build $b --parallel 4 --target AdaptiveCoreResearchPilot
python -B scripts/study_event_memory.py calibration $b "$r/calibration.json"
python -B scripts/run_optional_study.py "$r/calibration.json" $b "$r/calibration"
python -B scripts/study_event_memory.py preflight $b "$r/preflight.json" --calibration "$r/calibration"
python -B scripts/run_optional_study.py "$r/preflight.json" $b "$r/preflight"
python -B scripts/study_event_memory.py final $b "$r/final.json" --calibration "$r/calibration" --confirmation "$r/preflight/ledger.jsonl"
python -B scripts/run_optional_study.py "$r/final.json" $b "$r/final"
python -B scripts/analyze_event_memory.py "$r/final" "$r/analysis"
```

Copy the saved `memory_log_forecasts.json` alongside the calibration directory for reproduction with the committed table. To fit a new table, run the planner's `fit` mode in a scratch checkout with no existing `configs/event_memory_calibration.txt` and provide the path for `memory_log_forecasts.json`. The historical calibration used an exploratory write mix before the 16K cell was made read-only in preflight. The frozen manifest preserves the calibration forecasts used for the final run. [Accounting and admission design](EVENT_DRIVEN_MEMORY_PROFILING.md)
