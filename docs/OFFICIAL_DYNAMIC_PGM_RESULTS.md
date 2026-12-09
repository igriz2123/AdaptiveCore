# Official Dynamic PGM performance evaluation

This study measures whether the earlier educational PGM findings carry over when AdaptiveCore uses the vendored Official Dynamic PGM adapter. It measures one host, one offered rate and one initial size per final workload profile. The migration controller, protocol and six existing migration strategies retain their behavior.

## Design and fairness

All seven arms use the same initial key–value pairs, request trace, scheduled arrivals and seed within each block. The arms are fixed B+Tree, fixed educational PGM, fixed Official Dynamic PGM, and B+Tree ↔ each learned backend. Online arms invoke the same explicit trigger before request 401. The two educational↔official edges have separate correctness evidence from the multi-client milestone and are outside this performance design. Automatic selection stays unchanged.

The final cells use 4,096 dense initial integer keys, 32-byte values, one worker, and 1,600 arrivals at 8,000 ops/s. A fixed 200 ms interval starts at the first offered arrival. Response time starts at the scheduled arrival and includes queueing. Service time starts at execution admission and includes the explicit trigger for the triggering request. Fixed-window throughput counts completions strictly before 200 ms. Drain throughput includes completion of the remaining foreground requests. Time after the offered window may still contain a foreground backlog. [Frozen manifest](../configs/official_dynamic_pgm_study.json)

| Profile | Access selection | Point | Range | Insert | Overwrite | Delete | Missing delete |
|---|---|---:|---:|---:|---:|---:|---:|
| Read-heavy | Uniform in each live pool | 80% | 12.5% | 2% | 3% | 2% | 0.5% |
| Write-heavy | Hot live-key pool | 15% | 5% | 20% | 39% | 20% | 1% |
| Overwrite-heavy | Hot live-key pool | 12% | 5% | 1% | 80% | 1% | 1% |
| Changing | Uniform in each live pool | 35% | 15% | 10% | 29% | 10% | 1% |

The changing profile begins with 400 operations from the read-heavy mix and then uses the row shown. The generator uses exact counts with deterministic shuffle. The hot selector chooses from the first decile of current live slots 90% of the time and from the whole pool otherwise. Slots change when keys are deleted. The study compares dense sequential initial keys with uniform and hot access. It does not include a sequential request stream or real datasets.

| Implementation | Setup and update behavior relevant to this study |
|---|---|
| B+Tree | Order 4. Targets use ordered incremental inserts during construction. |
| Educational PGM | Error bound 32. Candidates use sorted bulk construction and read preparation. Mutations can dirty the model and trigger a rebuild on subsequent read paths. The starting index is primed before foreground timing. |
| Official Dynamic PGM | Pinned upstream revision `c6fcf3d34e55eb0061b01e2f49dfcbdb711f1407`. Upstream template uses epsilon 16, and the adapter uses base 8, default buffer and indexing from level 4. Candidate construction incrementally upserts sorted keys. Upserts use a lookup to maintain live count and can merge levels and build models synchronously. No separate target model preparation or rebuild activity counter is exposed. |

Both learned backends implement insert-or-overwrite and checked successful/missing deletes. The official adapter widens signed int keys to int64, avoiding the upstream reserved maximum key while preserving order and the full int domain. Range output uses the same inclusive ordered contract. Epsilon, model layout, write paths and construction differ. This is a system comparison at the implemented settings. It provides no equally tuned parameter comparison. [Adapter audit](OFFICIAL_PGM_ADAPTER.md)

## Preflight, budget and analysis

The 112-job screen used confirmation seed 9500, four profiles, both 4,096/8k and 2,048/6k settings, and seven timed plus seven checked jobs per cell. All 112 outputs validated, all 32 timed migrations completed, and the 56 timed dispatch checks passed. The initial launcher incorrectly looked up a missing explicit control argument even though the C++ CLI defaulted to manual. Its receipts and original child outputs are retained. The updated validator checked those exact files offline. The first preflight's last output exceeded its 128 MiB target by 458,748 bytes because that launcher checked cumulative output only before launching. The final launcher reserved up to 4 MiB per job before admission. The combined study stayed under its 2 GiB target. [Original preflight ledger](../build/optional_studies_20261209/official_preflight/ledger.jsonl) · [Offline validation](../build/optional_studies_20261209/official_preflight_revalidation/validation.json)

