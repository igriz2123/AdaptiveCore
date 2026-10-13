# Research workload and pilot interface

This milestone freezes generator semantics and explicit numeric pilot configurations.
It does not execute the proposed publication matrix. OnlineAdaptiveIndex,
OnlineMigrationController, native index semantics, checked mode, WorkloadTrace and
ProcessResources remain unchanged. The user explicitly authorized a narrow,
backward-compatible timing extension to the existing performance runner.

## Workload schema

Configurations are JSON plans in configs/research_pilots/. Each has schema_version,
purpose (pilot or calibration), complete defaults.workload/defaults.execution, and
named cases containing explicit overrides. Expansion records the complete arguments
and configuration in a fresh-process manifest. Unknown keys are rejected.

| Workload field | Meaning |
|---|---|
| initial-size, operations | Initial logical population and finite trace length |
| clients | 1 or 4; must match generator key ownership and runner assignment |
| rate | Offered operations/second, independent of index completion |
| reads-bps, ranges-bps | Point/range operation fractions in basis points |
| inserts-bps | Insertion of an absent key, including reinsert where enabled |
| overwrites-bps | Update of a live key |
| deletes-bps | Successful deletion of a live key |
| failed-deletes-bps | Deletion of a reserved absent key |
| value-bytes | Exact byte length of every initial/insert/overwrite value |
| hit-bps | Requested point hit probability; realized deterministic counts recorded |
| selectivity-bps | Nominal range width relative to initial integer key domain |
| seed | mt19937 seed; generator/version and trace fingerprint also recorded |
| reuse-deleted | Reuse deleted keys for absent-key inserts before allocating new keys |
| prefix-operations, prefix-*-bps | Optional numeric first phase; normal weights define the remaining phase |

The six operation weights sum to 10,000; successful mutation fraction is the sum
of inserts/overwrites/successful deletes. Conditional fractions among successful
mutations are also exported. A prefix has the same six-weight validation. Operation
counts use largest-remainder allocation independently per phase, then a specified
Fisher-Yates permutation using mt19937 modulo arithmetic. The generator does not
depend on implementation-defined std::shuffle/uniform_int_distribution behavior.
Rounding changes realized fractions slightly for short traces; exact counts persist.

Initial keys are 0..N-1. All mutation keys belong to one client by key modulo client
count; operations are assigned by position modulo the same count. Each client's FIFO
preserves its dependencies, so requested overwrites and successful deletes remain
those mutation types under cross-client interleavings. Lookup selection is pseudo-
uniform modulo RNG output over the owning client's current live-key pool. Reserved
negative keys are misses/failed deletes and never insertion keys. The supported
distribution is recorded as PseudoUniformModuloOwnedLiveKeys, not Zipf or a general
distribution experiment. New unique keys increase by client count; deleted-key reuse
is LIFO. Insert-dominated mixes can grow the population, with peak/final logical size
reported. Values are deterministic lowercase byte strings, not a variable-size mix.

Range bounds use a nominal initial-domain width with an inclusive upper endpoint,
not an exact current-population selectivity guarantee. Concurrent range results can
change with other clients' mutations. Pilots use ranges-bps=0 to isolate migration
and mutation mechanics; this is not a range-performance evaluation. Point hit/miss
counts are computed during preparation and remain deterministic by key ownership.

Every child writes research_workload.csv with requested overall composition (phase-
length weighted), exact generated counts, hit/miss counts, value size, key distribution,
initial/peak/final population, seed and fingerprint. research_phases.csv records each
phase's exact ID bounds and numeric weights. Metadata is checked against the expanded
configuration and actual post-run mutation classification. Existing WorkloadTrace
preparation still constructs its oracle before timing; its representation is unchanged.

## Measurement profiles

Latency profile: full per-request start/API-return/completion timing; telemetry and
resource polling/endpoints off. It measures all foreground p50/p95/p99 and queue,
service, response latency. Its overhead must accompany its results.

Convergence profile: exact completion/mutation/replay event counts and timestamps,
common windows, stage/status diagnostics and OS resource endpoints remain. Start
timing/latency CSV/percentile aggregation use deterministic sampled operation IDs.
Sampling applies SplitMix64 to operation ID XOR (seed << 32), selects hash modulo
stride == 0, and records the rule/stride/actual count. It avoids the client bias of
sampling every kth ID when client assignment also uses modulo arithmetic.

Unsampled requests still execute and validate once; their start/latency fields are
not fabricated. A sampled operations CSV contains only selected rows; exact counts
come from the full in-memory record set. No samples means blank latency summaries.
Full instrumentation remains selectable as profile=full with stride 1. Bare direct
execution is calibration only. New performance CSVs use schema version 2; previous
checked schemas and saved schema-1 outputs remain untouched and readable.

