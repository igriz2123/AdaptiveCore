# Research workload freeze and pre-sweep pilots

Date: 2026-10-14. Branch: feature/online-migration. Base: 53f480bb933546c13ac8885adbe4987c23495c94.
Checkpoint message: Prepare research workloads and experiment pilots. No push.
This is a workload/measurement checkpoint. **No final research matrix was run.**
Single pilots identify implementation behavior; they do not establish statistical
effects, universal replay capacities, performance benefits or publication readiness.

## A. Instrumentation audit: dominant costs first

The previous read-heavy calibration measured 9.89M ops/s in the inline unsampled
control versus 5.18M with full timing/telemetry/resources. The timing switch added
per-request clocks, sample writes and subsequent percentile work together; those
measurements do not isolate clock instructions from storage/cache effects.

This milestone uses a matched, dedicated mixed-write calibration: 1,024 initial
keys, 120,000 operations, 20% point reads, 10% absent inserts, 60% overwrites,
10% successful deletes, 32-byte values and seed 2026. Direct inline fixed B+Tree,
three rotated repetitions per variant, fresh processes. Different workload/value
sizes mean its absolute rates must not be compared directly to the prior 9.89M.

| Profile/control | Mean ops/s | Sample SD ops/s | Mean foreground ms | Mean call ms | Latency samples/run |
|---|---:|---:|---:|---:|---:|
| Bare inline | 5,658,573 | 366,842 | 21.268 | 46.228 | 0 |
| A: full latency, no telemetry/resources | 3,163,258 | 31,431 | 37.938 | 81.421 | 120,000 |
| Existing full instrumentation | 3,121,649 | 182,935 | 38.532 | 86.107 | 120,000 |
| B: deterministic 1/8 latency | 3,606,072 | 52,776 | 33.282 | 61.665 | 14,833 |
| B: deterministic 1/32 latency | 3,732,195 | 93,805 | 32.166 | 59.917 | 3,716 |
| B: deterministic 1/128 latency | 3,500,992 | 253,377 | 34.393 | 64.870 | 984 |

Full timing takes two harness clocks per request plus one API-return clock per
insert/delete attempt: 336,000 clocks in this calibration. Reduced 1/8 keeps all
completion/mutation clocks but only 14,833 start clocks: 230,833, about 31.3% fewer.
It also reduces percentile vectors, sorting and raw latency CSV work. Foreground
time decreased about 13.6% relative to full instrumentation; throughput increased
about 15.5%. Overhead remains substantial versus bare execution. This is a combined
timing/storage result, not a fabricated additive breakdown of individual costs.

Queue dispatch has no role in the inline controls. Scheduled runs additionally
record all dispatch times and use mutex/CV lane handoffs. Native backend mutexes
and the online writer journal lock remain. Online core synchronization/canonical
map work is index work and was not removed. Replay callbacks add clocks and atomic
event stores; status polling takes existing gate-protected queries. Fixed-backend
common-window construction is after foreground timing. Process endpoints also
bracket initialization/validation/sorting separately. Full versus A differences
are small relative to the pilot's variation; they do not establish zero telemetry
or resource overhead. No foreground CSV I/O or reference-map checking was added.

The rotations cover three starting positions, not a complete six-position balance.
Three repetitions cannot identify an absolute optimal sampling rate. 1/32 had the
best observed mean, but only 125-ish samples for a 4,000-operation research pilot.
Choose **1/8** for convergence diagnostics: seed 2026 yields **473** samples at
4,000 operations, exceeding a 400-sample diagnostic minimum. 1/32 and 1/128 fail
that minimum. Sampled p99 has only a few tail observations and is not a primary
publication p99; Profile A supplies all 4,000 samples. Reassess sample count for
each seed/length and mark insufficient cases rather than fabricate values.

## B-C. Profiles and exact workload schema

[RESEARCH_WORKLOADS.md](RESEARCH_WORKLOADS.md) defines the full interface and
[configs/research_pilots](../configs/research_pilots/) contains the frozen numeric
pilot plans. The user explicitly permitted the narrow performance-runner sampling
extension. Full timing remains the default; existing checked mode/tests/CSVs,
migration protocol, controller, resource wrapper and native indexes are unchanged.