The final manifest freezes 20 seeds 9600–9619 and the trace fingerprint for every seed and profile. Arm order rotates and reverses across seed blocks. All seven arms use timing without the reply oracle on all 20 seeds. A four-seed subset per profile, 9600/9605/9610/9615, repeats all arms with reply checks on the same offered schedule. The subsets add correctness evidence and are excluded from timing estimates. Planned counts are 560 timed and 112 checked jobs. The conservative preflight estimate was 483 seconds and 1,212,088,284 job bytes. Limits were 1,200 seconds, 1,280 MiB and 10 seconds or 4 MiB per job.

Primary timing eligibility requires dispatch p99 ≤1 ms for both arms of a pair. Outcome-valid runs stay in the outcome denominator and in the all-pair sensitivity table. Within-run nearest-rank p50/p95/p99 are paired by seed. Reported effects are paired means with 10,000 bootstrap resamples and 95% percentile intervals. Intervals are pointwise across workload and metric comparisons. The three principal contrasts hold comparison scope fixed across backend versions: fixed official versus fixed educational, forward official versus forward educational, and reverse official versus reverse educational. There is no aggregate benchmark score.

## Results

All **672/672 jobs were outcome-valid**. All 560 timing jobs passed final-state and journal checks. All 112 scheduled checked jobs also passed the point, range and delete reply oracle, including dispatch-outlier jobs. Every one of the 384 attempted migrations completed with exact mutation sequence, publication parity, correct terminal authority and reclamation. There were no cancelled or failed attempts in this explicit-trigger study. Seven timed jobs missed the dispatch gate. Timing inference uses eligible pairs, and the raw data and all-pair tables retain the seven runs. No result was rerun for its outcome. The final serial execution took 339.328 seconds and wrote 812,154,040 job bytes.

### Fixed-index foreground

The following means include all outcome-valid timing jobs. Each profile and arm has 20 seeds. Latency is response p99. Throughput uses the fixed 200 ms window.

| Profile | B+Tree p99 (ms) / ops/s | Educational PGM p99 (ms) / ops/s | Official Dynamic PGM p99 (ms) / ops/s |
|---|---:|---:|---:|
| Read-heavy | 0.556 / 7,990 | 528.017 / 2,136 | 0.551 / 7,994 |
| Write-heavy hot | 0.534 / 7,995 | 1,232.198 / 1,144 | 0.530 / 7,993 |
| Overwrite-heavy hot | 0.528 / 7,991 | 973.464 / 1,403 | 0.521 / 7,992 |
| Changing | 0.836 / 7,994 | 1,692.759 / 2,063 | 0.531 / 7,992 |

Fixed Official Dynamic PGM kept pace with 8,000 offered ops/s at these four cells. The fixed educational index accumulated substantial foreground backlog even in the read-heavy mix, which contains updates. Its mean service p99 was 7.43–7.92 ms across cells. Official Dynamic PGM measured 0.017–0.018 ms, and B+Tree measured 0.013–0.018 ms. Low whole-trace response p99 at this offered rate does not establish a capacity limit. The per-job tables also report p50/p95/p99 by point, range, insert, overwrite, successful delete and missing delete, with separate service and response definitions.

The operation breakdown localizes the fixed-index trade-off. Averaged across these four balanced cells, mean point service p99 was 8.334 ms for educational PGM, 0.0028 ms for official and 0.0037 ms for B+Tree. Range service p99 was 0.0207, 0.0321 and 0.0302 ms, respectively. Overwrite service p99 was 0.0012, 0.0558 and 0.0031 ms, respectively. The educational point tail is consistent with deferred model work, while official upserts can perform merge and model work synchronously. The whole-trace improvement for official coexists with higher observed service tails on some individual operation classes.

### Migration stages and convergence

Values are ranges of the four profile means across all outcome-valid timing runs. All times are ms except publication, shown in µs. A dash denotes unavailable or inapplicable separate preparation.

