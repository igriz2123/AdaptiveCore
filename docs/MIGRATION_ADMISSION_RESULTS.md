# Migration admission results

The matched study compares the legacy controller, cost-aware three-backend controller, feasibility-aware cost controller, fixed B+Tree, fixed Official Dynamic PGM, and a forced B+Tree → educational PGM shadow. All six arms use the same deterministic starting contents and scheduled operations in each seed block. The five episodes cover low pressure, short shifts, burst arrivals, sustained reads, and construction pressure. The burst schedule offers requests in groups of eight. The sustained cell configures both cost controllers with a horizon consistent with its longer observation period.

Calibration measured all six directed edges at 768 and 16,384 keys on seeds 13100–13102. The 60-job confirmation used seeds 13150–13151. The 600-job held-out manifest uses seeds 13200–13219 with rotating arm order. The runner enforces a 12-second child watchdog, a 384 MiB working-set budget, the 4,096 pending limit and a 4.5-second migration deadline. It preserves guard terminations as outcomes. The frozen final plan estimated 442 seconds and 845,979,078 job bytes. Timing uses matched pairs with dispatch p99 at most 1 ms and retains valid excluded observations in the full population. Intervals are pointwise 95% paired percentile bootstrap estimates. [Frozen manifest](../configs/admission_study.json)

The shadow starts at request 257. Compare its outcome against the same seed's most recent complete admission observation at request 256 for the same edge. It tests classification of a fixed opportunity. A resource-feasible forecast can still be held for benefit or persistence reasons. Unmatched controller decisions and alternate edges lack a shadow label.

## Results

All 600 held-out jobs passed the outcome validator. The forced shadow reached the backlog limit in 20/20 construction-pressure jobs, while the admission screen predicted backlog risk in all 20 matched windows. It passed the resource screen in the other 80 shadow opportunities, all of which published. These are labels for one forced direction and trigger. The existing cost-only arm also held in all construction-pressure jobs, so this experiment did not demonstrate fewer actual guard terminations versus that controller.

The feasibility-aware and cost-only arms each started and completed 20 natural migrations in the sustained episode. Each held in the other four episodes. Legacy completed 120 attempts overall. A completion shows that admission preserved feasible opportunities in the sustained cell. Performance against the fixed indexes is reported as a paired effect, with uncertainty. The final execution took 290.203 seconds and 603,410,465 job bytes. [Outcome counts](../build/admission_followup/analysis/admission_outcomes.csv) · [Shadow comparison](../build/admission_followup/analysis/matched_shadow.csv) · [Paired effects](../build/admission_followup/analysis/paired.csv)

## Reproduce

Build the research pilot with Ninja, C++17, Official Dynamic PGM ON and a Release configuration. Use Python 3.11 or later. Generate fresh manifests for the exact source and executable being run.

```powershell
$r = 'build/reproduce_admission'
$b = "$r/release_on"
cmake -S . -B $b -G Ninja -DCMAKE_BUILD_TYPE=Release -DADAPTIVECORE_ENABLE_OFFICIAL_PGM=ON
cmake --build $b --parallel 4 --target AdaptiveCoreResearchPilot OnlineMigrationControllerTests
python -B scripts/study_feasibility_admission.py calibration $b "$r/calibration.json"
python -B scripts/run_optional_study.py "$r/calibration.json" $b "$r/calibration"
python -B scripts/study_feasibility_admission.py preflight $b "$r/preflight.json"
python -B scripts/run_optional_study.py "$r/preflight.json" $b "$r/preflight"
python -B scripts/study_feasibility_admission.py final $b "$r/final.json" --confirmation "$r/preflight/ledger.jsonl"
python -B scripts/run_optional_study.py "$r/final.json" $b "$r/final"
python -B scripts/analyze_feasibility_admission.py "$r/final" "$r/analysis"
```

The reproduction sequence uses the frozen calibration table. To fit a new table, run `study_feasibility_admission.py fit` with the calibration ledger followed by a fresh output filename, then point the planner at that table before preflight. Earlier protocol and guard evidence remain tied to their original checkpoints.