Profile A times every request, with telemetry/resources off. Profile B samples start/
latency deterministically but keeps exact completion, mutation and replay events,
common windows, status/stage diagnostics and resource endpoints. Unsampled admission
counts and queue-only fields are blank. Exact offered/dispatched-minus-completed
outstanding counts remain; they include active requests. No estimated counts or
invented latency values replace missing data. Performance CSV schema is now version 2;
saved version-1 data remain readable, and checked schemas are unchanged.

Each workload records initial/total population, operation count, clients, rate,
numeric point/range/insert/overwrite/successful-delete/failed-delete weights,
conditional mutation fractions, value size, key distribution, nominal hit ratio,
range-width definition, seed, version/fingerprint, exact generated mutation/hit
counts, reinserts and peak/final logical population. Prefix/suffix ID ranges and
numeric weights are persisted separately. Fractions use basis points summing to
10,000 and largest-remainder rounding. Keys belong to one client to preserve
mutation classes across natural interleavings. This excludes same-key cross-client
conflicts from the research traces; earlier checked/core tests cover those cases.

SourceLambda counts only captured mutations, reconstructed after timing from the
validated actual successful write sequence and each migration's snapshot/frozen
source boundaries. It must conserve the core captured count. Total foreground
lambda remains separate. Thus writes after publication/capture closure cannot
inflate the old source's convergence load. Mu is successful candidate applications,
including discarded work. Both use the same interval and actual partial-bin width.

## D. G2: matched directions

One trial per direction, identical seed/fingerprint/population/trace/value size and
offered schedule: 1,024 keys, 4,000 operations, one client, 10k offered ops/s,
32-byte values, point reads 20%, insert/overwrite/delete 10%/60%/10%, no ranges or
failed deletes. Manual start before operation ID 65; no controller. Full profile.

| Metric | B+Tree -> PGM | PGM -> B+Tree |
|---|---:|---:|
| Snapshot ms | 0.2233 | 0.2351 |
| Construction ms | 1.2292 | 0.6778 |
| Active replay ms | 2.5357 | 0.0023 |
| Explicit PGM preparation ms | 389.3305 | unavailable: B+Tree target |
| Gate wait ms | 0.0409 | 0 (reported timer value) |
| Cutover ms | 0.0001 | 0.0030 |
| Reader drain ms | 0.0001 | 0.6280 |
| Migration total ms | 394.7741 | 1.8156 |
| Captured/replayed mutations | 3,147 / 3,147 | 3 / 3 |
| Core maximum lag / queue | 25 / 25 | 3 / 3 |
| Candidate model rebuild count | 335 | unavailable |
| Foreground achieved ops/s | 9,996 | 9,994 |
| Foreground process CPU ms | 390.625 | 62.5 |

Ready dwell is unavailable; gate wait is not relabelled as total ready wait.
Snapshot/build/catch-up components overlap with aggregate timers and must not be
summed to invent a total. Submicrosecond timer values are reported observations,
not physical precision promises. Foreground latency CSVs retain full distributions.

**Implementation asymmetry:** PGM uses sorted/bulk construction and its initial
model work is inside construction time. B+Tree uses incremental inserts. Explicit
preparation time measures subsequent preparation after replay. PGM marks overwrites
model-dirty and repeatedly prepares under ongoing writes. Directional differences
include these implementation and source-service effects; they are not inherent
properties of all B+Trees/learned indexes. No optimization was introduced.

## E. G5: sustained mutations and convergence regions

Sustained primary mix: point reads 5%, absent inserts 5%, overwrites 85%, successful
deletes 5%, no ranges/failed deletes. Successful fraction 95%; new/overwrite/delete
shares among successful mutations are 5.263%/89.474%/5.263%. Deleted-key reuse on.
The principal load is measured captured-source mutation rate, not a vague write
percentage. Nominal 95%*offered is a reference, not an achieved-rate assertion.

Initial 1,024-key, 4,000-operation pilots at 1k/10k/100k offered ops/s all completed.
B+Tree -> PGM totals were 124.818/395.790/40.405 ms, with core maximum lags 3/28/200
and model counts 68/352/30. At 1k, subsequent successful writes occurred after
cutover. At 10k/100k, every remaining successful mutation was captured, followed by
terminal completion: finite-load quiescence matters. Reverse totals were
1.256/1.218/1.885 ms and replay counts 1/12/18; polling missed useful transient lag.