Reduced-profile admission timestamps are unavailable. AdmittedCount, ActiveRequests,
OfferedNotAdmitted and DispatchedNotStarted are blank, with
AdmissionTimestampsComplete=false. OfferedNotCompleted and DispatchedNotCompleted
are exact cumulative outstanding counts, including up to clients active requests;
they are not labelled as queue-only counts. Scheduled mode keeps all producer
scheduled/dispatch times. Unlimited mode has no independent offered arrivals; for
unsampled requests its conventional arrival counters use completion time and cannot
support an offered-load claim. Primary research runs are scheduled.

Latency samples still obey response = queue + service. Scheduler-lateness summaries
in a sampled profile are sampled too; their sample count is explicit. Source mutation
API-return and completion remain distinct clocks, preserving event definitions.
Sampling reduces start clocks, latency formatting/sorting and storage writes; it
cannot eliminate completion/mutation clocks required for exact window accounting.

## Source-rate and convergence semantics

LambdaMutationsPerSecond counts all successful foreground mutation API returns.
SourceLambdaMutationsPerSecond counts only mutations captured by an active migration.
After timing, the validated actual write journal reconstructs successful logical
mutation sequences and matches each to its terminal snapshot/source sequence bounds.
Each migration's classified count must equal its core CapturedMutations. This adds
no foreground sequence query or protocol change and excludes post-cutover writes.

Source lambda, total lambda and replay mu use the same half-open bins and actual
partial-window widths. Mu includes private work later cancelled. The API-return
timestamp may occur slightly after source linearization; replay callbacks can happen
before that foreground thread records return time. These are measurement events,
not a formal instantaneous arrival/service model. Lambda < mu is not a proof.
Polling supplies lag, pending, detached-unapplied, logical bytes and model counter
trajectories with read-span/lateness metadata. Short phases may be missed. Stage
timings reuse core boundaries; initial PGM model construction is inside BuildNs,
whereas ModelPrepareNs measures later explicit preparation calls. Exact preparation
subinterval boundaries, ready dwell and separate cancellation worker-stop time are
unavailable with the locked core. Do not manufacture them from aggregate timings.

## Reversal mechanism pilots

G4 is a one-client, stage-controlled mechanism driver using only existing APIs/hooks.
Its two numeric phases share one trace for enabled/disabled trials within a direction.
For B+Tree -> PGM: prefix 80% reads/20% overwrites, then 5% reads/95% mutations.
For PGM -> B+Tree: prefix 5% reads/95% mutations, then 90% reads/10% overwrites.
Reversal occurs after prefix operation 128; 256 total operations are used.

Worker holds select snapshot progress after its first partial batch, first positive
construction checkpoint, replay application 8, floor(0.75*captured-prefix mutations),
or ReadyToCutover. Catch-up/ready pilots first accumulate the identical prefix while
construction is held. PGM's first positive small-population checkpoint may have all
entries copied but model construction unfinished; the count is reported. Later replay
is a percentage of actual captured work, not a guessed queue size.

Enabled calls cancel_migration; disabled suppresses only that explicit reversal call.
Normal backlog/deadline/failure safeguards remain. Source authority, publication
state, partial work, retained byte estimates, terminal cleanup, exact final state,
an immediate subsequent migration and destructor join are verified. Request-to-core-
cleanup latency is available; observed terminal-return time includes foreground tail
execution and is an upper bound. Separate worker-stop time is blank. Post-decision
foreground latency includes execution during/after cleanup, not an asserted exact
cleanup-only interval. CPU/memory cover initialization, both migrations and validation.

The handshakes deliberately change migration timings. G4 mechanism outcomes must
not be presented as naturally timed controller behavior, cancellation throughput
benefits or stop-the-world-free tail latency under an uncontrolled workload.

## Running pilots and protecting scope

```powershell
python scripts/run_research_pilots.py --executable build/AdaptiveCoreResearchPilot.exe --plan configs/research_pilots/g2.json --output build/fresh-g2-pilot --source-label YOUR_CHECKPOINT
python scripts/analyze_research_pilots.py build/fresh-g2-pilot --output build/fresh-g2-summary.json
```

Children run serially with shell=False, fresh directories, captured exit statuses,
timeouts and exact metadata/schema/final-state validation. The wrapper rejects
purpose=final and plans over 64 cases. scripts/make_research_pilot_plans.py regenerates
only pilot/calibration configurations into a fresh directory and never executes them.
The final proposed publication matrix is a separate frozen specification, not an
automatic launch path. Measured findings and decisions are in RESEARCH_PILOT_RESULTS.md.
