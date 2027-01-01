# AdaptiveCore migration protocol model

The TLA+ state machine follows `OnlineAdaptiveIndex`. A finite journal provides an independent logical reference. The model represents values as `1` and `2`, with `0` denoting an absent key. Generations are unique identities rather than backend names. Each migration uses the same protocol for any supported source–target direction. B+Tree structure, learned models, allocator behavior, and C++ synchronization are outside the abstraction.

| Formal action | C++ correspondence | Existing or new regression coverage |
|---|---|---|
| `Start`, `Mutate`, `CopyKey`, `Seal` | `start_migration`, `insert_sequenced`, `erase_sequenced`, `preserve_snapshot_value`, bounded snapshot scan in `run_migration` | `test_snapshot_preserves_unscanned_values`, `test_mutations_during_candidate_construction` |
| `Construct`, `Detach`, `ApplyOne` | Backend `load_sorted_snapshot`, gate-protected detachment, ordinary mutation application and applied watermark | `test_bidirectional_replay`, `test_mutations_during_detached_replay` |
| `ApplyTerminal`, `CoverBatch` | Last-effect replay per key, then commit the entire contiguous batch interval | `test_compressed_replay`, `test_selective_replay` |
| `Prepare`, `Retry`, `Publish` | Backend readiness, recheck pending queue and sequence under `gate_`, move `active_` | `test_ready_boundary_writes`, `test_deterministic_cutover_write_order` |
| `Cancel`, `Clean`, repeated `Start` | `cancel_migration`, worker stop checks, candidate destruction and `finish` | `test_cancellation_at_each_stage`, `test_partial_cancellation_and_restart` |
| `Acquire`, `Read`, `Release`, `Reclaim` | `ReadLease`, generation data lock, reader counter and ownership drain, release of the retired generation | `test_old_reader_lifetime`, `test_failed_delete_and_late_cancel_with_retired_lease` |

| Invariant | Checked contract |
|---|---|
| `TypeOK`, `Authority` | The unique live active generation has the expected authority before and after publication. |
| `ActiveValues`, `SnapshotValues` | Active and captured values match the reference journal at the relevant boundary. Successful deletes change the logical map. A delete of an absent key is a stutter. |
| `Contiguous`, `CandidateValues` | Every post-snapshot mutation is either logically covered or belongs to a contiguous outstanding interval. During partially applied compression the private candidate reflects only the terminal effects already executed. |
| `PublicationProof`, `CancellationSafe` | Publication requires Ready and parity. Cancellation before publication preserves the source. A losing cancellation leaves publication intact. |
| `LeaseSafety`, `ReadContract`, `IdleClean` | A generation remains live while a reader holds it. Its content is current when still active and frozen at publication once retired. Terminal cleanup discards temporary state. |

A read checks the entire map represented by its generation. This subsumes the modeled result of point and ordered range projections. Callers of foreground `find` and `range` acquire a lease for one request. A manually held lease can span publication and retains the old-generation view. A lease is not a snapshot at acquisition and model reads can observe later writes to the same still-active generation. Mutations are atomic under the writer admission gate in the abstraction. Client identity affects read leases, while competing writers are represented by nondeterministic serialized commits.

`FairSpec` adds weak fairness for worker steps and for each client's release action. `MaxWrites` bounds successful foreground mutations and `MaxAttempts` bounds restarts. With those bounds, a continuously enabled worker eventually makes progress. When cancellation is allowed, a started attempt eventually publishes or reaches cancellation and then cleans up. The no-cancellation configuration checks eventual publication. Reclamation depends on leases draining under release fairness. Failed allocations, deadlines, guard-triggered stop, shutdown, infinite arrivals, and any elapsed-time bound are outside these checks. Cancellation can abstract a reversal at any prepublication phase, without modeling policy inference.

The hand-written correspondence is an audit aid. TLC explores the finite specification under its stated assumptions. An implementation refinement proof would require mapping concrete lock transitions, exceptions, backend operations, and observable histories onto the abstract actions. [TLC command-line documentation](https://github.com/tlaplus/tlaplus/blob/master/USE.md)
