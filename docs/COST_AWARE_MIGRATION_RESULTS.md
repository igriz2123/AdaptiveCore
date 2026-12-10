# Cost-aware binary migration results

The binary cost-aware experiment compares the counts-only online controller, optional cost controller, fixed B+Tree and fixed educational PGM. Online arms start in B+Tree. The five matched cells cover stable reads, a long read shift, a brief read shift, repeated reversals and hot mutation pressure. Each run offers 1,536 requests through one scheduled client. The 768-key cells use 8,000 ops/s and the 2,048-key pressure cell uses 16,000 ops/s. Trace fingerprints, planned times, initial logical contents and operation identities match among arms within a seed.

Fitting used 48 isolated calibration jobs with seeds 10400–10402. The first 60-job screen exposed a harness-validation bug on runs with multiple migrations: it compared the final family to the first attempt. Retained output showed exact state and consistent mutation/version checks, and the harness was corrected to check the entire transition chain in order. There was no migration-core defect. A shorter 1,536-request design fit the output budget without removing any of the five workload shapes. All 60 confirmation jobs using seeds 10450 and 10451 passed. The final frozen plan specifies 480 jobs on 20 independent seeds 10500–10519, including 80 reply-checked companions on four prespecified seeds. Calibration and confirmation seeds are excluded from final effect estimates.

The final estimate was 225 seconds and 686,164,159 job bytes. The campaign cap was 850 seconds and 720 MiB, with a 12-second child watchdog, 384 MiB monitored peak working set, and the unmodified 30-second, 4,096-record core guards. The effective child time limit is stricter than the core deadline. Validity requires exact state and one execution per request, mutation sequence integrity, and applicable migration parity, authority, and reclamation. Matched timing inference gates both runs on dispatch p99 ≤1 ms. All outcome-valid jobs remain in the full analysis. Effects use 10,000 deterministic bootstrap samples over seed-paired differences and pointwise 95% percentile intervals.

## Evidence

All 480 final jobs passed, including all 80 checked companions. Among timed runs the default controller completed 240 migrations and the cost policy started none. No timed arm cancelled a migration. The separate deterministic test confirms that the cost policy can initiate under sufficient benefit, cancel before publication on reversal, keep source state, honor cooldown and restart. Each cost-aware trace logged 24 decision windows. A stable-read example forecast roughly 0.434 ms of foreground service savings against 2.412 ms of migration cost, so the net forecast was negative. This study exercises an empirically conservative model, with B+Tree as the initial family.

| Workload | Legacy attempts | Cost attempts | Paired cumulative response difference (ms), 95% CI | Paired throughput difference (ops/s), 95% CI |
|---|---:|---:|---:|---:|
| Stable | 20 | 0 | −0.24 [−1.63, 1.03] | +1.30 [−2.34, 4.95] |
| Long shift | 20 | 0 | +2.26 [0.25, 4.16] | −2.34 [−6.77, 2.08] |
| Brief shift | 40 | 0 | −30.65 [−33.85, −27.54] | −1.04 [−5.99, 4.17] |
| Reversals | 120 | 0 | −91.26 [−94.63, −87.74] | +0.55 [−3.29, 4.11] |
| Mutation pressure | 40 | 0 | −16,400.30 [−18,072.23, −14,757.53] | +4.17 [−10.94, 19.28] |

Effects subtract the legacy controller and use 20 pairs per cell except reversals (19). The mutation-pressure effect is the sum of response times across 1,536 requests per run; the corresponding response p99 difference is −39.68 ms [−41.98, −37.37]. No fixed-window throughput interval separates the controllers. Fixed B+Tree also stays put and provides a critical baseline for interpreting these effects. CPU, process working set, per-operation latency, migration stage and rejection telemetry are in the paired and per-job tables. These results show when holding beat the counts-only policy in this design. They do not demonstrate a naturally successful cost-selected migration, a benefit over the best fixed backend, or a retrospective optimal decision classifier. No retrospective decision-accuracy label was assigned.

Final execution used 151.969 seconds and 490,508,591 job bytes. Targeted tests passed 5/5 Release and 3/3 Debug with Official PGM OFF. The benchmark source change is confined to policy selection and evidence tooling. Historical migration results keep their original source and executable provenance.

[Paired effects](../build/intelligent_adaptation_20261210/binary_analysis/paired.csv) · [Cumulative response figure](../build/intelligent_adaptation_20261210/binary_analysis/cumulative_response_ms.svg) · [Throughput figure](../build/intelligent_adaptation_20261210/binary_analysis/scheduled_window_ops_s.svg) · [Decisions](../build/intelligent_adaptation_20261210/binary_analysis/decision_costs.csv) · [Validity](../build/intelligent_adaptation_20261210/binary_analysis/validity.csv)

## Reproduce

The recorded experiment starts from base `8163e111d2a72709705da7b709b7fdf245e17778` with exact benchmark source and executable hashes in the manifest. Configure a fresh Release Ninja directory with `ADAPTIVECORE_ENABLE_OFFICIAL_PGM=OFF` and build `AdaptiveCoreResearchPilot`. Use the committed calibration table or fit fresh from independent calibration runs:

```powershell
$r = 'build/intelligent_adaptation_20261210'
$b = "$r/binary_release_off"
python -B scripts/plan_adaptation_study.py calibration $b "$r/new_cal.json"
python -B scripts/run_optional_study.py "$r/new_cal.json" $b "$r/new_cal"
python -B scripts/plan_adaptation_study.py readonly $b "$r/new_ro.json"
python -B scripts/run_optional_study.py "$r/new_ro.json" $b "$r/new_ro"
python -B scripts/plan_adaptation_study.py fit "$r/new_cal" "$r/new_costs.txt" --supplemental "$r/new_ro"
python -B scripts/plan_adaptation_study.py preflight $b "$r/new_preflight.json" --table "$r/new_costs.txt"
python -B scripts/run_optional_study.py "$r/new_preflight.json" $b "$r/new_preflight"
python -B scripts/plan_adaptation_study.py final $b "$r/new_final.json" --table "$r/new_costs.txt" --confirmation "$r/new_preflight/ledger.jsonl"
python -B scripts/run_optional_study.py "$r/new_final.json" $b "$r/new_final"
python -B scripts/analyze_adaptation_study.py "$r/new_final" "$r/new_analysis"
```

[Controller and model](COST_AWARE_MIGRATION_CONTROLLER.md) · [Manifest](../configs/binary_adaptation_study.json) · [Failed screen](../build/intelligent_adaptation_20261210/binary_preflight/ledger.jsonl) · [Confirmation](../build/intelligent_adaptation_20261210/binary_confirmation/ledger.jsonl)
