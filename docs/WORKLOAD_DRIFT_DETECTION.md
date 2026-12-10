# Workload drift detection

The opt-in drift controller uses the same cost estimates, candidate scoring and migration protocol as the three-backend cost-aware controller. Observations contain the completed operation type and its key or range start. The default and earlier cost controllers still process counts only. One observation window contains 64 completions by default. No phase labels, future requests, or ground-truth boundaries enter the online decision.

## Detector

The detector takes the mean of the first three complete windows as a reference. Its input is the four-component operation mix and, when all keys were observed, the fraction of requests whose key repeats a key already present in that window. The latter is (1 - mathrm{distinct}/n). It reacts to concentration spread over several keys, while the maximum single-key frequency can be small. The same key with a different upper range bound still counts as a repeated range start. Rates and latency are excluded from drift features since scheduler overload, observation cost and migration can themselves change timing. The cost model still uses its configured offered rate for replay pressure. The current operation interface combines inserts and updates as puts.

Each feature is smoothed as `recent = recent + 0.5 × (window − recent)`. Distance is the maximum of half the L1 distance in operation mix and the absolute change in repeated-key fraction. A fixed reference allows a gradual change to accumulate. At the 0.15 entrance threshold chosen during calibration, two above-threshold observations confirm change. Values at or below 0.09 clear the excursion. Values between thresholds preserve the pending count. After confirmation the latest raw window becomes the new reference. This makes detection delay and repeated counting dependent on the reference reset rule and the natural variability of window samples.

While warming up or confirming a change, the controller refreshes estimates but resets start preference persistence. Cost scoring still needs independent evidence, positive net benefit above threshold, feasible resources, and a persistent eligible target after detection. Stable favorable workloads can migrate once evidence is sufficient. Migration cancellation follows the existing cost reversal check without the drift startup gate.

## Detection versus benefit

The detector-only replay compares the proposed detector against changes between persistent actionable preferences of the original fixed-window rule. The first actionable recommendation initializes the baseline. Ambiguous recommendations reset the persistence count. Seeded workload boundaries are matched to the earliest unmatched later alarm before the next boundary and within 512 operations inclusive. Ramp onset is the gradual ground truth, so alarms later in the ramp can count as a false alarm and an onset miss simultaneously under this scoring rule. Each key-selector switch counts as one change even though the mix stays fixed. Per-operation timing includes workload feature collection and the detector computation with clock overhead.

The detector-only and end-to-end evaluation share generated requests but use separate program modes. The detector-only program processes observations without executing an index. End-to-end performance under scheduled load includes controller decisions, key tracking, logging, and any migration activity. The frozen manifest carries the traces, matching rule, cost model inputs, watchdogs and binary hashes.

[Detector source](../src/adaptive/WorkloadDrift.cpp) · [Online integration](../src/adaptive/OnlineMigrationController.cpp) · [Study planner](../scripts/plan_drift_study.py)