Refinement at the proposed **2,048-key** scale:

| Offered ops/s / operations | Nominal successful mutations/s | Migration outcome / ms | Captured / replayed | Core max lag / pending | Model rebuilds |
|---|---:|---|---|---|---:|
| 200 / 4,000 | 190 | Completed / 10.766 | 2 / 2 | 2 / 2 | 2 |
| 2,000 / 4,000 | 1,900 | Completed / 1,977.493 | 3,742 / 3,742 | 19 / 19 | 434 |
| 20,000 / 4,000 | 19,000 | Completed / 203.608 | 3,742 / 3,742 | 131 / 131 | 45 |
| 1M / 16,000 (diagnostic) | 950,000 | Backlog cancelled / 19.020 | 12,065 / 7,969 | 4,121 / 4,096 | unavailable after partial work |

The low case completed early. The middle/higher cases captured every post-snapshot
mutation, with model preparation dominating and terminal completion after foreground
execution. These locate practical preparation/parity-limited load regions, not a
universal raw replay-capacity boundary. In the high diagnostic, common bins with
capture/replay work averaged source lambda 635k/s and mu 419k/s. These conditional
bin averages omit empty bins and are **not capacity estimates or convergence proofs**.
Raw active replay can be much faster than effective end-to-end convergence because
preparation/build/gate phases also matter. A full-run capture/replay average equals
by conservation in a completed migration and cannot prove sustainable convergence.

The high run cancelled at the normal backlog limit and retained exact final contents
in the authoritative source. Lag exceeded pending queue size because detached work
still existed. All failure/backlog/deadline safeguards remained active. 1M is excluded
from primary sweeps because its scheduler control also showed distortion.

One write-only reverse diagnostic at 2,048 keys, 16,000 operations and 200k offered
ops/s used 5% inserts/90% overwrites/5% deletes with no point reads. It removed source
PGM read-rebuild throttling, replayed 648 mutations, reached core maximum lag 648 and
completed in 3.358 ms (snapshot 1.3455, build 1.4592, active replay 0.2232 ms).
Achieved throughput was 198,591 ops/s. This demonstrates real reverse replay, but
does not identify its sustainable near/above-capacity threshold. That remains open.

## F. Mutation-shape pilot

One trial each, 1,024 keys, 4,000 operations, one client, 10k offered ops/s, identical
95% successful mutation fraction and 32-byte values; B+Tree -> PGM manual target.

| Shape | Read / absent insert / overwrite / delete % | Migration ms | Core max lag | Model count |
|---|---|---:|---:|---:|
| Overwrite dominated | 5 / 5 / 85 / 5 | 395.135 | 29 | 336 |
| New-insert dominated | 5 / 50 / 35 / 10 | 409.045 | 96 | 140 |
| Delete heavy | 5 / 45 / 5 / 45 | 209.837 | 22 | 178 |

Delete-heavy is numerically defined, not a claim of over 50% deletions; sustained
deletion needs balancing insertions. Reinserts are distinguished. Insert-dominated
data grow by approximately 40% of trace length; deletion/overwrite mixes are balanced.
Growth/key geometry/preparation differ as well as opcode costs. A single trial cannot
isolate causal replay costs, but the observed differences are large enough to keep
shapes separate in the proposed G5 matrix. Do not pool them as generic writes.

## G. G4: reversal, cleanup and restart

Twenty children: one trial at each of five points, in both directions, enabled and
disabled reversal. This is **one trial per condition, not twenty repetitions**.
1,024 initial keys and 256 operations, one client, reversal after operation 128.
Numeric phases are in g4.json and research_phases.csv. Within each direction the
enabled/disabled fingerprints match. G4 is direct stage-controlled execution; its
recorded nominal workload rate is not used for pacing or an offered-rate claim.

| Point | B+Tree -> PGM request-to-core-cleanup us | PGM -> B+Tree us | Applied mutations at the decision |
|---|---:|---:|---|
| Snapshot first partial batch | 125.8 | 167.0 | 0 / 0 |
| First positive construction checkpoint | 192.0 | 230.0 | 0 / 0 |
| Early catch-up | 173.9 | 416.1 | 8 / 8 |
| Later catch-up | 189.4 | 310.0 | 19 / 90 (floor 75% of captured prefix) |
| Ready before publication | 182.9 | 243.3 | 26 / 121 |

