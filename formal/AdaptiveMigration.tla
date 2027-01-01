--------------------------- MODULE AdaptiveMigration ---------------------------
EXTENDS Naturals, Sequences, FiniteSets

CONSTANTS KeyCount, ClientCount, MaxWrites, MaxAttempts, BatchLimit, Fault, AllowCancel
ASSUME /\ KeyCount >= 1 /\ ClientCount >= 1 /\ BatchLimit >= 1
       /\ Fault \in {"none", "early-publish", "skip-replay", "early-reclaim", "late-cancel"}

Keys == 1..KeyCount
Clients == 1..ClientCount
Values == 0..2  \* 0 is absence; 1 and 2 are distinct payloads.
Generations == 1..(MaxAttempts + 1)
Empty == [k \in Keys |-> 0]
Seed == [k \in Keys |-> IF k = 1 THEN 1 ELSE 0]
VARIABLE s

Map == [Keys -> Values]
Lease == [gen : 0..(MaxAttempts + 1), read : BOOLEAN]
NoLease == [gen |-> 0, read |-> FALSE]
Init == s = [phase |-> "idle", active |-> 1, base |-> 1, target |-> 0, retired |-> 0,
             attempt |-> 0, alive |-> {1}, gen |-> [g \in Generations |-> IF g = 1 THEN Seed ELSE Empty],
             frozen |-> Empty, leases |-> [c \in Clients |-> NoLease], badRead |-> FALSE,
             journal |-> <<>>, boundary |-> 0, applied |-> 0, pending |-> <<>>, batch |-> <<>>,
             savedKeys |-> {}, saved |-> Empty, snapshot |-> Empty, cursor |-> 0,
             mode |-> "none", compacted |-> 0, published |-> FALSE, pubProof |-> TRUE]

Pre == s.phase \in {"snapshot", "build", "replay", "ready"}
Current == Len(s.journal)
Span(a, b) == [i \in 1..(b-a) |-> a+i]
LastFor(k, n) == CHOOSE i \in 0..n :
    /\ (i = 0 \/ s.journal[i].key = k)
    /\ \A j \in (i+1)..n : s.journal[j].key # k
At(n) == [k \in Keys |-> LET i == LastFor(k, n) IN IF i = 0 THEN Seed[k] ELSE s.journal[i].val]
Apply(m, i) == [m EXCEPT ![s.journal[i].key] = s.journal[i].val]
TerminalIds(b) == SelectSeq(b, LAMBDA i :
    \A j \in 1..Len(b) : b[j] > i => s.journal[b[j]].key # s.journal[i].key)

Start == /\ s.phase = "idle" /\ s.attempt < MaxAttempts
         /\ s' = [s EXCEPT !.phase = "snapshot", !.base = s.active,
                    !.attempt = @ + 1, !.target = s.attempt + 2,
                    !.boundary = Current, !.applied = Current, !.cursor = 0,
                    !.snapshot = Empty, !.saved = Empty, !.savedKeys = {}, !.published = FALSE]

Mutate(k, v) ==
    /\ Current < MaxWrites
    /\ v # 0 \/ s.gen[s.active][k] # 0
    /\ LET preserve == s.phase = "snapshot" /\ k > s.cursor /\ k \notin s.savedKeys IN
       s' = [s EXCEPT !.journal = Append(@, [key |-> k, val |-> v]), !.gen[s.active][k] = v,
               !.pending = IF Pre THEN Append(@, Current+1) ELSE @,
               !.savedKeys = IF preserve THEN @ \cup {k} ELSE @,
               !.saved[k] = IF preserve THEN s.gen[s.active][k] ELSE @]

CopyKey == /\ s.phase = "snapshot" /\ s.cursor < KeyCount
           /\ LET k == s.cursor + 1 IN
              s' = [s EXCEPT !.cursor = k, !.savedKeys = @ \ {k}, !.saved[k] = 0,
                     !.snapshot[k] = IF k \in s.savedKeys THEN s.saved[k] ELSE s.gen[s.active][k]]
Seal == /\ s.phase = "snapshot" /\ s.cursor = KeyCount
        /\ s' = [s EXCEPT !.phase = "build"]
Construct == /\ s.phase = "build"
             /\ s' = [s EXCEPT !.phase = "replay", !.gen[s.target] = s.snapshot,
                            !.alive = @ \cup {s.target}, !.snapshot = Empty]

Detach(kind) ==
    /\ s.phase = "replay" /\ s.mode = "none" /\ Len(s.pending) > 0
    /\ LET n == IF Len(s.pending) < BatchLimit THEN Len(s.pending) ELSE BatchLimit IN
       s' = [s EXCEPT !.batch = SubSeq(s.pending, 1, n), !.pending = SubSeq(s.pending, n+1, Len(s.pending)),
                      !.mode = kind]
ApplyOne == /\ s.phase = "replay" /\ s.mode = "ordered" /\ Len(s.batch) > 0
            /\ LET i == s.batch[1] IN
               s' = [s EXCEPT !.batch = Tail(@), !.applied = i,
                       !.gen[s.target] = IF Fault = "skip-replay" THEN @ ELSE Apply(@, i),
                       !.mode = IF Len(s.batch) = 1 THEN "none" ELSE @]
ApplyTerminal == /\ s.phase = "replay" /\ s.mode = "compressed"
                 /\ LET ids == TerminalIds(s.batch) IN
                    /\ s.compacted < Len(ids)
                    /\ s' = [s EXCEPT !.compacted = @ + 1,
                                !.gen[s.target] = Apply(@, ids[s.compacted+1])]
