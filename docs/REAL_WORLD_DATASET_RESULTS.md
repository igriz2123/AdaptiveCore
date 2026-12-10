# Migration with real-world key distributions

The experiment uses real keys from two bounded public data extracts and synthetic request streams. The measured values are properties of the sampled fields and the tested AdaptiveCore implementations. The experiment makes no claim about production access patterns.

## Data sources and native representation

AdaptiveCore's `Index` accepts signed `int` keys, and the validated Windows build uses 32-bit `int`. B+Tree and educational PGM use that domain directly. Official Dynamic PGM widens it into signed 64-bit keys, so the upstream reserved maximum key remains outside the AdaptiveCore domain. A general unsigned 64-bit input cannot fit this interface without losing information. The [SOSD download script](https://raw.githubusercontent.com/learnedsystems/SOSD/master/scripts/download.sh) lists Wikipedia timestamps as uint64 and the supplied Books variant as 200 million uint32 keys. The OSM cell-ID download uses uint64. The milestone uses small original-source alternatives and leaves full SOSD evaluation for a native-width study.

| Source | Selected numeric field | Lossless conversion |
|---|---|---|
| U.S. Geological Survey US catalog | Event timestamps from Jan 1 through Feb 17, 2024 UTC, magnitude ≥4.5 | Parse integral UTC milliseconds, then subtract the Jan 1 UTC epoch and 2³¹. The original time can be recovered exactly. |
| © OpenStreetMap contributors, Geofabrik Liechtenstein GeoPackage | WGS 84 longitudes from the natural point layer | Multiply the decimal longitude by 10⁷ after verifying an exact round trip to the source binary double. Reversing the scale recovers the original longitude. |

The USGS CSV contained 6,395 rows for the broader 2024 query. The fixed 48-day extraction window fit within the available signed-key span and contained 932 valid timestamps. USGS-produced data are in the U.S. public domain, and the loader verified the selected catalog and record prefixes. The Geofabrik archive passed ZIP CRC and SQLite integrity checks. The GeoPackage layer's snapshot timestamp is 2026-12-09 01:26:50 UTC. The OSM data is available under ODbL, which requires attribution and applies share-alike terms to distributed adapted databases. Neither raw extract nor derived key files are committed. [USGS API](https://earthquake.usgs.gov/fdsnws/event/1/) · [USGS data policy](https://www.usgs.gov/information-policies-and-instructions/copyrights-and-credits) · [Geofabrik extract](https://download.geofabrik.de/europe/liechtenstein/) · [OSM license](https://www.openstreetmap.org/copyright)

## Characterization

We sampled 768 keys uniformly without replacement from each sorted set of distinct values, using Python 3.11 seed `20261209`. Exact duplicates collapse because all compared indexes implement a map. Initial populations, keys, values, range bounds, requests and schedules matched within each seed block. The C++ loader rejects unsorted, duplicate, malformed, wrong-count and out-of-domain inputs. The conversion preserves key ordering and adjacent gaps within the chosen samples and leaves the original spacing intact.

| Population or sample | Rows | Distinct | Duplicate rows | Span | Median gap | p95 gap | Unit gaps |
|---|---:|---:|---:|---:|---:|---:|---:|
| USGS eligible window | 932 | 932 | 0 | 4,142,259,289 | 2,617,083 | 15,081,935 | 0 |
| USGS study sample | 768 | 768 | 0 | 4,140,445,957 | 3,173,888 | 17,619,469 | 0 |
| OSM natural points | 11,989 | 11,591 | 398 | 1,613,270 | 46 | 373 | 201 |
| OSM study sample | 768 | 768 | 0 | 1,325,432 | 684 | 5,597 | 1 |
| Prior dense shape at equal count | 768 | 768 | 0 | 767 | 1 | 1 | 767 |