| Edge | Snapshot | Build | Catch-up wall | Active replay | Target preparation | Publication (µs) | Total | Max pending entries |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| B+Tree → educational PGM | 0.89–0.95 | 9.59–10.21 | 150.37–153.78 | 0.28–3.06 | 150.02–153.26 | 0.3–0.4 | 162.37–165.21 | 9.6–74.3 |
| B+Tree → official | 0.89–0.98 | 1.60–1.80 | 0.02–0.29 | 0.02–0.29 | — | 0.1–0.2 | 3.42–3.60 | 1.5–18.5 |
| Educational PGM → B+Tree | 0.79–0.87 | 1.78–1.86 | 0.004–0.010 | 0.002–0.004 | — | 0.1–0.2 | 7.27–7.72 | 1.1–6.5 |
| Official → B+Tree | 0.83–0.89 | 1.59–1.83 | 0.007–0.015 | 0.002–0.010 | — | 0.1–0.2 | 2.80–3.09 | 1.4–17.4 |

| Timed edge | Published inside offered window | Published while successful writes still completed |
|---|---:|---:|
| B+Tree → educational PGM | 0/80 | 0/80 |
| B+Tree → official | 80/80 | 80/80 |
| Educational PGM → B+Tree | 27/80 | 80/80 |
| Official → B+Tree | 80/80 | 80/80 |

Educational forward migration spent most of its total time in target preparation. Its foreground still served almost all requests within the offered window because it remained on B+Tree during that time. The official target published much sooner. Both official directions completed on a similar millisecond scale, while the educational pair showed a much larger directional gap. Reverse educational migration could publish after the offered window while a backlog of successful foreground writes was still draining. Calling those 53 runs quiescent would be incorrect.

### Resources and uncertainty

Whole-call process CPU across profile means was 14–35 ms fixed B+Tree, 22–27 ms fixed official, and 746–1,925 ms fixed educational PGM. The online arms ranged from 23–35 ms for either official direction, 181–192 ms forward educational, and 215–383 ms reverse educational. Windows CPU counters are coarse for the faster runs. Peak working-set means ranged from 8.78–9.69 MiB for fixed runs and 9.57–10.59 MiB for online runs. The official fixed upstream structure estimate averaged 0.164–0.181 MiB depending on the workload. Process and upstream structure estimates describe different quantities.

| Paired contrast | Read-heavy | Write-heavy hot | Overwrite-heavy hot | Changing |
|---|---:|---:|---:|---:|
| Fixed official − fixed educational response p99 (ms) | −527.47 [−537.33, −517.75] | −1,231.67 [−1,253.02, −1,209.42] | −972.94 [−984.28, −961.78] | −1,692.23 [−1,721.46, −1,664.80] |
| Fixed official − fixed educational fixed-window ops/s | +5,858 [+5,736, +5,981] | +6,849 [+6,768, +6,929] | +6,590 [+6,492, +6,690] | +5,929 [+5,903, +5,952] |
| Forward official − forward educational migration total (ms) | −158.86 [−160.74, −157.09] | −161.78 [−163.04, −160.46] | −161.54 [−162.53, −160.49] | −161.62 [−163.07, −160.20] |
| Reverse official − reverse educational response p99 (ms) | −140.22 [−149.92, −129.87] | −304.41 [−319.24, −288.46] | −255.80 [−293.03, −229.47] | −138.37 [−144.77, −131.61] |
| Reverse official − reverse educational migration total (ms) | −4.44 [−4.70, −4.18] | −4.95 [−5.36, −4.59] | −4.84 [−5.77, −4.25] | −4.36 [−4.55, −4.19] |

Eligible counts were 20 per fixed comparison with educational, 19–20 per forward contrast, and 19 per reverse contrast. Every interval for forward foreground response p99 included zero. Fixed official versus fixed B+Tree response p99 intervals included zero in all four profiles. Read-heavy fixed official minus educational used 720 ms less process CPU on average (95% CI [707, 732] ms less) and 0.058 MiB more peak working set (95% CI [0.042, 0.075] MiB more). The memory result reflects process measurements.

The transferable finding is successful bidirectional publication while foreground operations continue. Some directional asymmetry persists with official, with mean forward-minus-reverse duration differences of +0.36 to +0.80 ms across the eligible cells. The magnitude, dominant stage, and publication timing from educational PGM do not transfer. Neither the observed backend rankings nor the absence of a fixed-window throughput separation between fast arms at this one rate justifies a universal performance claim.

[Paired effects](../build/optional_studies_20261209/official_analysis/paired_effects.csv) · [Outcome table](../build/optional_studies_20261209/official_analysis/outcomes.csv) · [Response figure](../build/optional_studies_20261209/official_analysis/response_p99_ms.svg) · [Throughput figure](../build/optional_studies_20261209/official_analysis/scheduled_window_ops_s.svg) · [Construction figure](../build/optional_studies_20261209/official_analysis/Build_ms.svg) · [Validity ledger](../build/optional_studies_20261209/official_analysis/validity.csv)

