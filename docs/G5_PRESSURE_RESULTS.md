## Research interpretation and reproducibility

### Main findings

- At 16,384 keys and 10k offered ops/s, all 20 forward overwrite attempts published after writes ceased. At 40k, all 20 stopped at the guard before replay. The during-load endpoint was zero at both rates, so its paired primary test cannot distinguish their different terminal outcomes.
- At 16,384 keys, all 60 reverse attempts published during load across the three matched configurations. At 65,536 keys, all 20 reverse attempts at 40k published during load and all 20 at 80k hit the guard before applying a mutation. Of those 20 guard cases, 17 had no recorded catch-up interval. Three had entered catch-up without applying a mutation.
- All 20 forward delete-heavy attempts at 20k hit the guard after replay progress. The median was 57,721 applied mutations. The trajectory shows repeated catch-up and renewed accumulation after construction.
- At forward 10k, the median observed post-write parity-to-Ready lower bound was 145.467 ms across 20 attempts. The first sampled post-write parity state and the Ready hook bound an elapsed interval, which includes target preparation and possible scheduler delay.

### G5 and O3

The frozen historical study established finite-load convergence across three mixes. It retained 240 G5 outcomes, including 120 attempts with insufficient trajectory coverage. The controlled cancellation study and the matched five-baseline study independently address workload reversal, correctness and the cost of adaptation. Together with the pressure study, these cover the approved First Review experiments for variation in mutation pressure, both directions, cancellation, and online versus synchronous rebuild. Preserve the outcome denominators and experimental scopes of each study.

The pressure study characterizes convergence and guard-limited behavior at the tested rates. A candidate can exhaust the pending log during construction before it has applied any mutations. A failure after replay progress can reflect a long preparation interval, bursty replay and queue growth together. The guard protects foreground progress. It defines a finite outcome in this implementation and configuration.

Fixed-PGM seed 9134 at 16,384 keys and 10k ops/s finished 6.6 microseconds before the nominal four-second window ended. Its last recorded bin was partial and contained the final 12 completions. The offline analysis counts those events within the common four-second denominator. Active replay-rate estimates still use complete 1 ms bins. This accounting retains the valid run and leaves the frozen execution and outcome rules intact.

Observed successful mutations and replay applications use common intervals, including cases where replay is intermittent. Rates conditioned on positive-lag replay bins describe selected bursts. The study leaves intrinsic continuously supplied replay service capacity, a general reverse threshold, and behavior outside the finite horizons unmeasured. Logical sequence parity and target readiness are separate. The historical high-rate new-insert observation remains a 168.682 ms median lower bound for that study's post-write parity-to-Ready interval.

Both migration directions have matched evidence at common initial sizes and workloads. The 65,536-key pair is reverse-only. Its rate contrast controls size, mix and offered duration, and its absolute timing should be interpreted separately from the 16,384-key comparison. Educational PGM, target-specific preparation, the original B+Tree construction strategy, and source-side request costs determine these results. No universal index-family or throughput advantage follows.

The approved O3 comparison is covered by the 240-job evaluation and its separate same-trigger control, with this study adding matched fixed-source pressure measurements. Correctness is evidenced by timed final-state and sequence checks and separate oracle tests. The scheduled pressure workloads contain only writes, so they add no read-reply sample under pressure. No additional experiment category from slides 19–21 is required to report these scoped results. A workload-independent capacity threshold and timed read-reply validation during sustained overload remain unsupported claims. Reverse-direction natural cancellation cost and official Dynamic PGM performance remain separate questions.

### Reproduction

Use the [frozen launch protocol](G5_PRESSURE_STUDY.md) and source checkpoint `b760d1f846f45a667c0c285ec51c148d7fbfd7eb` for benchmark execution. The analysis commands read existing raw data only. Use a different output directory for a fresh analysis. NumPy, ReportLab and the Python standard library are sufficient.

```powershell
python scripts/analyze_g5_pressure.py --raw build/g5_eval/full --output build/g5_eval/analysis
python scripts/plot_g5_pressure.py build/g5_eval/analysis
python scripts/package_g5_pressure.py build/g5_eval/analysis --runtime build/g5_eval/full_runtime.json --interpretation docs/G5_PRESSURE_RESULTS.md
python tests/G5PressureAnalysisTests.py
```

The isolated analysis archive contains the complete counts, paired differences, intervals, figures and validity records. The raw and output checksum indexes record provenance. The committed tools and this interpretation preserve the analysis path without adding raw results to Git.
