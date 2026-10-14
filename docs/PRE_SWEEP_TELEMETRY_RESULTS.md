# Final pre-sweep telemetry and reverse-capacity validation

Base: b4d8e93ec4276f08c55b0239228a881a9d91afde, feature/online-migration.
All evidence is from bounded pilots, not publication-scale sweeps. No push.
The migration protocol, controller, native indexes, workload generator and locked
mutation shapes are unchanged. The corrected code is measurement infrastructure.

## A. Cadence and evidence semantics

The old window builder put a delayed read into its nominal-deadline bin. The old
condition-variable observer also issued successive reads for deadlines already
missed. Together these could manufacture a regularly spaced looking trajectory.

The observer now uses its own zero-spin ArrivalScheduler high-resolution timer
and skips missed deadlines. It never catches up by issuing duplicate nominal
observations. Fallback mechanism is recorded. Analysis windows remain anchored to
the foreground steady-clock origin and use half-open [start,end) intervals.
State reads are bucketed by **actual read end**, not nominal deadline. An exact
boundary belongs to the following window. Every window exports observation count,
first/last actual read end, and Observed/Missing coverage. Multiple observations
share a bin; its state columns use the last read. Missing state stays blank.

Performance schema 3 adds performance_observations.csv with every raw read span,
generation, source/candidate sequences, lag, pending/unapplied detached entries,
stage, publication/retirement flags and separate active mutation counter. Existing
files and old saved schema readers remain compatible. No checked harness changes.

| Evidence | Meaning |
|---|---|
| Exact event counts | Successful foreground API returns and successful candidate apply-hook events counted in fixed windows; captured-source membership validated against the ordered write journal and core boundaries |
| Sampled state | Core status within its recorded read span; generation and later active global counter are separate observations, not one atomic tuple |
| Inferred cumulative counts | Prefix sums/differences of exact event-bin counts; never reconstructed source/candidate sequence at an unobserved boundary |

Lambda is successful mutation returns/window seconds; source lambda is the subset
captured by this migration; mu is successful private candidate apply callbacks/window
seconds. These are event rates, **not exact linearization timestamps or a capacity
proof**. Replay events include work later discarded on cancellation. Frozen terminal
source sequence belongs to the completed/cancelled migration, not later foreground
writes. Cancelled positive lag is archived status, not a living candidate trajectory.
Use active-stage observations for trends; terminal frozen lag cannot extend a curve.

Offline scripts/research_telemetry.py rebins exact saved event windows only into
integer multiples of their width. It buckets raw observations independently, keeps
all raw spans available, and exports cumulative counts plus last sampled state,
active observation coverage and maximum active observed lag. No interpolation or
carry-forward. Multi-migration controller runs are rejected by this manual-pilot
analyzer rather than mixing generations. A native-backend captured-source field is
not applicable; its blank parses as zero only for this event aggregation, not as an
observed online source sequence.

Stopping the observer may wait for its current timer chunk (at most 50ms); this is
harness settlement overhead, not migration time. Core stage timings are separate.

## B. Common window selection

Twenty-four pilots: two seeds, three rates, four actual observer/window widths,
2048 initial keys, overwrite-dominated locked shape, two seconds offered load.
Second seed reverses the window order. Means below include zero-event complete
load windows; replay means include only windows with at least one replay event.

| Width | Successful mutations/bin at 200 / 2k / 20k ops/s | Observed load-bin coverage | Active observations at 200 ops/s, seeds 2026/2027 |
|---|---|---|---|
| 5ms | 0.95 / 9.5 / 95 | about 99.5–99.8% | 1 / 11 |
| 10ms | 1.90 / 19 / 190 | about 99.5% | 1 / 0 |
| 25ms | 4.75 / 47.5 / 475 | about 98.7–98.8% | 2 / 1 |
| 50ms | 9.50 / 95 / 950 | about 97.4–97.5% | 0 / 0 |

