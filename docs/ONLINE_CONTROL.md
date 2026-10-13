# Workload-driven online migration control

Milestone: 2026-10-13. This is deterministic control integration, not a performance
experiment, cost-optimal selector or statistical drift detector. Selection is
not claimed as research novelty.

## Composition and observation

`src/adaptive/OnlineMigrationController.*` is an optional control-plane companion
holding a non-owning reference to an `OnlineAdaptiveIndex`. It is not an index
implementation and contains no snapshot, replay, publication or reclamation code.
The index must outlive the controller. Use one controller per index.

The existing `WorkloadAnalyzer`, `WorkloadSnapshot`, `OperationType` and binary
members of `IndexChoice` are reused unchanged. The old three-way `AdaptivePolicy`
and synchronous `AdaptiveIndex` are unchanged. No prior binary selector existed.

Call `observe` exactly once after each completed request you want counted:

```cpp
OnlineAdaptiveIndex index(IndexChoice::BPlusTree);
OnlineMigrationController controller(index);
auto value = index.find(42);
controller.observe(OperationType::PointLookup);
index.insert(42, "new value");
controller.observe(OperationType::Insert);
bool removed = index.erase(7);
controller.observe(OperationType::Delete); // Includes unsuccessful deletes.
auto entries = index.range(0, 100);
controller.observe(OperationType::RangeQuery);
```

Include both headers when using this example. Link `AdaptiveCoreOnlineControl`.
No automatic observation is injected into the index API. Initial population and
verification probes can therefore be excluded deliberately. `size` is not a
policy observation. Operations that throw are not automatically observed. The
observation count is not a mutation sequence or a linearization timestamp.

`observe`, `current_window` and `decision_events` all acquire the controller's
own mutex. The unsynchronized analyzer remains private and every access is
protected. Counts-only recording avoids the analyzer's key-frequency map. There
is no per-request event, key tracing or timestamp capture; one decision is stored
per completed window. Decision history grows with the number of windows.

Concurrent observation order is the order in which callers acquire this mutex.
The rules are deterministic for that order; different concurrent schedules can
place observations in different windows. The request itself completes outside
the controller lock. Window evaluation and start/cancel commands are serialized
under it and can briefly delay another observer.

Manual migration APIs continue to work without a controller. An attached idle
or Hold controller does not alter manual requests. Use a single control owner:
do not concurrently operate competing manual/automatic controllers. Status and
commands are separate public API calls, not a transaction across arbitrary
external lifecycle commands. Callers must coordinate deliberate manual control.
Do not call `observe` from migration worker hooks, where starting/joining another
worker would violate the migration API's hook restrictions.

## Exact binary policy

Only completed windows are evaluated. Let N be operation count, P point reads,
R range operations and W inserts plus delete attempts. Evaluation order is:

1. Empty snapshot: Hold.
2. W/N >= 0.10, or R > P and R > W: recommend B+Tree.
3. Otherwise, P/N >= 0.80, W/N <= 0.02 and P > R: recommend PGM.
4. Otherwise: Hold.

Threshold endpoints are inclusive. Range dominance is strict; ties alone do not
recommend B+Tree. Reads include misses. Writes include upserts and absent deletes
as workload activity, independently of successful logical mutation sequencing.
Key distributions, hit rate and range selectivity are not policy inputs.
`recommend` is a stateless counts-based calculation; it never returns Hash.
These fixed thresholds are an explainable initial heuristic, not measured optimal
settings. The binary policy is separate from the old three-way policy.

## Stability and lifecycle flow

Defaults: window size 64, preference persistence two consecutive completed
windows, cooldown two completed windows between accepted start/cancel actions.
Set persistence to one and cooldown to zero to disable those start filters.
Window size and persistence must be positive; cooldown may be zero.

Hold resets the preference streak and issues no command. A changed recommendation
begins a new streak. Successful commands record the current window number. A new
start is eligible when `current_window - last_action_window >= cooldown_windows`;
the first start has no previous-command cooldown. Thus cooldown two suppresses
the immediately following window and permits the next. Windows continue counting
during migration. Recommendation and action are recorded separately.

- No migration, desired already active: NoAction.
- No migration, different desired, insufficient persistence: NoAction with reason.
- No migration, persistent different desired, cooldown active: SuppressedByCooldown.
- Eligible different desired: call the existing `start_migration` API.
- Pre-publication migration toward desired: SuppressedByLifecycle; no duplicate start.
- Pre-publication migration away from desired: request cancellation.
- Repeated source preference after accepted cancellation: SuppressedByLifecycle.
- Committed publication with old readers draining: SuppressedByLifecycle; no rollback
  or reverse start until a later completed window observes a terminal state.

Reversal cancellation bypasses start persistence and cooldown: one unambiguous
return to the authoritative source can discard an obsolete private candidate.
It does not immediately initiate a reverse build. Restart must pass the ordinary
start filters, limiting repeated commands after noise.

The controller derives the active family from one gate-protected migration-status
snapshot: source before publication, target after `cutover_committed`. It does not
combine separate status/current-choice reads across a possible cutover.
The accepted-cancellation latch prevents repeat requests. It resets at a terminal
observation or a fresh migration's empty reason, including manual restart without
an intervening terminal observation. This relies on the current migration API
clearing status/reason on start and retaining a reason for accepted cancellation.

If publication wins between the decision snapshot and `cancel_migration`, the
API returns false. Record SuppressedByLifecycle and accept publication. A future
completed window may request migration in the other direction after drain.
Rejected start requests similarly record lifecycle suppression. No command
changes user-visible data or attempts rollback.

## Events and verification

Each event includes window number, cumulative observation count, observed active
family, migration state, optional in-flight target, cutover flag, workload snapshot,
recommendation, action and reason. State fields describe the decision snapshot
before the command. Action describes whether a command was accepted, suppressed
or unnecessary; the reason records a lost lifecycle race. A completed historical
migration does not appear as a current target.

`on_before_action` is an optional test-only handshake before start/cancel. It runs
with the controller mutex held but outside index locks. Do not re-enter controller
methods or block indefinitely from it. Leave it unset outside coordinated tests.

`OnlineMigrationControllerTests` covers all eight required control scenarios,
both reversal directions, a deterministic lost-publication cancellation race,
post-publication drain suppression, manual APIs, exact threshold boundaries,
invalid options and concurrent observation/getter access. Existing migration
tests are unchanged. Tests do not use sleeps to choose publication outcomes.

Not established here: race-detector coverage, performance benefit, optimal policy
thresholds, byte-accurate memory, convergence under load, or matched four-way
evaluation. Those remain separate milestones.