The datasets have different physical units. The figure normalizes the key span for visual comparison only. Distinct keys in the USGS window show time clustering and large gaps. Sampled OSM longitudes have irregular local concentrations. The earlier dense synthetic initialization has unit gaps throughout. The timed runner exposes learned model memory where supported. Per-key prediction error is not recorded by this experiment, and matching error statistics are unavailable for the official adapter. [Key CDF](../build/real_scalability_20261209/datasets/key_cdf.svg) · [Source and sample SHA-256 values](../build/real_scalability_20261209/datasets/characterization.json)

## Preflight and final design

The seven arms were fixed B+Tree, fixed educational PGM, fixed official, and both directions between B+Tree and each learned backend. A single client executed 768 arrivals at 6,000 ops/s. Online runs triggered explicitly just before operation 193. The [frozen manifest](../configs/real_world_dataset_study.json) pins per-seed fingerprints, inputs, source hashes and executable, and rotates and reverses arm order within matched seed blocks.

| Profile | Point | Range | Overwrite | Request access |
|---|---:|---:|---:|---|
| Point-heavy | 92% | 5% | 3% | Uniform |
| Mixed | 45% | 20% | 35% | Hot |
| Update-heavy | 15% | 5% | 80% | Hot |
| Range-heavy | 20% | 65% | 15% | Uniform |

The hot selector chooses from the first decile of the live key slots 90% of the time. Range endpoints come from adjacent keys in sorted order so differing numeric units do not determine range result count. Range requests at the upper endpoint can return fewer values. Mutations use existing-key overwrites, keeping the sampled distribution stable. The study does not measure generalization to growth or heavy deletion.

Preflight seed 9950 covered all eight dataset/profile cells with seven arms and both oracle modes, for 112 jobs. The final manifest retained seeds 10000–10019 for timing and used checked companions on seeds 10000 and 10010. It planned 1,120 timed and 112 checked jobs. The prelaunch estimate was 380 seconds and 1,007,135,564 job bytes. Guards were 8 seconds and 3 MiB per job, and 1,600 seconds and 1,280 MiB for the final campaign. The dispatch gate is p99 ≤1 ms for both timing arms. Valid outcomes and all-pair sensitivity estimates retain dispatch misses. Effects are seed-paired means over within-run nearest-rank percentiles with 10,000 deterministic bootstrap draws and pointwise 95% intervals.

## Results

All 112 preflight jobs and all 1,232 final jobs were outcome-valid. The checked companions verified point and range replies against the sequential oracle. Every one of the 704 final migrations published with parity and reclaimed its old generation. The 640 timed migrations published before the last successful foreground mutation. Twenty-nine timed jobs exceeded the dispatch gate and remain in the validity ledger and all-pair sensitivity analysis.

| Arm | Response p99 (ms) | Fixed-window ops/s | Migration total (ms) | Process CPU (ms) | Peak working set (MiB) |
|---|---:|---:|---:|---:|---:|
| Fixed B+Tree | 0.525–0.685 | 5,989–5,993 | — | 4.7–14.8 | 5.87–6.36 |
| Fixed educational PGM | 0.567–0.867 | 5,989–5,994 | — | 12.5–37.5 | 5.81–6.32 |
| Fixed official | 0.527–0.721 | 5,987–5,993 | — | 2.3–15.6 | 5.87–6.36 |
| B+Tree → educational PGM | 0.625–0.717 | 5,989–5,994 | 0.763–1.270 | 9.4–31.3 | 6.08–6.53 |
| Educational PGM → B+Tree | 0.606–0.709 | 5,990–5,995 | 0.804–0.956 | 7.8–18.8 | 6.15–6.62 |
| B+Tree → official | 0.561–0.678 | 5,991–5,994 | 0.731–0.869 | 6.3–20.3 | 6.14–6.58 |
| Official → B+Tree | 0.571–0.872 | 5,991–5,994 | 0.788–0.904 | 7.8–17.2 | 6.18–6.69 |

