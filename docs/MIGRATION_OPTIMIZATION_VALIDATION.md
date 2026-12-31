# Migration optimization validation

The extended campaign reuses the bounded history checker. It exercises a repeated-key detached batch, cancels after actual compressed replay, checks that the source still answers for the entire map, then restarts toward the target and returns to the original backend. Each schedule includes 136 waves across the three attempts, with hot-key inserts and overwrites, deletes, point queries and range queries. Adaptive scheduling and selective compression are enabled. A dedicated controller test asserts that admission holds while completed-window outcome evidence is missing and permits a feasible switch when that evidence arrives. The existing controlled suite covers publication contention, old-reader lifetimes and readiness checks.

The campaign records requests, replies, timing order, journal changes, mutation sequences and terminal states. Every wave checks legal bounded order and exact state. Failures preserve the current history and a reproducible schedule number. Use `MultiClientMigrationTests --extended <history-path> [schedule-number]` or `--stress` for the existing stress campaign. No checked history is evidence of correctness beyond the tested configurations and schedules.

| Build | CTest | Extended schedules | Extended foreground operations |
|---|---:|---:|---:|
| Release, Official PGM OFF | 27/27 | 8/8 | 4,080 |
| Debug, Official PGM OFF | 27/27 | 8/8 | 4,080 |
| Release, Official PGM ON | 28/28 | 24/24 | 12,240 |
| Debug, Official PGM ON | 28/28 | 24/24 | 12,240 |

The Official-PGM Release stress campaign separately passed 120 schedules, 1,920 waves and 7,552 operations. The revised admission controller and dashboard tests also passed their focused Release-OFF rechecks. The final dashboard admission test passed in both Official-PGM builds and in the Debug-OFF recheck.

## Resource usage and coverage

The five experimental milestones produced 1,420 held-out jobs, plus 178 calibration and confirmation jobs. The aggregate measured experiment time was 776.500 seconds and the recorded job payload was 1,478,847,564 bytes (1.377 GiB). Every recorded run passed the outcome checks. The earlier studies were preserved without rerunning them. Selection remains opt-in. The default scheduler and ordinary detached replay remain available.

