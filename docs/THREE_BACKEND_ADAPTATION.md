# Opt-in automatic selection across three backends

The default `OnlineMigrationController` still uses its original count thresholds and its original B+Tree and educational PGM choices. `PerformanceControl::CostAware` keeps the two-choice policy. `PerformanceControl::CostAwareThree` and `--control cost-three` also score Official Dynamic PGM when the adapter is built. Each mode issues at most one migration request at a time through `OnlineAdaptiveIndex`. The migration state machine, capture, replay, readiness, cutover, and reclamation use the existing implementation.

## Eligibility and ranking

| Backend | Availability and compatibility | Model instrumentation |
|---|---|---|
| B+Tree | Always available. Supports the `int` domain, point, range, insert/overwrite, and erase. | No learned model. |
| Educational PGM | Always available. Supports the same operations and key type. | Separate preparation, optional model byte and rebuild counters. |
| Official Dynamic PGM | Requires `ADAPTIVECORE_ENABLE_OFFICIAL_PGM=ON`. The adapter widens the full `int` domain to `int64_t` so upstream's maximum-key sentinel cannot collide. Point, range, insert/overwrite, and erase are supported by the existing adapter. | Upstream model work can occur inside construction and mutation calls. No comparable rebuild count or model-memory estimate is exposed. |

The three-choice controller emits an explicit unavailable score for Official Dynamic PGM in an OFF build, excludes it from ranking, and continues scoring the available alternative. A candidate also needs calibrated estimates for each operation observed, a representative size class, a directional migration cost, valid numeric inputs, and an acceptable predicted replay load. The same temporary-byte, pending-mutation and time ceilings as the binary cost policy apply. Model work affects the score through its measured construction, preparation or replay coefficient. A missing estimate prevents a start. An unavailable backend is excluded before any construction.

The engine computes conservative net benefit in nanoseconds as configured horizon in operations times the active lower service estimate minus the target upper estimate in ns/op, less predicted migration ns. The configured horizon is 4,096 operations in the study. Each eligible candidate must independently clear the threshold. The controller chooses the highest net benefit, with exact ties resolved in B+Tree, educational PGM, Official Dynamic PGM order. If no candidate clears the requirements, the current generation stays authoritative. Persistence applies to the identity of the winning candidate. Cooldown applies after starting or requesting cancellation. [Cost equations and model assumptions](COST_AWARE_MIGRATION_CONTROLLER.md)

During an unpublished attempt the controller assesses the current target using observed completed-operation counts. It may cancel when the source's pessimistic service estimate beats the target's optimistic forecast by the configured margin. It does not try to launch a second candidate during this attempt. Once published the target stays authoritative while old readers drain. Failure and guard termination leave the original source available for subsequent decisions, with the existing penalty for the same edge while the adverse terminal record is visible.

## Evidence and examples

Decision rows record active and candidate names, operation counts, decision action, both service estimates, projected size and log memory, migration and net cost, and per-candidate rationale. The run metadata carries the hard backlog and deadline limits. Accepted starts join to terminal events by their order and source/target identities. OS working set and private commit are reported separately from projected migration reservations.

Controlled tests give the target of each edge a measured-cost fixture that clears the threshold. They check that the controller starts the attempt, source authority persists while building, three writes replay in sequence, a retained lease reads the old generation after publication, reclamation completes, and final point and range results match. A separate reversal cancels an official-target attempt and restarts after cooldown. The OFF tests verify official exclusion and educational fallback. The ON tests exercise deterministic tie-breaking. These are bounded controlled histories. [Controller tests](../tests/OnlineMigrationControllerTests.cpp)

[Decision implementation](../src/adaptive/OnlineMigrationController.cpp) · [Backend registry](../src/migration/MigrationBackend.cpp) · [Official adapter](../src/index/OfficialDynamicPGMIndex.cpp) · [Frozen cost table](../configs/three_cost_calibration.txt) · [Evaluation results](THREE_BACKEND_ADAPTATION_RESULTS.md)
