# Natural PGM-inspired to B+Tree cancellation

The controller cancelled the unpublished reverse candidate in all 20 scheduled enabled runs. All 20 matched suppression runs stayed with the first attempt and published after the reversal. The cancellation arm preserved exact state. The paired data did not resolve a foreground latency or throughput benefit.

## Design and preflight

The [earlier reverse probe](../build/g5_pressure_20261209/reverse_cancellation/ledger.json) used 2,048, 16,384 and 65,536 initial keys at 20,000 offered ops/s. It observed natural cancellation at the first two sizes. The largest probe hit its 10-second watchdog. The new preflight reused the same existing generator, controller and migration code. It introduced no sleeps or cancellation commands. Both arms start in educational PGM. The treatment toggles only controller reversal-cancellation suppression. The controller settings are window 64, persistence 2 and cooldown 2.

All 48 confirmation jobs completed on seeds 9350–9353 at 2,048 keys and 20k or 10k ops/s, and 16,384 keys and 20k ops/s. In each cell, 4/4 enabled runs cancelled, 4/4 matched suppressed runs saw reversal while unpublished and subsequently published, and all timed runs cleared the 1 ms dispatch p99 screen. Each cell also had eight valid checked jobs. All attempts, including the earlier watchdog, are retained. The predefined priority selected 2,048 keys at 20k because it passed and used substantially less runtime than 16,384 keys. [Confirmation ledger](../build/optional_studies_20261209/reverse_preflight/ledger.jsonl)

The [frozen manifest](../configs/reverse_natural_cancellation.json) specifies 20 independent seeds 9400–9419, 40 timed runs and 40 unpaced checked companions. Order alternates within each matched seed and tier. Each block has one client and 704 requests in PointUpdatePointV1 phases 64/128/512. Scheduled arrivals use 50 µs spacing with a common `[0, 35.2 ms)` completion window. Matched fingerprints verified identical initial data, mutations and reads. A dispatch p99 above 1 ms would exclude a pair from primary timing only. All 20 pairs were eligible. Planned estimate was 27 seconds and 29,861,633 job bytes. The limits were 10 seconds per job, 300 seconds per campaign and 128 MiB. Confirmation used 77.562 seconds and 12,513,942 job bytes. The full 80-job execution used 12.485 seconds and 19,965,948 job bytes.

## Outcomes and correctness

| Scheduled outcome | Enabled | Suppressed |
|---|---:|---:|
| Unpublished first candidate at reversal observation 256 | 20/20 | 20/20 |
| Natural cancellation | 20/20 | 0/20 |
| Suppression observed | 0/20 | 20/20 |
| First publication before reversal | 0/20 | 0/20 |
| First publication after reversal | 0/20 | 20/20 |
| Subsequent scheduled attempt or publication | 0/20 | 0/20 |

The controller started reverse migration at observation 192. At reversal, all first attempts were still Snapshotting. All 20 cancelled candidates left the source authoritative with no retained log, preserved values or retired generation, and had no recorded construction checkpoint or applied replay. Median request-to-terminal cleanup was 0.190 ms, range 0.146–0.258 ms. Exact 95% binomial intervals for cancellation are [0.832, 1.000] enabled and [0, 0.168] suppressed. Exact paired discordance p = 1.91 × 10⁻⁶.

The 40 timed runs passed exact-once execution, journal-based exact final state, mutation sequence continuity, applicable terminal cleanup, and publication parity and reclamation. The 40 checked companions passed per-request replies and exact-state validation. Both checked arms recorded two completed migrations per seed and no accepted natural cancellation. The unpaced oracle changed the scheduling exposure. Its correctness evidence covers those realized executions. The timed treatment supplies the cancellation outcome. Immediate restart after cancellation has controlled test evidence elsewhere. Natural restart was unobserved in these scheduled runs. [Multi-client validation](MULTI_CLIENT_CONSISTENCY_VALIDATION.md)

## Foreground and resource effects