The extension runs use the same 4,096 logical pending limit, 4.5-second cooperative migration deadline, 12-second process watchdog and 384 MiB working-set limit as the matched follow-up manifests. Seeds and estimated runtimes are in the manifests. The admission shadow and scheduler overload jobs intentionally retain guard outcomes in their denominators. [Exact ledgers and reproduction](RESEARCH_ARTIFACTS_AND_REPRODUCIBILITY.md#supplementary-migration-optimization-artifacts)

## Sanitizers

Small native probes were compiled with GNU C++ 15.2.0 from MSYS2 MinGW64. Linking failed for ThreadSanitizer, AddressSanitizer and UndefinedBehaviorSanitizer because the installed linker could not find `-ltsan`, `-lasan` or `-lubsan`. WSL enumeration returned access denied and no compatible Clang compiler was found in the searched host toolchain locations. No sanitizer runs were completed. [Local probe logs](../build/admission_followup)

Persistent storage, crash recovery, native 64-bit keys and distributed replication would each require a separate design and validation project.

## Related mechanisms

PostgreSQL documents extra work and waits for concurrent index construction. The InnoDB online DDL log has an explicit size limit. These systems motivate measuring and guarding construction-time overhead in AdaptiveCore. [PostgreSQL concurrent index builds](https://www.postgresql.org/docs/18/sql-createindex.html) · [InnoDB online index log](https://dev.mysql.com/worklog/task/?id=5526)

Kafka log compaction retains the latest keyed value and documents the role of deletion markers. AdaptiveCore's selective policy instead acts on one detached, sequence-ordered batch and preserves coverage of the logical interval through publication. [Kafka log compaction design](https://kafka.apache.org/28/design/design/)

HATS examines interference caused by background storage work and motivates measuring pacing separately from instrumentation. Its workloads and engine differ from the in-memory prototype. [HATS, FAST 2026](https://www.usenix.org/conference/fast26/presentation/ren)

## Consolidated comparisons

Effects below are paired mean differences and pointwise 95% intervals where available. Each row uses the indicated study population and metric definition.

| Measure | Observed comparison | Interpretation |
|---|---|---|
| Admission and backlog guard | Matched shadow screened all 20 guard outcomes and all 80 publications correctly. Both natural cost policies had zero guard terminations. | Useful classification at the studied boundary. Incremental benefit over the cost-only controller is unresolved. |
| Successful migration completion | Admission and cost-only each published 20 sustained shifts. All three replay arms published all 100 trials per arm. The four scheduling arms each published 40 of 60 runs. | No completion gain over the matched controls. |
| Physical replay operations | Mixed reinsert selective minus ordinary −869 [−892, −845] calls. | Fewer physical calls on that workload. |
| Replay duration | Mixed reinsert selective minus ordinary −3.532 [−3.742, −3.319] ms. Selective minus always-compressed +0.390 [+0.262, +0.516] ms. | Conditional benefit. |
| Foreground p99 | Four-client fixed pacing minus observation only +11.008 [+1.209, +21.794] ms. | Pacing regression on eligible pairs. |
| Whole-episode cumulative response | In sustained reads, admission minus cost-only +20.477 [+6.520, +36.495] ms. Versus fixed B+Tree +2.940 [−26.537, +26.771] ms. Versus fixed Official Dynamic PGM +22.593 [+6.731, +40.580] ms. | Screening did not improve this measured episode cost. |
| Fixed-window throughput | Admission minus cost-only 0 [0, 0] operations/s in the sustained case. Four-client fixed pacing minus observation only +3.906 [−1.172, +8.984] operations/s. | Same throughput in the admission contrast and unresolved scheduling effect. |
| Migration duration | Four-client fixed pacing minus observation only +11.445 [+1.592, +22.152] ms. | Slower migration along with higher p99. |
| CPU and process memory | Sustained admission minus cost-only CPU −32.031 [−74.219, +7.031] ms. Peak working set +0.157 [+0.094, +0.221] MiB. | CPU effect unresolved. Measured process peak increased slightly. |
| Correctness | All 1,420 held-out trials passed outcome checks. Replay, scheduler, stage and memory studies also validated explicit replay sequence coverage. | Bounded validation evidence with per-study coverage. |

## Provenance and evidence

Each experiment built against the base commit named in its manifest plus the exact recorded source-file hashes. The following milestone commit records that implementation and its findings. The five preserved executables independently matched the SHA-256 in their respective `launch.json` receipts. Use the historical binaries for offline provenance checks and rebuild from source in a fresh configuration when reproducing.

Historical verification matched 118,247 workspace files and 106,825 payloads across five pre-existing backups. The refreshed artifact inventory archives exact pre-edit copies where shared documentation now also includes supplementary evidence. A content-addressed local source archive matched all 359 listed source-file entries across the five final manifests, including original Windows line endings. [Historical verification](../build/admission_followup/historical_verification.json) · [Exact source map](../build/admission_followup/frozen_sources/file_map.json) · [Executable hashes](../build/admission_followup/executable_verification.json)

| Study | Launch base | Implementation checkpoint |
|---|---|---|
| Admission | `08da541` | `106c918` |
| Selective replay | `106c918` | `3f3be4d` |
| Scheduling | `3f3be4d` | `f037030` |
| Stage-aware costs | `f037030` | `4a3a9a0` |
| Memory and contention | `4a3a9a0` | `8208d00` |

The exploratory fixed-load four-versus-one-client contrast gives +30.89 µs [28.85, 32.79] for admission-gate p99 and +41.80 µs [40.45, 43.16] for generation-lock p99. Peak working set changed by +0.053 MiB [−0.020, +0.126]. Pairing is by trace seed. Neither migration-specific peak allocation nor the foreground wait caused specifically by publication can be estimated from this study. [Exploratory paired evidence](../build/admission_followup/memory_load_contrasts/exploratory_paired.csv)
