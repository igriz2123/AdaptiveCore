# Event-driven migration memory accounting

Enable the research pilot with `--event-memory true`. The worker and writer update high-water counters at lifecycle boundaries under the existing admission gate. Foreground writes update tracked canonical bytes using value lengths. The opt-in profile stores a fixed set of counters and the component composition at the same combined peak. It does not allocate a separate record for every write or call an observer under the gate. A completed profile is written to `event_migration_memory.csv`.

| Component | Accounting basis |
|---|---|
| Canonical and active | Canonical map entry objects plus value lengths. The active generation uses the same payload estimate for its independently stored copy. |
| Candidate | Built-entry checkpoints every 64 entries using mean snapshot payload, exact total snapshot payload at build completion, and logical size times mean payload after replay. |
| Snapshot and preserved values | Accumulated copied entry payload and first-write preservation records while retained. A moved entry is counted once. |
| Pending and detached | Mutation object and value lengths. Detachment transfers the estimate between these separate counters. |
| Compression | Key-to-terminal-sequence map value objects at coalescing completion. Map node overhead and the selective estimator’s stack scratch are outside the estimate. |
| Candidate model | Exposed educational-PGM model bytes after build and preparation. Backend preparation scratch and official model allocation peaks are unavailable. |
| Retired | Logical payload estimate at publication, held until reader drain and worker reclamation. |

The simultaneous peak is the largest sum at **one** accounting event. The incremental peak excludes the active and canonical baseline categories and includes the retired generation while it remains live. Threshold time integrates the last observed incremental estimate until the next event. Terminal released bytes capture incremental decreases at reclamation and final cleanup. Snapshot or replay memory released before those terminal events is reflected in its component’s high-water mark and event counts. Physical allocator release, vector capacity, tree nodes, tombstone retention inside backends, allocator caches and process resident memory have different meanings. The Windows process peak working set comes from the existing operating-system measurement and remains a separate column.

The memory feasibility screen is optional. The production controller’s existing feasibility and benefit guards remain in place, with an additional directional forecast when `--event-memory-table` and `--event-memory-budget` are supplied. The screen uses a size-banded calibration of candidate plus snapshot occupancy and adds an estimated mutation log from observed successful mutation rate and the existing burst margin. Missing estimates hold, predictions over budget reject, and retained prior work can defer an otherwise feasible forecast. A separate fixed-trigger harness lends an identical opportunity to the shadow and budget arms. Its log estimate is calibrated offline and does not consult held-out requests. This screen governs admission only. It does not enforce a resident-memory limit or change cutover or cancellation semantics.
