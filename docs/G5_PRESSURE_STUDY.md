# G5 convergence and replay pressure

## Research question and prior evidence

This follow-up asks how successful mutation arrivals affect catch-up, target readiness, publication, foreground service and process resources in each migration direction. It studies finite pressure under explicit safety bounds. Neither a high applied replay rate nor a guard termination estimates intrinsic replay capacity.

The 240 historical G5 outcomes remain valid. There were 122 during-load completions and 118 after quiescence. The 120 fast forward-low and reverse runs remain in outcome counts while their short trajectories are coverage-insufficient. The original fixed-window rate audit measures successful mutation returns and replay applications over common intervals. Its stage audit observed a median 168.682 ms lower bound from post-write zero lag to Ready in 20 high-rate forward new-insert runs. That study supports finite-load effects. It leaves sustained pressure, reverse replay exposure and intrinsic service capacity open.

## Bounded calibration

Only screening and confirmation were executed. Seed 9100 screened candidate workloads and rates. Seed 9101 checked critical cells with the pressure-validation harness. Seeds 9120–9139 are reserved for the final study.

| Screening configuration | Observation |
|---|---|
| 65,536 entries, 20k offered ops/s, 1% reads, large fixed-PGM control | The fixed B+Tree control passed. Fixed PGM hit the 20-second watchdog. Twelve remaining rows in that initial batch were unattempted. |
| 16,384 entries, four seconds, overwrite, 10k and 40k, both directions and matched fixed controls | Forward 10k published after quiescence. Forward 40k hit the backlog guard with zero applies. Reverse published during load at both rates with one replay-event bin each. The 10k reverse screen missed the dispatch-p99 gate. |
| 16,384 entries, four seconds, new-insert and delete-heavy at 20k, both directions | Forward new-insert hit the guard before replay. Forward delete-heavy hit the guard after 16,751 applications. Both reverse cases published during load with one replay-event bin each. |
| 65,536 entries, two seconds, reverse overwrite at 80k and matched fixed PGM | The migration hit the backlog guard at 4,096 pending mutations before replay. The fixed control delivered the offered workload. |
| 8,192 entries, three seconds, 20k with 1% reads, reverse and matched fixed PGM | Fixed PGM achieved about 3,630 ops/s. Online reverse published during load with 155 applications in one replay-event bin and later served with B+Tree. |

The 16 bounded screening jobs completed, separately from the two attempted jobs in the initial batch. The new-insert shape is kept as screening evidence. The final design prioritizes stable-population overwrite and delete-heavy traces to reduce growth confounding. They add larger-state, write-only, multi-rate evidence to the historical two-second study. The 65,536-key reverse pair isolates offered-rate variation at a longer natural construction duration without worker delays. Retain its 80k design cell for guard outcomes.

The confirmation ledger tabulates active-window arrival and applied rates and same-bin positive-lag replay exposure. In the first seed-9101 confirmation, reverse 40k applied 2,477 mutations and had five positive-lag replay bins before publishing during load. Reverse 80k hit the guard before applying a mutation. Forward 10k and forward delete-heavy 20k completed after writes ceased. Rate estimates conditional on replay and positive lag are selected bursts. Their denominator and sample count differ from the all-active window estimates.

The final confirmation passed all eight jobs, including four fixed controls. Rates below count events in the same observed-active 1 ms windows within the offered period. The final rerun validated the persisted global execution-order field. It also showed that the forward delete-heavy cell can end differently on the same seeded trace, so both outcome types must remain in the analysis.

| Online confirmation cell | Outcome | Foreground mutations/s | Replay applies/s | Positive-lag replay bins | Maximum lag |
|---|---|---:|---:|---:|---:|
| Forward 16,384 overwrite, 10k | After quiescence | 10,010 | 9,830 | 83 | 1,759 |
| Forward 16,384 delete-heavy, 20k | Backlog guard after some replay | 20,000 | 18,610 | 725 | 4,096 |
| Reverse 65,536 overwrite, 40k | During load | 40,000 | 39,736 | 4 | 1,977 |
| Reverse 65,536 overwrite, 80k | Backlog guard before replay | 81,036 | 0 | 0 | 4,096 |

## Outcome, coverage and correctness