### Validation matrix

| Build | Official PGM OFF | Official PGM ON |
|---|---:|---:|
| Release | 26/26 | 27/27 |
| Debug | 26/26 | 27/27 |

The CLI test checks matched trace fingerprints, per-kind reporting and reply checks. In ON builds it also exercises the official fixed arm and both official migration directions. OFF builds check the unavailable-backend diagnostic. The existing MinGW toolchain lacks the sanitizer runtimes documented in the [multi-client validation](MULTI_CLIENT_CONSISTENCY_VALIDATION.md).

## Interpretation and measurement limits

Fixed runs measure the adapter or native index behind the benchmark's mutex. Online runs also include the wrapper's canonical map, generation locks and event instrumentation. A paired fixed-versus-online difference includes wrapper costs and later time on the target. Forward candidates share a B+Tree source. Reverse candidates share a B+Tree target and start on different learned backends, so their foreground latency is strongly affected by the starting backend. A total migration duration includes multiple possibly overlapping stage measurements.

The reported process working set and private commit include the whole benchmark process, allocation behavior and trace storage. Fixed educational PGM model bytes and the official upstream model-byte accessor describe their own implementations. The official structure estimate counts represented level/item/model structures. It excludes dynamically allocated string payload, spare capacity and process overhead. No comparable intrinsic B+Tree or educational total structure measurement is available here. Official model preparation and rebuild-count fields are intentionally empty. Its model work can occur within construction, replay or foreground upserts.

Publication is bounded by the last observed Ready and the first observed published state. Report the relation to both the offered-window endpoint and the last successful foreground mutation. The latter answers whether publication occurred while writes were still completing. These stage timings and captured/applied counts do not establish intrinsic replay capacity. This one-client study adds no sustained-overload, multicore scaling, natural cancellation, or new sanitizer evidence. The existing multi-client results cover bounded correctness schedules with additional clients.

## Reproduction

The build uses GNU C++ 15.2.0 in C++17 mode, CMake/Ninja, Python 3.11.9 and the pinned vendored headers. The final release benchmark was built against a source tree based on `36ca7ef045869badb308cb23f2c7e741bde0481e` with the benchmark changes recorded by content hash in the manifest. The completed performance milestone commits those exact C++ sources. The [launch receipt](../build/optional_studies_20261209/official_final/launch.json) records executable SHA-256 `97789de4968f83ef68741dfedfa66d5d00550697cf49eaf48beec8cf9ec59697` and manifest SHA-256 `c482d68b8d65350b576ed8d6c32c402dc7fdbb11b48f56a23c7dfa01f63b06c6`.

```powershell
$d = 'build/optional_studies_20261209'
$b = "$d/official_release_on"
cmake -S . -B $b -G Ninja -DCMAKE_BUILD_TYPE=Release -DADAPTIVECORE_ENABLE_OFFICIAL_PGM=ON
cmake --build $b --parallel 4 --target AdaptiveCoreResearchPilot
python -B scripts/plan_official_pgm_study.py --scope preflight --exe "$b/AdaptiveCoreResearchPilot.exe" --output "$d/new_preflight_manifest.json"
python -B scripts/run_optional_study.py "$d/new_preflight_manifest.json" $b "$d/new_preflight"
python -B scripts/plan_official_pgm_study.py --scope final --exe "$b/AdaptiveCoreResearchPilot.exe" --confirmation "$d/new_preflight/ledger.jsonl" --output "$d/new_final_manifest.json"
python -B scripts/run_optional_study.py "$d/new_final_manifest.json" $b "$d/new_final"
python -B scripts/analyze_optional_study.py "$d/new_final" "$d/new_analysis"
```

Reproduction generates a new launch manifest for its source checkout and executable, and applies the same confirmation rule. Use the original managed output directories for verifying the reported run. The final raw directory contains the executed manifest, complete job ledger, logs and SHA-256 inventory. The common analyzer writes per-job tables, outcome summaries, pairwise statistics, validity, vector figures, and an analysis provenance and checksum index. [Raw checksums](../build/optional_studies_20261209/official_final/SHA256SUMS.txt) · [Analysis checksums](../build/optional_studies_20261209/official_analysis/SHA256SUMS.txt)
