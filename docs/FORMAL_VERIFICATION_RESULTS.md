# Bounded migration verification results

TLC 2.19 from TLA+ Tools v1.7.4 ran on Temurin 21.0.9 with one worker, fingerprint index 0, a 384 MiB Java heap limit and a per-case watchdog. The final matrix includes four fault-free completed configurations, one larger incomplete search, and four negative controls. JVM occupancy below is the largest reported pre-GC Java heap occupancy where a compatible GC log entry was emitted. It excludes native and off-heap process memory.

| Configuration | Keys / clients / writes / attempts | Generated | Distinct | Completed depth | Wall time |
|---|---:|---:|---:|---:|---:|
| Small | 1 / 1 / 2 / 1 | 8,557 | 2,723 | 15 | 2.06 s |
| Restart | 2 / 1 / 3 / 2 | 951,152 | 283,935 | 27 | 64.28 s |
| Two clients, reduced writes | 2 / 2 / 2 / 2 | 393,688 | 88,113 | 26 | 26.22 s |
| No cancellation | 2 / 2 / 3 / 1 | 650,732 | 150,261 | 20 | 30.83 s |
| Two clients, larger | 2 / 2 / 4 / 2 | ≥4,663,552 | ≥1,241,917 | Incomplete | 240.11 s |

The four completed searches exhausted their queues and passed the eleven safety invariants and their configured temporal properties. The larger search was stopped by the watchdog. Its last recorded progress was at breadth-first level 13, with 405,789 states still queued. Its partial exploration does not establish the checked properties. The largest pre-GC heap occupancy observed across the matrix was 378 MiB in that run. [Final receipts](../build/formal_memory_followup/formal_final/results.json) · [Reduced configuration](../build/formal_memory_followup/formal_reduced/results.json)

| Deliberate defect | Detected invariant | Witness length in states | Witness |
|---|---|---:|---|
| Publish before target readiness | `PublicationProof` | 6 | Worker publishes immediately after construction without preparation. |
| Advance the watermark without applying a mutation | `CandidateValues` | 8 | Ordered replay drops a logical effect while consuming its sequence. |
| Ignore outstanding readers at reclaim | `LeaseSafety` | 9 | Reader retains a lease to the generation the worker discards. |
| Let cancellation restore the source after publication | `CancellationSafe` | 8 | Cancellation reaches a published attempt and changes authority. |

The additional C++ regression composes a failed delete, a Ready-boundary delete/reinsert compressed into one physical call, publication, a late cancellation attempt, and an old-generation lease. It passed the focused Release test. The faults above were injected into the model. They are not observed implementation defects.

## Reproduce

Use Python 3.11 and a Java 11 or newer runtime. For the recorded run the TLA+ tools JAR SHA-256 was `936a262061c914694dfd669a543be24573c45d5aa0ff20a8b96b23d01e050e88`. [Official TLA+ Tools release](https://github.com/tlaplus/tlaplus/releases/tag/v1.7.4)

```powershell
python -B scripts/check_adaptive_migration.py --java java --jar <path-to-tla2tools.jar> --output build/formal_reproduction --timeout 240 --case small --case restart --case two_clients_reduced --case no_cancellation --case early-publish --case skip-replay --case early-reclaim --case late-cancel
```

The command without `--case` also attempts the larger configuration and returns a failure status when it hits the watchdog. The raw TLC logs preserve the witness actions, state values, and partial progress. See the [model-to-code map and fairness assumptions](FORMAL_MIGRATION_VERIFICATION.md).