Values are means of seed-level measurements. Intervals use 10,000 deterministic resamples of paired seed differences with 95% percentile limits. Response p99 and fixed-window throughput were primary. Resource and additional latency intervals are exploratory and pointwise.

| Metric | Enabled | Suppressed | Enabled minus suppressed, 95% CI |
|---|---:|---:|---:|
| Response p99 (ms) | 51.447 | 51.058 | +0.390 [−0.744, +1.509] |
| Service p99 (ms) | 1.838 | 1.837 | +0.001 [−0.084, +0.073] |
| Fixed-window throughput (ops/s) | 3,823.9 | 3,829.5 | −5.7 [−68.2, +62.5] |
| Drain throughput (ops/s) | 11,458.0 | 11,530.7 | −72.7 [−282.2, +138.5] |
| Whole-call CPU (ms) | 100.00 | 97.66 | +2.34 [−3.13, +7.81] |
| Process peak working set (MiB) | 6.208 | 6.246 | −0.038 [−0.045, −0.031] |

Both arms delivered about 19% of the offered rate inside the common window. Dispatch stayed timely while the foreground accumulated substantial queueing. CPU counters have coarse resolution. Peak working set includes allocator, code, trace and instrumentation, and the small observed difference cannot establish intrinsic memory savings.

The previous forward study at 2,048 keys and 10k used phases 128/128/512, cancelled in CatchingUp after construction and replay, and observed subsequent publication on all enabled runs. It also found the latency and throughput effect unresolved. This reverse cell observed earlier cancellation in Snapshotting and no natural restart after cancellation. The different initial backend, rate, phase lengths, capture stage and service overload prevent attributing a performance difference to direction alone. [Forward study](MATCHED_FIVE_BASELINE_RESULTS.md)

## Provenance and reproduction

The scheduled campaign used GNU 15.2.0 Release/Ninja, optional Official PGM OFF, with experiment source `9e2be78a3dc69961414cdd0b8cbb7ba72bc0cc5f`. The manifest SHA-256 is `c824a2c3b7ec96b640277499b1230f575359d0e844d040bca504b5a9003e3f1b`. Executable and launcher hashes are in the [launch record](../build/optional_studies_20261209/reverse_final/launch.json). The two targeted CTest runs both passed 6/6. No migration implementation or controller code changed.

```powershell
$d = 'build/optional_studies_20261209'
$source = '9e2be78a3dc69961414cdd0b8cbb7ba72bc0cc5f'
python -B scripts/plan_reverse_cancellation.py --scope preflight --source $source --output "$d/reverse_preflight_manifest.json"
python -B scripts/run_optional_study.py "$d/reverse_preflight_manifest.json" <Release-OFF-build-dir> "$d/reverse_preflight"
python -B scripts/plan_reverse_cancellation.py --scope final --source $source --confirmation "$d/reverse_preflight/ledger.jsonl" --output "$d/new_reverse_final_manifest.json"
python -B scripts/run_optional_study.py "$d/new_reverse_final_manifest.json" <Release-OFF-build-dir> "$d/new_reverse_final"
python -B scripts/analyze_optional_study.py "$d/new_reverse_final" "$d/new_reverse_analysis"
```

Build the two existing experiment executables from the recorded source. The runner checks HEAD against the manifest, so run it from the source checkout, with the three Python scripts copied into its scripts directory. Output paths must be fresh. The [raw checksum inventory](../build/optional_studies_20261209/reverse_final/SHA256SUMS.txt), [validity ledger](../build/optional_studies_20261209/reverse_analysis_final/validity.csv), [paired effects](../build/optional_studies_20261209/reverse_analysis_final/paired_effects.csv), [response figure](../build/optional_studies_20261209/reverse_analysis_final/response_p99_ms.svg), [throughput figure](../build/optional_studies_20261209/reverse_analysis_final/scheduled_window_ops_s.svg) and [analysis checksums](../build/optional_studies_20261209/reverse_analysis_final/SHA256SUMS.txt) document the completed run.