**Freeze 10ms** for common analysis windows. It halves the read frequency of 5ms,
retains roughly 197–200 active windows in the longer medium/high migrations, and
avoids the loss of detail at 25/50ms. At 10ms, nonempty replay bins contained about
2 at low rate, 18.9 at 2k and 188.8 at 20k. Low-rate event counts remain sparse; the
window cannot resolve a migration that completes in less than one or two bins.
Choosing a smaller nominal interval would not create the missing information.

For the selected 10ms runs, both seeds at 2k and 20k completed **after quiescence**.
At 200 they completed during load, with too few active observations for a trend.
One 5ms/2k pilot completed during load; do not pool its outcome with the other seed
or assume the window caused it. Small pilots show scheduler/model variability.

Six separate full-latency/no-resource/no-telemetry controls use the same two seeds,
rates and durations. At 2k, migration times were 1975.9/1974.3ms versus selected
10ms convergence-profile times 1972.8/1974.3ms; at 20k they were 2002.6/2004.9ms
versus 2001.4/2005.8ms. At 200 they were 44.5/56.9ms versus 19.0/9.6ms: **material
relative variation in a short migration**, with only two trials and non-interleaved
profile order. These data do not isolate resource cost from clocks, storage, hooks
or scheduler effects. Keep A latency and B convergence/resource runs distinct;
no zero-overhead claim and no use of B sampled p99 as primary latency evidence.

## C. Reverse capacity

Manual PGM -> BPlusTree; identical locked three shapes with 5% point reads; matched
fixed BPlusTree controls; ascending 2k,20k,100k,200k,400k offered ops/s. Respectively
4000,4000,8000,16000,40000 operations. All 15 online trials converged during load
and passed exact contents, exactly-once, mutation composition and cleanup checks.

| Offered ops/s | Captured/replayed, each shape | Total migration ms, overwrite / new-insert / delete |
|---|---|---|
| 2k | 2 / 2 / 2 | 4.214 / 5.275 / 4.624 |
| 20k | 2 / 2 / 2 | 3.228 / 3.463 / 3.410 |
| 100k | 2 / 2 / 2 | 3.184 / 3.673 / 3.230 |
| 200k | 3 / 3 / 3 | see raw records; all during load |
| 400k | 11 / 11 / 11 | 3.360 / 3.389 / 3.351 |

All matched controls met <1% achieved-rate error and <1% scheduled-to-last-dispatch
duration error. This validates delivered average pressure, not uniform microsecond
spacing: the zero-spin Windows producer still dispatches bursts. At 400k, fixed
controls achieved 397.7k–398.7k ops/s and dispatch-duration errors 0.15–0.35%.

**Offered pressure did not become equivalent source mutation pressure during
migration.** A foreground source-PGM read can rebuild its dirty model, allowing the
BPlusTree candidate to finish while writes are throttled. No capacity boundary or
sustained reverse backlog can be identified from those 15 short migrations.

The already-defined write-only diagnostic removes point-read preparation without
changing its weights: 0/5/90/5% read/new/overwrite/delete, 2048 keys, 40000 ops.
Matched fixed controls precede online pilots; 800k is run only after its own matched
scheduler calibration. No 1M/3M reverse rate is used.

| Offered mutations/s | Captured=replayed | Core max lag / queue | Migration ms |
|---|---|---|---|
| 20k | 34 | 34 / 34 | 2.210 |
| 200k | 525 | 525 / 525 | 2.663 |
| 400k | 1651 | 1390 / 1390 | 4.127 |
| 800k | 2237 | 1404 / 1404 | 6.368 |

All converged during load. At 800k the matched control achieved 794.8k ops/s
(0.65% error), last-dispatch error 0.136%; online achieved 783.8k (backend drain is
not the scheduler delivery rate). Active replay was 1.864ms. Increased finite
catch-up work is visible, but it lasts too few independent windows for a sustained
trajectory claim. This is a highest-tested pressure, **not measured maximum capacity**.
No timeout/backlog failure was forced. These diagnostic observations do not establish
all-shape reverse capacity, long-duration stability or a general family property.

## D. Stopping rules

The earlier 4000-op proposal gave approximately 20/2/0.2 seconds at 200/2k/20k.
Different exposure can conceal backlog accumulation. Revised rules:

- G2: fixed 4000 operations at 2k, manual start ID65, then bounded settlement.
  Report cutover/core stage time and post-load outcome separately from client drain.
- G4: fixed 256 operations, first 128 as prefix, deterministic progress handshake;
  unpaced mechanism study, 10-second handshake/wait bounds, 60-second child watchdog.
- G5: independent **two-second offered-load duration** at all primary rates:
  400/4000/40000 operations. Scheduled span is (N-1)/rate; clients drain every offered
  request. Migration completion does not stop the workload. Continue observing for
  the remaining independent load period, then settle at most 5s, request cancel if
  needed, and allow another bounded 5s cleanup. Deadline 30s/backlog 4096 unchanged.

This is finite sustained exposure, not an infinite stationary-stability proof. A
publication immediately before the independent load end has little post-publication
exposure; report its actual remaining load period, do not claim a fixed tail duration.

Duration pilots at 20k/40000 ops: new-insert shape hit backlog cancellation at
1718.903ms, captured 32626 mutations, max lag/queue 4096. Delete-heavy completed at
2005.482ms **after quiescence**, max lag165. Exact states passed. These were natural
outcomes with unchanged limits and support changing the stopping rule.

## E-F. Outcomes and coverage

Publication is bracketed by the **last Ready hook before the successful gate** and
the post-publication Draining hook. Both observation bounds are saved; do not treat
the upper bound as an exact atomic-store timestamp. Last successful write return,
last planned arrival and last dispatch are saved. Classification is conservative:

| Label | Rule |
|---|---|
| CONVERGED_DURING_LOAD | Publication upper bound before last successful write return and last planned arrival; cutover sequence smaller than final active sequence proves later logical writes |
| CONVERGED_AFTER_QUIESCENCE | Last Ready lower bound later than last successful write return |
| CONVERGED_DURING_OFFERED_BACKLOG_DRAIN | Later logical writes exist, but publication upper bound is past the offered schedule end |
| BACKLOG_LIMIT_CANCELLED | Core reason delta backlog limit |
| TIMEOUT_CANCELLED | Core reason migration deadline |
| SETTLEMENT_TIMEOUT_CANCELLED_INFERRED | Manual research harness explicit cancellation after its settle limit; inferred from the locked harness path, not a fabricated core reason |
| LOAD_ENDED_WITH_POSITIVE_LAG | Nonterminal run with latest pre-end positive-lag observation no older than one configured window; an observed end-neighborhood state, not an interpolated exact endpoint |
| AMBIGUOUS_PUBLICATION_LOAD_BOUNDARY | Hook/API-return bounds overlap the last write; no definite sustained/quiescent attribution |
| OTHER_CANCELLED / OTHER_FAILURE / NO_TERMINAL_OUTCOME / NO_SUCCESSFUL_MUTATIONS | Kept separately; unclassified/failed outcomes excluded from trajectory means |

Never infer sustained convergence from terminal capture=replay equality. Completion
time includes reader drain; **publication bounds**, not terminal observed time,
determine load-relative outcome. Positive lag at a prior observation does not prove
lag at an unobserved exact endpoint. Failed/timed-out children retain exit/config
evidence; no terminal contents/timing is invented for a killed child.

G5 trajectory gates in scripts/research_telemetry.py require: >=10 common load
windows; successful foreground mutations; captured-source lambda events; >=1
nonzero replay-rate interval; active lag observations; >=3 distinct active state
windows; >=80% load-window observation coverage; classified outcome; scheduled
arrival delivery-duration error <=1%; exact final state/once/teardown. Trend claims
add >=10 active windows. Separate matched fixed controls must meet scheduler gates;
the per-run helper alone cannot certify producer burstiness or causal attribution.
All rates use the same actual interval duration, including partial final bins.

