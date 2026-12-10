# Opt-in cost-aware migration

`OnlineMigrationController` is the extension point. `WorkloadAnalyzer` supplies completed-operation counts, and the controller already owns preference persistence, start/cancellation commands, and decision records. The older synchronous `AdaptivePolicy` remains a separate baseline. The counts-only online policy remains the default. This implementation adds an optional policy configuration to the existing controller and uses `OnlineAdaptiveIndex` for all migration work. Snapshot capture, ordered replay, readiness, cutover, reader drain and resource guards retain their existing behavior.

## Engineering model

Let the completed observation window contain counts `n_i` for point, range, insert-or-overwrite, and delete. A service table supplies a center `c_i` and uncertainty allowance `u_i` in ns/op. Each backend uses a separate table for read-only, light-mutation (below 10%) or heavy-mutation work. The nearest available calibration size within a factor of two supplies a row. Missing operation samples, invalid numbers and unsupported size domains cause a hold. Insert-or-overwrite uses an overwrite calibration for this study; deployment must supply representative calibration for new inserts.

```text
active_lower    = sum(n_i × max(0, active_c_i − active_u_i)) / n
target_upper    = sum(n_i × (target_c_i + target_u_i)) / n
savings_ns      = configured_horizon_ops × (active_lower − target_upper)
mutation_rate   = configured_offer_ops_per_s × observed_write_fraction
replay_load     = mutation_rate × estimated_replay_ns_per_write / 1e9
fixed_ns        = entries × (construction_ns_per_entry + preparation_ns_per_entry) + overhead_ns
migration_ns    = fixed_ns / (1 − replay_load) × prior_failure_multiplier
projected_writes = mutation_rate × migration_ns / 1e9
reserved_bytes  = entries × calibrated_policy_reservation + 192 × projected_writes
net_ns          = savings_ns − migration_ns
```

The dataset count and workload composition are observed. Horizon, offered rate, per-record reservation and ceilings are configured. Service, stage durations and replay cost are estimates from independent measurements. Prior guard termination or failure on the same edge doubles the estimate while that terminal status remains visible. A replay-load forecast at or above 0.8 is rejected. The calculation is a diagnostic heuristic, and the allowance is not a statistical guarantee. Subtracting wall migration cost from the forecast cumulative foreground service saving is a conservative decision charge. Migration can overlap foreground work, so the score is not a prediction of observed response-time difference.

The controller requires a minimum observation window and calibrated samples for each operation present. The candidate must exceed a configured net-benefit threshold, fit the time, pending-mutation and temporary byte reservations, and remain preferred for the configured number of windows. Cooldown applies after an action. Neither the reserve-per-entry number nor the process-memory telemetry is an intrinsic memory estimate. During an unpublished migration, the controller cancels only if the source's upper service estimate beats the candidate's lower estimate by a configured margin. Missing evidence keeps the current state. Core cutover remains authoritative if the cancellation race is lost.

## Calibration and records

Calibration used seeds 10400–10402 at 768 and 2,048 keys, with fixed backends and explicit migration arms. Centers are medians of per-seed operation means. The allowance is the larger of 10% of the center and the largest observed seed deviation. Edge coefficients use conservative maxima of recorded stage estimates. The loader retains absent delete estimates as unavailable. An edge with no replay samples stays unscored. Terminal status and the separate migration ledger identify actual results. The configured 4,096-operation horizon exceeds some evaluation phases and is held constant even near the end of a run.

Decision CSV rows contain the observation number, backend pair, counts, size, horizon, cost terms, temporary reservation, action and reason. Zero samples are explicitly distinguishable from zero costs. Stage and authority records permit joining accepted decisions to their observed migration outcomes. Rejected opportunities are windows in which no start occurred, not proven avoided waste. No future input is used by the controller.

[Policy source](../src/adaptive/MigrationCostPolicy.cpp) · [Controller source](../src/adaptive/OnlineMigrationController.cpp) · [Frozen binary calibration](../configs/binary_cost_calibration.txt)
