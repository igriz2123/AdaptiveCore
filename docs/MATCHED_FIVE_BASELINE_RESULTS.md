# AdaptiveCore matched five-baseline results

The frozen follow-up reproduced safe controller-driven cancellation in **20 of 20 scheduled enabled runs**. It did **not resolve a foreground-performance benefit from cancellation** against the matched disabled arm at this load. The enabled overall system had substantially lower whole-trace response p99 than fixed educational PGM and historical synchronous `AdaptiveIndex`. It was close to fixed B+Tree and online without cancellation.

## Design and validity

The Release build used Ninja, GNU 15.2.0, and `ADAPTIVECORE_ENABLE_OFFICIAL_PGM=OFF` at source commit `06d6db700ada47111b5f8aacafc542454ffadb4d`. The on-disk manifest SHA-256 was `85720ced1d748ebc5e3308b52a2df0fb225fc05957b9b69b9b4d6407f9e4573a`. Fresh child processes ran serially on one Windows host. Seeds 9020–9039 each supplied a matched workload across all five timed arms, five checked arms, and two same-trigger controls. Seeds 9000 and 9001 were calibration only. The [protocol](MATCHED_FIVE_BASELINE_FOLLOWUP.md) records the exact launch commands.

| Tier | Planned | Completed | Outcome valid | Metric coverage valid |
|---|---:|---:|---:|---:|
| Scheduled performance | 100 | 100 | 100 | 99 |
| Checked companion | 100 | 100 | 100 | 100 |
| Same-trigger control | 40 | 40 | 40 | 40 |
| **Total** | **240** | **240** | **240** | **239** |

All 20 seed blocks shared a trace fingerprint across arms and tiers. The fingerprint covers initial keys and values, operation IDs and types, keys, values, and phase membership. All scheduled runs reproduced the same 768 arrival timestamps on a 10,000 ops/s schedule and the same `[0, 76.8 ms)` measurement window. All checked runs passed the reply oracle and final-state checks. The timed runner verified exact-once execution and final state from its mutation journal. Online runs passed mutation sequence, publication parity, reclamation, and applicable cleanup checks. There were zero hard-invalid or incomplete jobs.

Fixed-PGM seed 9034 had a dispatch-lateness p99 of **6.3985 ms**, above the frozen 1 ms cutoff. Its outcome is retained. Primary timing contrasts involving fixed PGM have 19 pairs, and all other predeclared contrasts have 20. The all-outcome-valid analysis includes seed 9034. No job was repeated for its outcome.

## Five-baseline performance

Values are means across scheduler-eligible runs. P99 is computed within each run over all 768 operations. Fixed-window throughput counts completions before 76.8 ms. Drain throughput includes foreground completion and join.

| Baseline | n | Response p99 (ms) | Fixed-window ops/s | Drain ops/s |
|---|---:|---:|---:|---:|
| Fixed B+Tree | 20 | 0.580 | 9,976.6 | 9,974.8 |
| Fixed educational PGM | 19 | 41.887 | 9,974.0 | 9,966.6 |
| Historical `AdaptiveIndex` | 20 | 44.846 | 9,725.9 | 9,960.7 |
| Online, cancellation enabled | 20 | 0.590 | 9,979.2 | 9,964.2 |
| Online, cancellation disabled | 20 | 0.579 | 9,979.8 | 9,969.5 |

| Comparator | Pairs | Enabled minus comparator p99 (ms), 95% BCa CI | Holm p | Enabled minus comparator fixed-window ops/s, 95% BCa CI | Holm p |
|---|---:|---:|---:|---:|---:|
| Fixed B+Tree | 20 | +0.010 [−0.011, +0.040] | 1.000 | +2.6 [−9.8, +13.7] | 1.000 |
| Fixed educational PGM | 19 | −41.297 [−41.855, −40.845] | 0.000027 | +6.2 [−4.1, +17.1] | 1.000 |
| Historical `AdaptiveIndex` | 20 | −44.256 [−45.073, −43.654] | 0.000015 | +253.3 [+1.3, +1252.7] | 1.000 |
| Online, cancellation disabled | 20 | +0.011 [−0.020, +0.046] | 1.000 | −0.7 [−9.8, +10.4] | 1.000 |