All ten enabled calls were accepted before publication, cancelled without cutover,
cleared migration-only state and successfully migrated again. All ten disabled
comparators completed the obsolete target cutover and then successfully migrated
again. Original source authority at the decision, exact final contents, cleanup and
destructor joins passed. Core safeguards stayed enabled. Partial construction was
256 copied PGM entries versus one B+Tree entry at the first positive checkpoint;
do not call those equal fractions of construction. Tests also cover small PGM
populations whose first positive callback occurs after copying all entries but
before model work finishes. The pilot's initial strict-partial checkpoint condition
was corrected; no core/index correctness bug was found.

Decision retained log estimates were 2,288 bytes for the B+Tree-source prefix and
10,456 for the PGM-source prefix, with 4,888 at its later replay point; ready logs
were zero. Preserved-value estimates and candidate progress also persist. These
are logical estimates, not OS RAM. Post-decision latency summaries are service of
the foreground tail during/after cleanup, not a precise cleanup-only interval.
Observed terminal-return upper bounds include tail execution. Separate worker-stop
time is unavailable. CPU/memory cover initialization, both migrations and validation.
Pauses alter timing; this proves mechanism behavior, not naturally timed controller
benefits or that cancelling improves every foreground latency measurement.

## H. Scale decision and backend limitation

Same sustained 95% mutation definition and 4,000 operations at 10k offered ops/s:

| Initial keys | B+Tree -> PGM construction / total ms | Reverse construction / total ms | Process peak MiB, forward / reverse |
|---:|---|---|---|
| 1,024 | 1.194 / 395.107 | 0.869 / 1.668 | 7.33 / 7.20 |
| 2,048 | 5.378 / 399.382 | 2.253 / 3.372 | 8.18 / 8.17 |

Choose **2,048 initial keys / 4,000 operations** as the primary prototype-scale
proposal: construction is longer, moderate forward migrations span many rate bins,
observed runtimes permit repeated fresh processes, and memory remains modest.
This is not a proven optimum or repeatability claim. Low-load traces last 20 seconds,
with roughly 20k nominal status/window records and a measured 28.05 MiB process
peak; harness buffering is included, so this cannot be called index/migration RAM.

Only bounded 4,096-key diagnostics were added: 2,000 operations at 10k with the
same sustained mix. Forward construction 17.025 ms, migration 214.522 ms. Fixed PGM
took 1.292 s foreground and achieved only 1,548 ops/s, with 98 foreground model
rebuilds. The older 4,096-key/96k-operation pathological result remains documented.
4,096 is excluded as a primary scale; no PGM behavior was hidden or optimized.

## I. Offered-load calibration and observation cadence

Fixed controls: 1,024 keys, 4,000 operations, sustained 95% mutations, Profile B
1/8 samples, one client unless stated. Timing below is sampled microseconds; exact
window outstanding counts still use all completion/dispatch events.

| Backend / offered ops/s | Achieved ops/s | Scheduler mean / p95 / p99 us | Mean queue / service / response us | FG process CPU ms | Max offered / dispatched outstanding |
|---|---:|---|---|---:|---|
| B+Tree / 1k | 1,000 | 324 / 620 / 737 | 344 / 1.77 / 346 | 78.125 | 3 / 1 |
| PGM / 1k | 1,000 | 315 / 626 / 1,172 | 334 / 42.45 / 376 | 156.250 | 2 / 2 |
| B+Tree / 10k | 9,989 | 264 / 511 / 619 | 291 / 0.79 / 292 | 0 (quantized) | 30 / 27 |
| PGM / 10k | 9,991 | 274 / 517 / 660 | 483 / 42.72 / 526 | 250.000 | 28 / 25 |
| B+Tree / 100k | 99,494 | 255 / 511 / 612 | 276 / 0.41 / 276 | 0 (quantized) | 51 / 49 |
| PGM / 100k | 26,899 | 274 / 523 / 571 | 59,121 / 38.40 / 59,160 | 156.250 | 3,267 / 3,237 |
| B+Tree / 10k, spin 100us | 9,998 | 0.20 / 0.30 / 0.40 | 10.59 / 0.84 / 11.43 | 406.250 | 2 / 2 |

