# Stage-aware migration costs

This optional calibration models each directed source–target pair separately. It keeps the online migration protocol and separates workload detection, feasibility, benefit, backend selection and execution. The active controller still decides when to evaluate a workload window. A directional profile supplements the feasibility and benefit estimates only when supplied explicitly and within the calibrated size band.

| Field | Interpretation |
|---|---|
| Snapshot | Wall time to capture the logical snapshot |
| Build | Candidate construction wall time |
| Active replay | Time inside detached replay intervals |
| Catch-up | Wall-clock envelope from build completion through publication |
| Backend preparation | Educational PGM preparation time, with a blank field when this timing is unavailable |
| Publication | Critical-section update time, with admission-gate wait reported separately in raw telemetry |
| Reader drain | Elapsed time including the post-publication hook and waiting for old readers |
| Reclamation | Destruction duration observed by the migration worker |
| Total | Independently observed migration lifecycle time |

Replay, preparation and publication can overlap the catch-up envelope. The benefit score uses the greater of the earlier pressure-sensitive estimate and the calibrated total, without adding those nested measurements again. A feasibility forecast applies the observed successful-mutation rate and its configured burst factor to snapshot plus build and to the catch-up envelope separately. It uses the larger estimate for the temporary log budget. This is an engineering forecast. It may overstate post-build accumulation when replay is progressing, and it can miss bursts outside the recent observation windows.

Six directional profiles use independent confirmation seeds at 768 entries and the evaluation evaluates unseen seeds at the same size and nominal rate. A two-seed median anchors each stage. The runtime model linearly scales across a bounded factor-of-two range around a calibrated size. Only the center of that range is covered by the held-out experiment. An official backend's internal preparation work is uninstrumented and any work performed by its constructor is included in observed construction.

Whole-episode response costs include operations after migration and are reported separately from worker durations. This study evaluates forecast errors on the six controlled edges. It cannot establish a benefit of using the estimates for automatic decisions.

## Held-out results

All 12 calibration jobs (seeds 13500–13501) and all 120 held-out jobs (seeds 13525–13544) published, passed final-state checks, and preserved continuous mutation coverage. Final execution took 53.843 seconds and produced 34,737,845 raw job bytes. The table gives forecast minus observed total time and pointwise 95% percentile-bootstrap intervals. The intervals reflect held-out variation conditional on the fitted table. They omit calibration uncertainty from the two-seed fit.

| Direction | Median absolute error, ms | Mean total error, ms [95% interval] | Median cumulative response, ms |
|---|---:|---:|---:|
| B+Tree → educational PGM | 0.942 | −1.021 [−1.321, −0.766] | 736.3 |
| B+Tree → Official Dynamic PGM | 0.067 | +0.022 [−0.024, +0.071] | 514.7 |
| Educational PGM → B+Tree | 0.185 | −0.238 [−0.395, −0.085] | 551.0 |
| Educational PGM → Official Dynamic PGM | 0.246 | −0.280 [−0.414, −0.159] | 549.8 |
| Official Dynamic PGM → B+Tree | 0.099 | +0.132 [+0.059, +0.207] | 513.2 |
| Official Dynamic PGM → educational PGM | 0.467 | −0.581 [−0.886, −0.293] | 746.4 |

Both directions into educational PGM underpredicted mean total time. No attempt cancelled in this controlled cohort, so the error estimates cover completed transitions. Cumulative response is a whole-episode measure under the observed arrival schedule. The directional table does not isolate migration from different source and target foreground costs. [Frozen plan](../configs/stage_migration_study.json) · [Calibration table](../configs/stage_migration_calibration.txt) · [All stage errors and coverage](../build/admission_followup/stage_errors/heldout_errors.csv) · [Per-job measurements](../build/admission_followup/stages_analysis/per_job.csv)

To reproduce, plan and run `stages preflight`, fit the table with `scripts/stage_cost_profiles.py`, and freeze `stages final` with the confirmation ledger. Run the held-out manifest, then use `scripts/stage_cost_profiles.py <raw> <table> --validate-to <error-output>` and `scripts/analyze_migration_followups.py <raw> <episode-analysis>`. To use forecasts online, pass `--stage-cost-table configs/stage_migration_calibration.txt` to the cost or admission mode alongside its usual service and resource calibration.
