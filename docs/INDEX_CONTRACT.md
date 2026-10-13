# Logical contract and correctness scope

This contract is the starting point for differential tests and the approved
migration protocol. It specifies intended behavior, not a claim that every
boundary case in the current implementation has already been verified.

## Sequential interface

- Keys are signed `int`; values are strings owned by the index.
- `insert(key, value)` is an upsert: it creates an absent key or replaces the
  existing value. Replacing a value does not change the number of keys.
- `find(key)` returns a copy of the stored value, or an empty optional.
- `erase(key)` returns true exactly when an existing key is removed. An absent
  key leaves logical state unchanged and returns false.
- `range(lower, upper)` returns all matching key/value pairs in ascending key
  order, includes both endpoints, and returns no entries for `lower > upper`.
- `size()` counts distinct stored keys.
- Reads may update private analysis/model metadata but must not change logical
  key/value state. `const` does not establish thread safety.
- PGM-specific `bulk_load` replaces the complete dataset; duplicate keys use
  the last input value, matching sequential upserts. Model rebuilding is a
  physical detail, not a change to these logical results.

## Migration semantics to implement

The target is linearizability of individual API operations, including a range
query as one coherent observation. Multi-operation transactions, durability,
crash recovery, and distributed consistency are outside the initial study.

For controlled concurrent histories, each returned result must correspond to a
legal sequential ordering that respects operations which finish before another
begins. Checking only final contents cannot establish this property.

Migration itself changes representation, not logical contents:

1. Snapshot creation and delta capture have a common protected sequence boundary.
   There must be no unrecorded write between them.
2. Sequence numbers order successful logical mutations, independently of the
   existing operation counter which also counts reads and failed deletes.
3. Replay consumes a contiguous, ordered suffix after the snapshot. Equal final
   sequence numbers alone do not prove that replay was correct.
4. The candidate becomes authoritative only after all committed mutations through
   a protected cutover boundary have been applied successfully.
5. Every reader retains a safe handle to its selected generation. No writer may
   acknowledge a mutation against an obsolete generation after cutover.
6. Cancelling a candidate before cutover leaves authoritative contents unchanged.
   Cancellation after cutover cannot roll back the active generation.
7. Candidate build/replay failure must retain the old authoritative index and
   release migration resources. Foreground exception behavior must be specified
   and tested before claiming fault tolerance or strong exception guarantees.

## Immediate verification work

Replay seeded operation streams against a reference `std::map` and every concrete
index. Include negative/extreme keys, duplicates, absent keys, full deletion and
reinsertion, boundary ranges, empty structures, and repeated adaptive switches.
Check values, sorted range contents, and sizes. Test probes against AdaptiveIndex
must account for their effect on analysis windows.

Concurrent migration tests will use deterministic coordination hooks at snapshot,
build, replay, cutover, and reader-release boundaries. Small histories will be
checked for legal orderings; longer stress runs will check state and progress.
Avoid sleep-based correctness tests. Sanitizers supplement these checks where
the available toolchain supports them; they are not proofs of correctness.
