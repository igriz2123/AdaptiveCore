# Migration memory and synchronization

The component estimates and the process peak working set measure different things. The working set is the process-wide resident peak reported by Windows. Component estimates represent sampled logical payloads and exclude allocator metadata. They cannot be subtracted from the working set to infer the size of another component.

| Component | Measurement |
|---|---|
| Canonical storage | Sampled map entry objects plus string lengths, excluding map nodes and the allocator |
| Active index | Allocation bytes unavailable |
| Candidate | Logical entry count, allocation bytes unavailable |
| Snapshot | Sampled current logical bytes in the retained vector, excluding spare capacity and transient scratch |
| Copy-on-write preservation | Sampled preserved records and value bytes, tracked separately from the snapshot vector |
| Pending buffer | Estimated retained log bytes minus the detached batch estimate |
| Detached replay | Estimated retained batch bytes, including already-applied records until release |
| Coalescing scratch and backend preparation | Scratch bytes unavailable and retained educational PGM model bytes available when observed |
| Retired generation | Sampled presence, allocation bytes unavailable |
| Controller and observer | Allocation bytes unavailable, included in the process metric |

Canonical, snapshot and mutation records store copies. Model bytes are a diagnostic subset of a backend's structure. Some small strings store their characters inline, so object-plus-length estimates can overcount inline bytes. Report these metrics by component and preserve the original process measurement. A budget checks a calibrated temporary-byte forecast at admission. It does not guarantee a process memory ceiling.

Foreground acquisition measurements split admission-gate and generation data-lock waits. Migration-worker cutover gate wait and reader drain are measured separately. Foreground gate wait may include publication contention. The lock instrumentation does not identify the previous gate holder, so publication-only foreground wait remains unavailable. Worker reader-drain time includes the post-publication listener.

The study keeps the trace length and key count fixed and varies one, two, four and eight clients. In one regime the aggregate offered rate stays at 6,000 operations/s. In the other regime the rate is 6,000 times the client count. The migration is a controlled B+Tree to Official Dynamic PGM attempt at the same trace boundary. Findings apply to this workload and measured synchronization path.

All 16 preflight and 160 held-out jobs passed, and all 160 final jobs published with exact final state and continuous replay. Seeds 13600–13601 were used for preflight and 13625–13644 were held out. The final execution used 62.828 seconds and 49,855,501 job bytes. Two timed trials exceeded the 1 ms dispatch-p99 threshold. The descriptive table below retains all outcome-valid trials and gives the median of 20 per-trial summaries in each cell.

| Aggregate load | Clients | Admission gate p99, µs | Generation lock p99, µs | Response p99, ms | Process peak working set, MiB |
|---|---:|---:|---:|---:|---:|
| Fixed | 1 | 0.20 | 0.10 | 0.599 | 10.932 |
| Fixed | 2 | 17.30 | 33.05 | 0.569 | 10.938 |
| Fixed | 4 | 32.10 | 42.20 | 0.561 | 10.957 |
| Fixed | 8 | 30.70 | 42.20 | 0.544 | 10.971 |
| Growing | 1 | 0.10 | 0.10 | 0.569 | 10.926 |
| Growing | 2 | 18.30 | 32.00 | 0.551 | 10.898 |
| Growing | 4 | 1.00 | 0.10 | 0.084 | 10.971 |
| Growing | 8 | 30.25 | 6.55 | 0.088 | 10.980 |

At fixed load, generation-lock p99 rose between one and four clients. The growing-load cells did not show a monotonic relationship. Each growing-load cell has a different offered interval and dispatch behavior, so differences in response p99 do not identify an index synchronization effect. Median migration-worker cutover gate wait ranged from zero-clock-resolution reads to 100 ns, and median reader drain was 100 ns in every cell. The sampled canonical estimate was 294,912 bytes. All 20 ms sample streams missed nonzero retained snapshot, pending, and detached bytes, so those sampled values cannot establish component peaks. The raw migration summaries additionally retain cumulative snapshot bytes and peak log estimates recorded by the worker. [Frozen manifest](../configs/migration_contention_study.json) · [Per-job measurements](../build/admission_followup/memory_analysis/per_job.csv) · [Summary](../build/admission_followup/memory_analysis/summary.csv)

Use `scripts/study_migration_followups.py memory preflight`, execute, then freeze `memory final` with `--confirmation`. Process the held-out output with `scripts/analyze_migration_followups.py`. To enable split measurements on an individual research pilot invocation, use `--memory-observations true`. Use `--temporary-budget` with the admission controller for a configurable resource check.