The two p99 contrasts with fixed PGM and historical adaptation survive Holm correction. The throughput mean difference against historical adaptation is sensitive to seed 9028. Its historical arm completed 383 of 768 requests by the deadline, then drained all requests. The frozen analysis retains the run. The unadjusted BCa interval for the **mean** throughput difference and the adjusted signed-rank test answer different questions. The adjusted tests resolve no fixed-window rate difference. Including all outcome-valid pairs leaves the fixed-PGM p99 difference at −41.297 ms and the fixed-window difference at +5.2 ops/s. This sensitivity analysis agrees with the primary interpretation.

Mean service p99 was 1.684 ms for fixed PGM and 1.782 ms for historical adaptation, using all outcome-valid runs. Their response p99 was much higher, consistent with queueing in the scheduled trace. Across the two online arms, mean service p99 was 6.110 µs enabled and 5.525 µs disabled. Their phase-two response p99 means were 0.577 and 0.571 ms. The downloadable tables retain p50 and p95, the corresponding phase stats, sample counts, IQR, SD, offered rates, scheduler and drain measurements.

## Natural cancellation

| Scheduled outcome | Enabled | Disabled |
|---|---:|---:|
| Migration attempts | 40 | 20 |
| Seeds with a reversal at observation 192 and an unpublished first candidate | 20 | 20 |
| Accepted cancellation requests | 20 | 0 |
| Successful pre-publication cancellations with clean teardown | 20 | 0 |
| Suppression decisions | 0 | 40 |
| First candidates published before reversal | 0 | 0 |
| First candidates published after suppression | 0 | 20 |
| Subsequent attempts and publications | 20 | 0 |
| Safety-guard cancellations | 0 | 0 |

The controller started B+Tree→PGM at operation 128. At 192 it observed an unpublished candidate in CatchingUp and recommended the source. Enabled cancelled and later restarted at operation 384. Disabled suppressed cancellation at 192 and 256, then published its first candidate. The exact 95% binomial interval for the enabled cancellation proportion was **[0.832, 1.000]**, versus **[0, 0.168]** disabled. The exact paired discordance p-value was **1.91 × 10⁻⁶**. The disabled arm's zero applies to controller cancellation under the ablation policy.

The all-seed and conditional enabled-versus-disabled samples coincide because natural cancellation occurred on every enabled seed. Their point estimates coincide, with minor Monte Carlo variation in separately seeded BCa intervals. This sample cannot estimate performance on the subset of workloads where the controller misses the window. The overall timing comparison includes cleanup, discarded work, subsequent starts, and which active index serves the trace.

The median request-to-terminal cleanup time was **0.100 ms** (IQR 0.091–0.115 ms). All discarded candidates reached the 2,048-entry construction checkpoint. Median discarded replay was **20.5 applied mutations** (IQR 20–22). Median transition durations were 6.489 ms before enabled cancellation, 3.432 ms on the enabled restart, and 16.565 ms for the first disabled publication. Median publication durations on completed online attempts were 0.1 and 0.2 µs respectively. These values cover the recorded publication step. Total foreground blocking, worker-stop time, and destruction-only time were unavailable. Stage intervals can overlap.

## CPU and memory

All 20 outcome-valid runs per arm are included in these descriptive means. CPU counters were coarse. Working set is an OS process metric and includes the harness, trace, and allocator overhead.

