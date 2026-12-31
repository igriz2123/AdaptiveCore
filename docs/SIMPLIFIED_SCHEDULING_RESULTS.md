# Simplified migration scheduling results

The independent preflight passed 24 jobs on seeds 13400–13401. The final study used 20 paired seeds per workload and all 240 jobs passed outcome and sequence validation. Each arm published in all 20 four-client runs and all 20 burst-reversal runs. Each arm reached the unchanged 4,096-mutation guard in all 20 construction-pressure runs. Final execution took 117.125 seconds and used 275,684,188 raw job bytes. [Frozen plan](../configs/simplified_scheduling_study.json)

| Four-client contrast | Eligible pairs | Response p99 effect, ms [95% interval] | Migration duration effect, ms [95% interval] |
|---|---:|---:|---:|
| Measurement only minus original | 6 | −0.749 [−1.406, +0.042] | −0.551 [−1.204, +0.279] |
| Fixed budget minus measurement only | 10 | +11.008 [+1.209, +21.794] | +11.445 [+1.592, +22.152] |
| Adaptive minus measurement only | 8 | +23.447 [−2.009, +50.931] | +24.465 [−1.918, +53.339] |

The fixed-budget arm increased four-client response p99 and migration duration on eligible pairs. Adaptive pacing remained uncertain in this small eligible sample. Fixed and adaptive pacing added a mean 6.902 ms and 25.300 ms of measured waiting on their respective paired populations. The service p99 intervals for all three four-client contrasts included zero. The p99 dispatch gate left substantially fewer than 20 usable four-client pairs. The all-valid population is retained as a sensitivity check. The measurement-only contrast provides limited evidence about observation overhead and does not isolate how much the historical regression came from each cost. Keep the scheduler disabled by default. [Paired results](../build/admission_followup/scheduling_analysis/paired.csv) · [Validity](../build/admission_followup/scheduling_analysis/validity.csv) · [Per-job results](../build/admission_followup/scheduling_analysis/per_job.csv)

Use `python -B scripts/study_migration_followups.py scheduling preflight <Release-ON-build> <manifest>` and execute it with `scripts/run_optional_study.py`. Generate the frozen final plan using `scheduling final` and pass the preflight ledger to `--confirmation`. Process the final output with `scripts/analyze_migration_followups.py`.