Similar scheduler lateness with much greater PGM delivered-request backlog identifies
database-side service pressure at 100k. Offered-minus-completed includes producer
lateness; dispatched-minus-completed excludes undelivered requests but includes
active requests. No pure queue count is fabricated. Spin improved timing while
burning approximately a producer core. Zero reported short CPU deltas are quantized,
not evidence of no CPU use. Whole-call and foreground CPU remain separate.

The four-client 10k online smoke achieved 9,982 ops/s, p99 scheduler lateness 621us,
468.75ms foreground CPU and exact mutation composition/final contents. No scaling
sweep was performed. At 2,048 keys the refined 200/2k/20k runs achieved 200/2,000/
19,939 ops/s, with sampled p99 lateness 1,198/1,003/608us. The matched 1M fixed-tree
diagnostic achieved only 963k with up to 685 outstanding requests, versus 735k and
5,760 outstanding online; both scheduler and database/core effects exist. Exclude
1M and 3M from primary configurations. Recalibrate every shape at the selected scale.

**Polling caveat:** nominal 1ms status windows do not guarantee 1ms independent
observations. Existing condition-variable waits can wake late and produce clusters
of catch-up reads. The high diagnostic's polled lag maximum was 1,751 while the
core recorded 4,121. Reverse pilots sometimes polled only completed/zero-lag state
despite core lag/replay activity. Mutation/replay bins are exact timestamped events;
status must be plotted at actual read spans, never treated as historical nominal
endpoints. Calibrate/improve observation cadence before detailed trajectory claims.
Exact model-preparation subinterval boundaries and worker-stop time remain unavailable.

Diagnostic chart, retained with local raw artifacts:
build/research_pilots_20261014_53f480b/convergence_diagnostics.svg and .png.
The chart distinguishes exact source/replay bins from sparse observed status.
Optional rendering uses ReportLab and the bundled Node sharp renderer; no runtime,
system package installation or CTest dependency on plotting was added.

## J-L. Proposed final matrix, not executed

[configs/research_final_proposal.json](../configs/research_final_proposal.json) is a
machine-readable **specification only**; the pilot runner rejects its purpose.
Fix scale=2,048, clients=1, value=32 bytes and one recorded key distribution rather
than multiplying scale/client/value/distribution factors. Four clients remain a
supplementary follow-up rather than a new scalability axis.

| Study | Conditions | Workload / rate | Profiles | Repetitions / runs |
|---|---|---|---|---|
| G2 | Both directions, manual start ID 65 | 20% reads; 10/60/10% insert/overwrite/delete; 2k ops/s | A and B, separate matched runs | 20 paired seeds; 80 runs |
| G4 | Both directions x five tested progress points x enabled/disabled | 256 ops, reversal after 128; explicit direction-specific phase mixes; no pacing | Stage-controlled mechanism driver | 20 paired seeds; 400 runs |
| G5 | Both directions x three numeric mutation shapes x 200/2k/20k ops/s | 5% reads, 95% successful mutations; nominal 190/1,900/19,000 successful mutations/s | B | 20 seeds; 360 runs |
| G5 latency companion | Both directions, overwrite mix at 2k | Same logical workload/schedule | A | 20 seeds; 40 runs |

Total **880 proposed runs**, with 42 logical condition cells (44 profile-specific
execution cells because G2 uses both A and B)
(2 G2 + 20 G4 + 18 G5 + 2 companions), not a Cartesian product over all configuration
parameters. Low-rate G5 cells alone require about 40 minutes foreground time; other
runs, startup, output and analysis add to that. Pilot runtimes support feasibility,
not a guaranteed execution budget. The 10k G2 load is supplementary, already piloted.

Primary metrics: correctness/terminal outcome, time to terminal, source lambda/mu
in common bins, core maximum lag/backlog, trustworthy observed trajectories,
foreground throughput and Profile A latency. Secondary: stage/model work, reader
drain/cleanup, OS CPU/memory and separate logical payload estimates. Ready dwell,
precise preparation interval boundaries and separate worker-stop latency remain blank.

