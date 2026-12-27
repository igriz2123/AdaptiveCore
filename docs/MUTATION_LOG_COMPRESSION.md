# Sequence-safe mutation-log compression

## Repository and prior-art audit

The confirmed starting commit was `5c317bf4123eabb2c4dc5932c95c321d167e6756`. The migration worker reconstructed a snapshot at a captured boundary, detached contiguous batches from a single pending queue, and ran every queued mutation in order. The existing yield between snapshot chunks was unconditional. Backend construction and preparation had cooperative stop callbacks, and the controllers governed migration admission and reversal. The measured cutover duration covered publication under the admission gate. No mutation coalescer or latency-feedback scheduler was present. The untracked literature audit already identified online reorganization, cross-family conversion, and logged replay as established techniques. [Core](../src/migration/OnlineAdaptiveIndex.cpp) · [Backend callbacks](../src/migration/MigrationBackend.cpp)

- Apache Kafka retains final effects per key and preserves offset or sequence metadata across compaction. Its batch format can preserve metadata with an empty payload. AdaptiveCore retains a final tombstone when a key's terminal state is absence and commits a whole private replay interval after all required effects complete. [Kafka design](https://kafka.apache.org/28/design/design/) · [Kafka message format](https://kafka.apache.org/23/implementation/message-format/)
- InnoDB records changes during online index creation, applies them before publication, and can abort on a temporary log limit. PostgreSQL supports concurrent builds with separate scans and transaction waits. SQL Server supports resumable online operations and low-priority lock waits. These precede the use of bounded online build and replay as techniques. [InnoDB online ADD INDEX](https://dev.mysql.com/worklog/task/?id=5526) · [PostgreSQL CREATE INDEX](https://www.postgresql.org/docs/17/sql-createindex.html) · [SQL Server CREATE INDEX](https://learn.microsoft.com/en-us/sql/t-sql/statements/create-index-transact-sql)
- Adaptive Hybrid Indexes (2022) samples accesses and changes node encoding inside a hybrid index. Morphtree uses a learned inner tree and reconfigurable leaves for different workload mixes. They motivate reconfiguration granularity and workload sensitivity. [Adaptive Hybrid Indexes](https://www-db.informatik.tu-muenchen.de/~anneser/ahi.pdf#page=4) · [Morphtree](https://doi.org/10.1007/s00778-023-00823-y)
- Pang and Wang's RaaS (SIGMOD 2026) offloads page-log replay from a disaggregated storage tier to replay servers. Ren and colleagues' HATS (FAST 2026) co-schedules Cassandra reads and compaction with replica selection and adaptive compaction rate control. Both establish relevant resource-interference mechanisms. [RaaS](https://doi.org/10.1145/3786688) · [HATS](https://www.usenix.org/conference/fast26/presentation/ren)

The local research question is how interval coalescing trades candidate calls, bookkeeping cost, and convergence under the same logical guard in a cancellable handoff across three distinct map implementations. The focused review supports this experimental scope. It leaves priority for the specific combination unresolved.

## Design and invariants

The opt-in flag `--compress-replay true` affects only the detached replay path. An ordered queue preserves foreground results and captures only successful mutations. Upserts carry absolute values. The candidate is private, and neither intermediate candidate states nor backend-specific maintenance effects are exposed as foreground results.

```text
detach a bounded pending prefix under the foreground gate
outside the gate, verify all logical sequence numbers from cursor + 1
remember the final sequence for each key in the prefix
in final-occurrence order, apply only those per-key effects
after all calls complete successfully and the stop check passes:
    advance the applied watermark through the whole interval
    report the logical coverage and physical call counts separately
```

Inductively, the private candidate represents the snapshot followed by every committed replay interval. For a key touched in the next interval, its final absolute upsert or erase determines its terminal contents independently of changes to other keys. An erase can validly find the key absent if the interval first inserted it. Keeping a tombstone also removes a key that was present at the interval start. A truly empty detach performs no work. The current design keeps one physical effect for every key touched, including net-zero insert/erase sequences, so a nonempty interval always retains at least one effect. A failed or cancelled partial application discards the candidate. Subsequent foreground writes stay in the pending queue and are replayed strictly after the detached interval. Preparation, publication parity, lease drain, and cleanup use the existing protocol.

The existing guard limits **logical writes still waiting in the pending queue**, excluding a batch already detached. Total sequence lag includes the unapplied detached interval. The 4,096 limit and the migration deadline are identical across arms. The coalescer adds a temporary map bounded by the detached batch size, with no value copies in that map. Pending or detached log retention does not shrink in this design. Estimated log bytes exclude deque and coalescer allocation overhead. Process working set measures the enclosing process instead. Capture-time coalescing remains a separate design that would require foreground admission and rollback changes. Historical 16K forward overwrite at 40k ops/s reached the original backlog guard before replay in all 20 attempts, so this mode cannot address that specific failure before replay begins. [Historical pressure study](G5_PRESSURE_RESULTS.md)

In compressed mode a replay event reports a committed interval and the number of logical mutations it covered. A bin can therefore contain a step in completed logical work. The migration record separately reports physical backend calls, compressed intervals, the sum of distinct keys per detached batch, and coalescing wall time. Distinct-key counts can repeat a key across batches. Physical calls completed before a failed interval can exceed its committed logical coverage. Cancellation cleanup latency includes time from request to terminal state, including worker exit.