- The fixed-rate offered interval is independent of publication. The trace continues to its own end and drains. A matched fixed-source control checks schedule delivery and supplies comparison costs. Read-bearing exposures can throttle source mutation returns through PGM model work. Write-only exposures also retain source data-structure and admission costs.
- Captured mutation and applied-replay events are measured in half-open, origin-anchored 1 ms windows. All-active rates use equally sized observed-active offered-period windows. Positive-lag replay rates additionally require replay events and a CatchingUp observation with positive lag in that bin. Observations are ordered by actual read end. Events within a bin do not imply uninterrupted replay or positive lag throughout the bin. Publish the bin coverage and maintain separate observed foreground, captured-source and applied rates.
- Continue to use `CONVERGED_DURING_LOAD`, `CONVERGED_AFTER_QUIESCENCE` and `CONVERGED_DURING_OFFERED_BACKLOG_DRAIN`, based on conservative Ready/publication bounds and mutation sequence evidence. Keep ambiguous boundaries, `BACKLOG_LIMIT_CANCELLED`, `TIMEOUT_CANCELLED`, inferred settlement cancellation and watchdog/invalid cases explicit. Distinguish guard exhaustion before any replay from exhaustion after replay progress. The isolated worker deadline is cooperative. A child watchdog is external and provides no terminal-state proof.
- Report logical parity independently of Ready. Record source and candidate sequences, pending and detached counts, lag, preparation and stage timings. The optional observed gap uses the first zero-lag CatchingUp read after the last successful write and before final Ready. It is a lower bound from an observation. Publication time measures the publication step only.
- Retain all correctness-valid terminal outcomes even when scheduler or trajectory metrics fail. Require the paired fixed control to meet schedule gates for timing contrasts. Summarize full-foreground sampled service and response quantiles, throughput, CPU and OS memory separately from logical migration counts. Exact event counts remain available with stride-32 latency sampling.
- The opt-in pressure check verifies one terminal attempt, exact final state and sequence, target authority and reclamation on publication, or source authority and no remaining pending, detached, logged or preserved mutations after cancellation. The bounded test suite includes oracle reads during migration and deterministic backlog-cancellation restart. Numeric performance traces are write-only and do not include timed oracle work.

## Frozen design and analysis

The [manifest](../configs/g5_pressure_study.json) defines 320 jobs in 20 seed blocks, with 160 manual online attempts and 160 same-source fixed controls. Three matched two-direction cells use 16,384 initial entries for four seconds. Two reverse-only cells use 65,536 entries for two seconds. The primary rate contrasts are the two directions at 16,384 entries (10k vs 40k) and reverse at 65,536 entries (40k vs 80k), with overwrite held constant within each contrast. Summarize outcomes with exact binomial intervals and paired discordance tests, with Holm over the three primary tests. Use seed-paired exploratory BCa intervals for timing, lag and overhead. Full outcome denominators and missing trajectory denominators remain distinct.

The core permits up to 4,096 pending mutations, a six-second migration deadline and two seconds of settlement before explicit cleanup. The launcher caps children at 18 seconds, offered exposure at four seconds and logical growth at the manifest envelope. It stops launching after the 90-minute total budget or if a completed child exceeds the 256 MiB process peak or cumulative 4 GiB raw-output limits. Screening and confirmation sizes project roughly 3 GiB for 320 jobs, with variation from replay and observer events. The memory and disk checks run after each child. They are observed guardrails. Per-trace operation/value limits and the watchdog also bound resource uses between checks. Full-result output belongs in a fresh ignored directory.

## Optional reverse cancellation

A separate bounded natural-controller probe started in PGM and used the existing PointUpdatePointV1 generator with phases 64/128/512 at 20k offered ops/s and seed 9102. At both 2,048 and 16,384 initial keys the controller started reverse migration at observation 192 and cancelled its unpublished Snapshotting candidate at observation 256. The 65,536-key probe hit the 10-second watchdog. No hooks or policy changes were used. A separate bounded candidate follow-up is an enabled/suppressed pair at 2,048 keys on reserved seeds, with achieved mutation and dispatch checks and exact-state validation. These probes establish feasibility at small sizes. Reverse cancellation cost remains unmeasured.

## Reproduction

Run the calibration in a fresh directory. The final line executes the frozen study and is reserved for a separate launch from a clean checkout of the validated commit.

```powershell
cmake -S . -B build/g5_eval/release -G Ninja -DCMAKE_BUILD_TYPE=Release -DADAPTIVECORE_ENABLE_OFFICIAL_PGM=OFF
cmake --build build/g5_eval/release --parallel 4
ctest --test-dir build/g5_eval/release --timeout 120 --output-on-failure
python scripts/g5_pressure.py --manifest configs/g5_pressure_study.json --plan
python scripts/g5_pressure.py --manifest configs/g5_pressure_study.json --build build/g5_eval/release --output build/g5_eval/calibration --calibrate
python scripts/g5_pressure.py --manifest configs/g5_pressure_study.json --build build/g5_eval/release --output build/g5_eval/full --execute
```

The calibration and optional probe are single-seed observations. The final study uses one host, one client, synthetic data, educational PGM and finite exposure. Reverse construction can consume the log before replay begins. That establishes an observed guard-limited configuration while an intrinsic reverse replay-capacity boundary remains unmeasured.