CoverBatch == /\ s.phase = "replay" /\ s.mode = "compressed"
              /\ s.compacted = Len(TerminalIds(s.batch))
              /\ s' = [s EXCEPT !.applied = s.batch[Len(s.batch)], !.batch = <<>>,
                               !.compacted = 0, !.mode = "none"]
Prepare == /\ s.phase = "replay" /\ s.mode = "none" /\ s.pending = <<>> /\ s.applied = Current
           /\ s' = [s EXCEPT !.phase = "ready"]
Retry == /\ s.phase = "ready" /\ s.pending # <<>>
         /\ s' = [s EXCEPT !.phase = "replay"]
Publish ==
    /\ IF Fault = "early-publish" THEN s.phase \in {"replay", "ready"}
       ELSE s.phase = "ready" /\ s.applied = Current /\ s.pending = <<>> /\ s.batch = <<>>
    /\ s' = [s EXCEPT !.phase = "drain", !.active = s.target, !.retired = s.active,
                  !.frozen = s.gen[s.active], !.published = TRUE,
                  !.pubProof = s.phase = "ready" /\ s.applied = Current /\ s.pending = <<>> /\ s.batch = <<>>]

Cancel == /\ AllowCancel
          /\ IF Pre THEN s' = [s EXCEPT !.phase = "cancelled"]
             ELSE /\ Fault = "late-cancel" /\ s.phase = "drain"
                  /\ s' = [s EXCEPT !.phase = "cancelled", !.active = s.retired]
Clean == /\ s.phase = "cancelled"
         /\ s' = [s EXCEPT !.phase = "idle", !.alive = @ \ {s.target}, !.gen[s.target] = Empty,
                         !.target = 0, !.batch = <<>>, !.pending = <<>>, !.mode = "none",
                         !.compacted = 0, !.savedKeys = {}, !.saved = Empty, !.snapshot = Empty]
Reclaim == /\ s.phase = "drain"
           /\ Fault = "early-reclaim" \/ (\A c \in Clients : s.leases[c].gen # s.retired)
           /\ s' = [s EXCEPT !.phase = "idle", !.alive = @ \ {s.retired}, !.gen[s.retired] = Empty,
                           !.frozen = Empty, !.retired = 0, !.target = 0]

Acquire(c) == /\ s.leases[c] = NoLease
              /\ s' = [s EXCEPT !.leases[c] = [gen |-> s.active, read |-> FALSE]]
Read(c) == /\ s.leases[c].gen # 0 /\ ~s.leases[c].read
           /\ LET g == s.leases[c].gen
                   expect == IF g = s.active THEN At(Current) ELSE s.frozen
               IN s' = [s EXCEPT !.leases[c].read = TRUE, !.badRead = @ \/ s.gen[g] # expect]
Release(c) == /\ s.leases[c].gen # 0 /\ s' = [s EXCEPT !.leases[c] = NoLease]

Work == CopyKey \/ Seal \/ Construct \/ Detach("ordered") \/ Detach("compressed") \/
        ApplyOne \/ ApplyTerminal \/ CoverBatch \/ Prepare \/ Retry \/ Publish \/ Clean \/ Reclaim
Next == Start \/ Work \/ Cancel \/ (\E k \in Keys, v \in Values : Mutate(k,v)) \/
        (\E c \in Clients : Acquire(c) \/ Read(c) \/ Release(c))
Spec == Init /\ [][Next]_s
FairSpec == Spec /\ WF_s(Work) /\ (\A c \in Clients : WF_s(Release(c)))

TypeOK == /\ s.active \in Generations /\ s.alive \subseteq Generations
          /\ s.gen \in [Generations -> Map] /\ s.leases \in [Clients -> Lease]
          /\ Current <= MaxWrites /\ s.attempt <= MaxAttempts /\ Len(s.batch) <= BatchLimit
Authority == /\ s.active \in s.alive
             /\ IF s.published THEN s.active = s.attempt+1 ELSE s.active = s.base
             /\ s.active # s.retired /\ (~Pre \/ s.active # s.target)
ActiveValues == s.gen[s.active] = At(Current)
SnapshotValues == s.phase \in {"snapshot", "build"} =>
    /\ \A k \in 1..s.cursor : s.snapshot[k] = At(s.boundary)[k]
    /\ \A k \in s.savedKeys : s.saved[k] = At(s.boundary)[k]
Contiguous == Pre => /\ s.boundary <= s.applied /\ s.applied <= Current
                     /\ s.batch \o s.pending = Span(s.applied, Current)
CandidateValues == s.phase \in {"replay", "ready"} =>
    LET ids == IF s.mode = "compressed" THEN TerminalIds(s.batch) ELSE <<>> IN
    /\ s.target \in s.alive
    /\ \A k \in Keys : LET done == {i \in 1..s.compacted : s.journal[ids[i]].key = k} IN
       s.gen[s.target][k] = IF done = {} THEN At(s.applied)[k]
                            ELSE s.journal[ids[CHOOSE i \in done : TRUE]].val
PublicationProof == s.pubProof
CancellationSafe == s.phase = "cancelled" => ~s.published /\ s.active = s.base
LeaseSafety == \A c \in Clients : s.leases[c].gen \in {0} \cup s.alive
ReadContract == ~s.badRead
IdleClean == s.phase = "idle" => /\ s.pending = <<>> /\ s.batch = <<>> /\ s.savedKeys = {}
                                 /\ s.retired = 0 /\ s.target = 0 /\ s.alive = {s.active}

FinishesUnlessCancelled == Pre ~> (s.published \/ s.phase = "cancelled")
Completes == Pre ~> s.published  \* Check with AllowCancel = FALSE.
CleansCancellation == (s.phase = "cancelled") ~> (s.phase = "idle")
ReclaimsAfterDrain == (s.phase = "drain") ~> (s.retired = 0)
=============================================================================
