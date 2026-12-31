# Selective compression results

The comparison pairs ordinary, always-compressed and selective replay on the same deterministic traces. It includes hot and uniform overwrites, distinct inserts, delete-heavy traffic, and insert/delete/reinsert traffic. Calibration and preflight use seeds 13300–13301. The 300-job frozen study uses seeds 13325–13344 and a rotating arm order. It retains the 4,096 logical pending cap and 4.5-second deadline. The primary metrics are physical replay operations and replay duration. Timed comparisons also report latency, throughput, publication and mutation-log bytes. All valid outcomes are retained and a paired sensitivity comparison uses the 1 ms dispatch-p99 gate. [Frozen plan](../configs/selective_compression_study.json)

All 30 preflight and 300 final jobs passed outcome and sequence coverage checks. All 300 final jobs published. Final execution took 161.016 seconds and produced 375,177,169 raw job bytes. The paired intervals below use 19 or 20 eligible seeds per comparison and are pointwise 95% percentile-bootstrap intervals.

| Workload | Selective minus ordinary active replay, ms | Selective minus always-compressed active replay, ms | Selective minus ordinary physical replay calls |
|---|---:|---:|---:|
| Hot overwrite | +0.048 [−0.005, +0.100] | −0.385 [−0.433, −0.333] | 0 [0, 0] |
| Uniform overwrite | +0.014 [−0.028, +0.055] | −0.340 [−0.392, −0.288] | 0 [0, 0] |
| Distinct insert | +0.000 [−0.002, +0.003] | −0.009 [−0.011, −0.005] | −0.55 [−3.20, +2.20] |
| Delete-heavy | +0.002 [−0.004, +0.007] | −0.008 [−0.016, −0.002] | +0.58 [−3.11, +4.58] |
| Mixed reinsert | −3.532 [−3.742, −3.319] | +0.390 [+0.262, +0.516] | −869 [−892, −845] |

In hot overwrites, always compressing removed about 156 calls per job and still increased replay wall time. Selective replay spent a mean 24.5 µs estimating hot batches and did not coalesce those batches. In the mixed reinsert workload the estimator averaged 27.5 µs and selective coalescing averaged 326.9 µs. Always-compressed replay was faster there. The response p99 intervals included zero against both controls in every cell. Distinct inserts offer no repeated-key saving and are a negative control. Raw physical operations can differ by small amounts between runs because capture ends at publication. The per-job tables retain logical coverage and physical call counts. Construction-time pending risk remains governed by admission and the existing guard. [Paired intervals](../build/admission_followup/selective_analysis_verified/paired.csv) · [Per-job measurements](../build/admission_followup/selective_analysis_verified/per_job.csv) · [Provenance](../build/admission_followup/selective_analysis_verified/provenance.json)

Generate a fresh plan using `python -B scripts/study_migration_followups.py selective preflight <Release-ON-build> <manifest>`. Execute it with `scripts/run_optional_study.py`, then generate the final plan with the preflight ledger supplied as `--confirmation`. Run `scripts/analyze_migration_followups.py <raw> <analysis>` on the resulting output.