Missing coverage exports false plus explicit reasons, never a zero lag or an
eligible value for a numeric mean. Keep all correctness-valid terminal outcomes and
all exclusion counts in the denominator; **do not select only slow migrations**.
The low-rate 10ms trials had 1/0 active windows and fail trajectory coverage;
medium/high trials had 197/200 and pass. Short reverse runs likewise fail trajectory
coverage despite valid completion outcomes. Thus the manifest remains launch-gated
for full-coverage G5 claims. Those short-cell missing metrics must remain unavailable;
no protocol pause or synthetic lag is introduced to manufacture observations.

## G. Frozen G2 fields

The manifest names total migration, snapshot, build, active replay, catch-up wall,
PGM model preparation/rebuild count, gate wait, ready dwell, cutover, reader drain,
reclamation, temporary clear, replayed mutations, max lag, peak pending, process/FG
CPU, OS working-set endpoints/lifetime peak/private commit, FG throughput, latency
profile and construction strategy. Ready dwell remains **unavailable**; overlapping
timings are not additive. Initial PGM model work belongs to build; later preparation
belongs to ModelPrepareNs. BPlusTree-target PGM fields are not applicable.

Result rows explicitly state SortedBulkConstructionPlusPreparation versus
IncrementalInsertConstruction. No BPlusTree bulk loading. Cost asymmetry belongs to
these implementations, parameters and strategies, not universal family superiority.
Profile A has full timing and no CPU/memory sampling; profile B has deterministic
1/8 latency starts, exact completion/replay events, resource accounting and 10ms
telemetry. Pair them; unavailable A resource values stay blank. B sampled latency
needs >=400 samples for diagnostic distributions; at 400 low-rate ops it is NA.

OS memory (working set, lifetime peak, private commit) remains whole-process evidence
including trace/oracle/event buffers, not index RAM. Snapshot/log/preserved values/
candidate logical size/detached bytes/retirement are logical estimates/status from
the existing resource path; they are never combined with OS memory as one number.

## H. Frozen G4 points

1. First partial snapshot batch (32 of 2048); candidate construction not yet started.
2. First positive candidate construction checkpoint: PGM256, BPlusTree1. These are
   different progress fractions and not comparable percent-of-duration points.
3. Application8 of actual captured prefix, positive lag (18 forward,113 reverse).
4. floor(75% of actual captured prefix) applied, residual lag (7 forward,31 reverse).
   This is late **prefix replay**, not a claim of near parity.
5. ReadyToCutover hook after preparation/replay, before publication, observed lag0.

Existing hooks remain unchanged. Sixty three-seed cases cover all five points, both
directions, enabled/suppressed explicit cancel. Enabled30 cancelled before publication;
suppressed30 completed; all original-authority/contents/cleanup/restart checks passed.
No separate worker-stop timestamp is available. Cleanup upper bounds include tail
work; core cleanup time is separately available. Phase labels are not controller
inputs. This cannot establish natural workload-controller cancellation benefit.

## I-M. Proposed primary matrix, not executed

configs/research_final_manifest.json is the single current machine-readable primary
manifest, generated deterministically by scripts/make_final_research_manifest.py.
The previous research_final_proposal.json is preserved as the historical 880-run
input. The new manifest includes each cell's gap/family/direction/frozen mix, initial
population, rate, stopping rule, clients, profile, cancellation, seeds/order, metrics
and gates, plus every proposed run ID. The pilot runner rejects its purpose.

| Family | Primary cells | Repetitions | Runs |
|---|---|---|---|
| G2 direction cost | 2 directions x 2 profiles | 20 | 80 |
| G4 cancellation mechanism | 2 directions x 5 hooks x 2 modes | 20 | 400 |
| G5 sustained load | Forward: 3 shapes x 3 rates; reverse: 3 shapes x20k | 20 | 240 |
| Total | 36 profile-specific cells (34 logical conditions) | | **720** |

Old exact count:80+400+360+40=880. Remove120 reverse low/medium runs repeating the
same source-throttled short outcome and40 G5 latency companion runs. G5 now asks
convergence/overhead, with A full latency retained for G2; no G5 p99 performance
benefit claim is proposed. All five G4 hooks answer distinct partial-work states.