| Baseline | Whole-call CPU (ms) | Foreground CPU (ms) | Peak working set (MiB) | End private commit (MiB) |
|---|---:|---:|---:|---:|
| Fixed B+Tree | 9.38 | 7.81 | 6.041 | 1.911 |
| Fixed educational PGM | 65.63 | 61.72 | 5.825 | 1.476 |
| Historical `AdaptiveIndex` | 70.31 | 67.19 | 6.193 | 1.729 |
| Online, cancellation enabled | 25.00 | 21.88 | 6.323 | 1.802 |
| Online, cancellation disabled | 30.47 | 30.47 | 6.219 | 1.829 |

Enabled minus disabled mean whole-call CPU was **−5.47 ms**, 95% exploratory BCa **[−15.63, +3.13]**. Peak working set was **+0.104 MiB [0.082, 0.121]**. End private commit showed a different direction. The measurements describe whole-process behavior. Snapshot and replay counts remain separate from OS memory, and neither metric identifies intrinsic index memory or exact migration allocations.

## Separate same-trigger control

All 20 seed pairs used the same B+Tree→educational-PGM target and began after 128 completed operations in the checked, unpaced harness. The historical baseline stays in the main comparison.

| Measurement | Online mean | Forced synchronous mean | Paired online minus forced mean, 95% BCa CI |
|---|---:|---:|---:|
| Migration duration (ms) | 7.241 | 2.134 | +5.107 [4.626, 5.523] |
| Checked foreground p95 (ms) | 0.0013 | 0.0069 | −0.0055 [−0.0060, −0.0051] |
| Checked foreground p99 (ms) | 0.0034 | 2.1117 | −2.108 [−2.153, −2.041] |
| Checked foreground elapsed (ms) | 17.425 | 79.878 | −62.453 [−63.533, −61.338] |

For this control, online migration took longer to finish while the checked foreground saw smaller tails. Foreground elapsed time also includes later operations and time spent serving them in each active family. Checked timing includes harness coordination and must be interpreted within this paired control.

## Approved objectives and limits

- **G4, cancellation under workload reversal.** Supported for the tested natural reversal. The matched ablation establishes that the controller can cancel before publication, preserve correctness, clean up, and restart. It does not resolve a foreground performance benefit relative to suppression at this load.
- **G5, convergence and overhead.** Adds matched foreground, resource and stage-cost evidence at one offered rate. Replay capacity, a sustained-load non-convergence boundary, and reverse convergence behavior remain unresolved by this study. The historical multi-rate findings retain their original scope.
- **O2, bidirectionality and cancellation.** The historical direction sweep supports bidirectional migration and implementation-specific asymmetry. The follow-up adds natural cancellation evidence for the forward direction. Natural reverse-direction reversal cost was not evaluated here.
- **O3, comparative evaluation.** The repeated five-baseline comparison and separate same-trigger pair now cover the approved correctness and performance comparison at this configuration. The remaining research gap is replay capacity and sustained overload. Exact intrinsic memory and formal concurrency guarantees are outside the measured claim.

The study covers one host, one offered rate, one starting size, a synthetic key distribution, one scheduled client, and educational PGM. A short scheduled workload exposes queueing and tails but provides limited throughput and CPU resolution. Treat the findings as properties of this implementation and workload.

## Analysis reproduction

The raw run directory contains the manifest, launch hashes, build cache, child output and ledger. Analysis writes to a separate directory and never launches a benchmark. It checks the executed 240-job plan, all valid run contracts and seed fingerprints. It derives statistics from run-level paired differences, uses 30,000 deterministic resamples per BCa interval, and applies exact sign-permutation signed-rank tests with midranks and zeros removed. Holm covers the eight frozen primary hypotheses. A constant empirical difference gives an unavailable uncertainty interval. Secondary and conditional intervals are exploratory.

```powershell
python scripts/analyze_matched_followup.py --raw build/matched_followup_eval/full --output build/matched_followup_eval/analysis
python scripts/plot_matched_followup.py build/matched_followup_eval/analysis
```

Analysis requires NumPy and figure generation requires ReportLab. Tables, vector figures, script and raw-data hashes, and the analysis output checksum index are in the isolated study results. The tracked report preserves the main conclusions without adding raw artifacts to Git.