Reverse G5 cells currently characterize source-limited completion; their near/above
raw replay threshold is **not established**. Detailed trajectory claims require at
least ten independently spaced active observations and enough real replay, not ten
nominal bins containing repeated late reads. Current short reverse migrations fail
that coverage gate. Thus the matrix is proposed and partly gated, not launch-ready
for every convergence claim. Fix/calibrate observation coverage before final sweeps.

## M. Repetitions, seeds, rotation and stopping

Use seeds 2026..2045. Match seed/trace/schedule across compared directions or reversal
settings, permitting natural legal interleavings. Rotate condition order by repetition;
alternate A/B pair order. Start with all twenty planned seeds; do not stop early when
results look favorable. Report distributions and paired differences; predeclare any
extension and uncertainty method before running. These pilots supply no confidence
interval or significance claim.

Record completion, backlog/deadline cancellation, migration failure, timeout,
scheduler-invalid and coverage-unavailable outcomes. Keep failed/cancelled trials;
never silently discard them or retry until completed. Correctness/metadata failure
stops further cases for investigation. Child timeout=60s records exit 124 with no
invented terminal metrics. Core limits remain queue=4,096, deadline=30,000ms and
settle=5,000ms. Calibrate delivered-load error within 1% in a fixed control, report
lateness/burstiness/CPU, and treat fine-spacing claims separately. No controller
threshold retuning, native optimization or final publication sweep is authorized here.

## N-P. Tests and validation

Two new fast CTest registrations: ResearchPilotTests and ResearchPilotCliTests.
Small cases cover deterministic fingerprints/values/phases, numeric mix rejection,
mutation shapes with four clients, failed deletes, deterministic sampling and
unavailable unsampled admission fields, exact common-window counts/source rates,
capture-count conservation, metadata/phase persistence, all reversal points in both
directions, cleanup/restart/destructor joins and final-plan rejection. A semantic
regression verifies fixed-PGM foreground rebuild count is not inflated by range
validation. The audit suspicion was ruled out: range scans do not rebuild models.
No index/protocol correctness fix was needed and no research-scale CTest was added.

- Final Release documented build/full CTest: **21/21 passed**, **10.18s**.
- Final Debug documented preset build/full CTest: **21/21 passed**, **73.19s**.
- All measured runtime/configuration hashes remained unchanged. Newly added late
  diagnostic plans are separately hashed; test/docs/chart edits do not change them.
- git diff --check passed. Generated binaries/CSVs/logs/charts and the pre-existing
  literature DOCX are excluded from the checkpoint.

## Q-R. Reproducibility and remaining limitations

71 successful final children: 18 profile calibrations, two G2, six initial G5,
three shapes, twenty G4, four scales, eight arrival controls, nine refinements and
one write-only reverse diagnostic. Intended cancellation is a valid measured outcome
when exact state/cleanup checks pass. No final twenty-repetition sweep was executed.

Ignored local evidence: build/research_pilots_20261014_53f480b/. Each category has
its exact plan, commands/configuration, exit statuses, source label, metadata and
raw CSVs. runtime_hashes_final.json records measured runtime/binary and original
pilot-plan hashes. main_analysis.json, refinement_analysis.json and
reverse_write_only_analysis.json retain validated summaries and full windows.
The earlier runtime_hashes.json/early_analysis.json are preserved as earlier audit
snapshots and are not the final hash authority. Companion script analysis creates
fresh files and does not launch experiments. Plotting is optional, outside timing.
The Git checkpoint hash is supplied in the final report rather than fabricated
inside a self-referential committed document.

Remaining: sampling does not eliminate overhead or per-request record storage;
1ms nominal polling can alias model/replay phases; short reverse migrations lack
trajectory/capacity coverage; finite arrival traces cannot prove stationary stability;
PGM dirty-model/quadratic work and incremental B+Tree construction confound generic
family claims; input key ownership omits same-key multi-client contention; primary
scale is prototype-sized; OS memory includes harness/oracle buffers; no exact allocator
attribution, allocation-failure campaign, race-detector proof or natural controller
benefit study was completed. Publication performance-benefit claims also require
matched fixed/synchronous controls on these exact traces. Prepare/model optimization,
controller retuning, larger scalability and full research sweeps remain separate work.