Ranges are minima and maxima of the eight dataset/profile means over all valid timed runs. At the update-heavy setting, official minus educational fixed response p99 was −0.094 ms [−0.107, −0.079] on USGS and −0.039 ms [−0.071, −0.004] on OSM. The corresponding official minus B+Tree intervals crossed zero on both datasets. For forward migration, official minus educational total duration was −0.298 ms [−0.519, −0.120] on USGS (20 pairs) and −0.413 ms [−0.540, −0.284] on OSM (19 pairs). Both reverse intervals crossed zero. These pointwise intervals apply to the tested seeds and configurations.

Bidirectional publication during foreground writes carried over to both distributions and both learned backends. The large educational-PGM queueing and preparation penalties at 4,096 keys in the earlier synthetic study did not carry over in magnitude. Key distribution, initial count, pressure and mutation mix differ, so this comparison cannot identify which factor explains the change. Throughput was close to the offered rate in these cells. There is no capacity or production-trace claim. Process resource measurements are whole-process metrics, and the small CPU differences should be read with the Windows counter resolution in mind.

Preflight used 23.000 seconds and 61,038,519 job bytes. Final execution used 257.641 seconds and 674,430,509 job bytes. The targeted Release suite passed 4/4. [Per-job metrics and stage timings](../build/real_scalability_20261209/real_analysis/per_job.csv) · [Paired effects](../build/real_scalability_20261209/real_analysis/paired_effects.csv) · [Validity](../build/real_scalability_20261209/real_analysis/validity.csv) · [Response figure](../build/real_scalability_20261209/real_analysis/response_p99_ms.svg) · [Throughput figure](../build/real_scalability_20261209/real_analysis/scheduled_window_ops_s.svg) · [Raw checksums](../build/real_scalability_20261209/real_final/SHA256SUMS.txt) · [Analysis checksums](../build/real_scalability_20261209/real_analysis/SHA256SUMS.txt)

## Reproduction

GNU C++ 15.2.0, C++17, CMake/Ninja, Python 3.11 and the vendored official headers were used. The final executable is built on base commit `5dab7a94c43373cc492d0855bc0dc150783299c0` with the benchmark source hashes in the manifest. The tracked result commit contains the exact benchmark changes. [Launch provenance](../build/real_scalability_20261209/real_final/launch.json)

```powershell
$d = 'build/real_scalability_20261209'
$b = "$d/real_release"
cmake -S . -B $b -G Ninja -DCMAKE_BUILD_TYPE=Release -DADAPTIVECORE_ENABLE_OFFICIAL_PGM=ON
cmake --build $b --parallel 4 --target AdaptiveCoreResearchPilot
python -B scripts/plan_real_dataset_study.py preflight $b "$d/datasets" "$d/reproduction_preflight.json"
python -B scripts/run_optional_study.py "$d/reproduction_preflight.json" $b "$d/reproduction_preflight"
python -B scripts/plan_real_dataset_study.py final $b "$d/datasets" "$d/reproduction_final.json" --confirmation "$d/reproduction_preflight/ledger.jsonl"
python -B scripts/run_optional_study.py "$d/reproduction_final.json" $b "$d/reproduction_final"
python -B scripts/analyze_optional_study.py "$d/reproduction_final" "$d/reproduction_analysis"
```

Use the archived source bytes when reproducing the original sample. For a fresh extraction, save the original API result as `usgs.csv` and the GeoPackage ZIP as `liechtenstein.zip`, then run `python -B scripts/prepare_real_keys.py <dataset-directory>`. The Geofabrik latest download can change. Recorded checksums distinguish a fresh dataset snapshot from the evaluated one. The initial flat-path Geofabrik shapefile ZIP returned HTTP 404. The regional GeoPackage URL succeeded. [Exact USGS query](https://earthquake.usgs.gov/fdsnws/event/1/query?format=csv&starttime=2024-01-01&endtime=2025-01-01&minmagnitude=4.5&catalog=us&orderby=time-asc) · [GeoPackage ZIP](https://download.geofabrik.de/europe/liechtenstein/liechtenstein-latest-free.gpkg.zip)