Three-seed G2 pilot reverse timing CV=11.6%. Forward CV=0.2% is largely conditioned
on finite-load exhaustion, not proof of uniformly low variance. G4 enabled-cleanup
CV ranges7.8–43.5%. G5 low-load outcomes/durations vary across seeds/profile runs.
Keep20 paired seeds provisionally for all families. Three observations cannot power
a statistical study or justify an optimal n. Report paired distributions and outcome
counts; any later sample-size amendment must be declared before the sweep.

Execution counterbalances A/B and cancel/suppress pairs, rotates G4/G5 blocks and
family order, and pairs seeds2026..2045 across comparisons. Twenty seeds cannot
perfectly balance every absolute position among36 cells; no such claim is made.

Nine fresh-process wall-budget pilots (three representatives/family) measured child
wall time, including startup/preparation/export, separately from core/FG times:

| Family | Mean child seconds / sample SD | Proposed estimated seconds |
|---|---|---|
| G2 | 2.250 /0.093 | 180.0 |
| G4 | 0.099 /0.008 | 39.5 |
| G5 | 2.932 /0.031 | 703.7 |

Estimate **923.2 seconds (~15.4min)**, reserve **1154.1 seconds (~19.2min)** with25%
planning margin. This extrapolates representative pilots, not measured720-run time;
PGM growth, exceptional drain and settlement can increase it. The all-child watchdog
ceiling is12h (720x60s), not the expected budget. Scheduler calibration/diagnostics
and research analysis/plots are outside the720 count and this primary execution estimate.

Primary: G2 costs/latency, G4 mechanism cancellation, G5 three-shape finite sustained
load/outcomes with explicit coverage. Diagnostic: PGM4096+ scaling, extreme forward
backlog overload, mixed400k reverse pressure, existing write-only800k reverse stress,
scheduler/spin stress and optional threshold sensitivity. No controller retuning,
bulk loading, official PGM adapter or core optimization.

## N-R. Validation and reproducibility

145 validated bounded children:24 window calibrations;30 mixed reverse/control
runs;60 G4 progress cases;6 profile controls;6 G2 variance cases;2 duration pilots;
6 existing write-only/control cases;2 800k calibration/reverse cases;9 wall-budget
cases. All final state checks passed, including the natural new-insert cancellation.

Local ignored evidence: build/pre_sweep_20261014/. Each category preserves plans,
commands, requested numeric configurations, exit status and raw CSVs. The authoritative
summary and source/binary/plan hashes are in **checkpoint_analysis.json**. Early empty
analysis.json and validated_analysis.json are preserved intermediate artifacts;
the final summary is produced after the final coverage-helper changes. No generated
evidence, binaries, CSVs/logs or literature DOCX enter the checkpoint.

One new fast CTest registration ResearchTelemetryTests (four unittest methods):
half-open bucketing, clustered/delayed/raw spans, missing-state handling, cumulative
event conservation, native NA, sustained/quiescent/ambiguous/end-neighborhood/timeout
outcomes, coverage exclusions, deterministic manifest generation/counts and duration
rules. Existing PerformanceRunnerTests now checks the corrected actual-time bucket.
No pilot/final-scale sweep is registered with CTest.

Release full suite:22/22 passed in13.55s. Documented Debug preset:22/22 passed
in98.73s. Final Python-only coverage/schema/manifest checks were repeated in both
build directories:3/3 passed in1.61s and1.62s. The measured Release research binary
SHA256 is cd3185a2c7f55a9324f407142bad20fbc096969f2cac22e6bcc3d1b0fe80d00c.
All145 saved pilots were revalidated with the final helpers and runtime/plan hashes
match the earlier measured snapshot. git diff --check passed; staged artifact review
excludes generated evidence. Commit hash and final status are supplied in the final
report, avoiding a self-referential committed hash.

Remaining launch gates: short-cell trajectory coverage remains unavailable; reverse
capacity boundary remains unidentified rather than invented; per-shape/duration
scheduler controls must be repeated for final cells; only n=2/3 pilot variance and
representative wall budget are available. Primary-scale prototype results cannot
establish general scaling, infinite-load convergence or natural-controller benefit.
Full experiments require separate authorization. Stop at this checkpoint.
