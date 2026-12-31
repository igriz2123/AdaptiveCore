#include "OnlineMigrationController.h"
#include "../migration/MigrationBackend.h"

#include <stdexcept>
#include <cmath>
#include <utility>

namespace {
bool terminal(MigrationState state) {
    return state == MigrationState::Idle || state == MigrationState::Completed ||
           state == MigrationState::Cancelled || state == MigrationState::Failed;
}
}

OnlineMigrationController::OnlineMigrationController(OnlineAdaptiveIndex& index,
                                                     OnlineControllerOptions options)
    : index_(index), options_(std::move(options)), analyzer_(options_.window_size) {
    if (options_.persistence_windows == 0)
        throw std::invalid_argument("Preference persistence must be at least one window");
    if (options_.admission && !options_.cost) throw std::invalid_argument("Admission requires a benefit model");
    if (options_.drift) {
        if (!options_.cost || options_.drift->minimum_operations > options_.window_size)
            throw std::invalid_argument("Drift control requires cost estimates and a sufficient window");
        drift_.emplace(*options_.drift);
    }
}

OnlineFamilyRecommendation OnlineMigrationController::recommend(const WorkloadSnapshot& workload) {
    if (workload.total_operations == 0) return OnlineFamilyRecommendation::Hold;
    const auto writes = workload.inserts + workload.deletes;
    const auto total = static_cast<double>(workload.total_operations);
    const double write_ratio = static_cast<double>(writes) / total;
    const double point_ratio = static_cast<double>(workload.point_lookups) / total;
    if (write_ratio >= 0.10 ||
        (workload.range_queries > workload.point_lookups && workload.range_queries > writes))
        return OnlineFamilyRecommendation::BPlusTree;
    if (point_ratio >= 0.80 && write_ratio <= 0.02 && workload.point_lookups > workload.range_queries)
        return OnlineFamilyRecommendation::PGM;
    return OnlineFamilyRecommendation::Hold;
}

void OnlineMigrationController::observe(OperationType operation) {
    observe_request(operation, std::nullopt);
}

void OnlineMigrationController::observe(OperationType operation, int key) {
    observe_request(operation, key);
}

void OnlineMigrationController::observe(OperationType operation, int key, bool mutation_succeeded) {
    observe_request(operation, key, mutation_succeeded);
}

void OnlineMigrationController::observe_request(OperationType operation, const std::optional<int>& key,
                                               std::optional<bool> mutation_succeeded) {
    std::lock_guard<std::mutex> lock(mutex_);
    ++operations_;
    // Counts only: no per-key map allocation or per-request event logging.
    if (drift_ && key) analyzer_.record(operation, *key);
    else analyzer_.record(operation);
    if (options_.admission && mutation_succeeded.has_value()) {
        ++known_;
        successful_ += *mutation_succeeded;
    }
    if (!analyzer_.window_complete()) return;
    const auto workload = analyzer_.snapshot();
    if (options_.admission) {
        const auto now = std::chrono::steady_clock::now();
        mutation_rate_.reset();
        if (window_start_ && known_ == workload.total_operations) {
            const auto seconds = std::chrono::duration<double>(now - *window_start_).count();
            if (seconds > 0) mutation_rate_ = successful_ / seconds;
        }
        window_start_ = now;
        successful_ = known_ = 0;
    }
    analyzer_.reset_window();
    ++windows_;
    decide(workload);
}

WorkloadSnapshot OnlineMigrationController::current_window() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return analyzer_.snapshot();
}

std::vector<OnlineControllerDecision> OnlineMigrationController::decision_events() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return events_;
}

void OnlineMigrationController::decide(const WorkloadSnapshot& workload) {
    const auto recommendation = recommend(workload);
    if (recommendation == OnlineFamilyRecommendation::Hold) persistence_ = 0;
    else if (recommendation != previous_) persistence_ = 1;
    else if (persistence_ < options_.persistence_windows) ++persistence_;
    previous_ = recommendation;

    // Derive active family from ONE gate-protected status snapshot. Calling
    // current_choice separately could combine observations from opposite sides
    // of publication. Before publication source is authoritative, afterward target is.
    const auto status = index_.migration_status();
    const bool in_flight = !terminal(status.state);
    const auto active = status.cutover_committed ? status.target : status.source;
    // A fresh migration clears reason; this also handles a manual restart without
    // intervening observations of the old terminal state.
    if (!in_flight || status.reason.empty()) cancellation_requested_ = false;

    OnlineControllerDecision event;
    event.window_number = windows_;
    event.operation_number = operations_;
    event.active_family = active;
    event.migration_state = status.state;
    if (in_flight) event.migration_target = status.target;
    event.cutover_committed = status.cutover_committed;
    event.workload = workload;
    event.recommendation = recommendation;
    if (drift_) {
        const auto before = std::chrono::steady_clock::now();
        event.drift = drift_->observe(workload);
        event.drift_compute_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - before).count();
    }
    events_.push_back(std::move(event)); // Reserve history before issuing a command.
    auto& decision = events_.back();

    if (options_.cost) {
        decide_cost(decision, status);
        return;
    }
    if (recommendation == OnlineFamilyRecommendation::Hold) {
        decision.reason = "ambiguous operation mix; hold";
        return;
    }
    const auto desired = recommendation == OnlineFamilyRecommendation::PGM
        ? IndexChoice::PGM : IndexChoice::BPlusTree;
    if (in_flight) {
        if (status.cutover_committed) {
            decision.action = OnlineMigrationAction::SuppressedByLifecycle;
            decision.reason = "publication committed; wait for reader drain, never roll back";
        } else if (desired == status.target) {
            decision.action = OnlineMigrationAction::SuppressedByLifecycle;
            decision.reason = "equivalent migration already active";
        } else if (cancellation_requested_) {
            decision.action = OnlineMigrationAction::SuppressedByLifecycle;
            decision.reason = "cancellation already requested";
        } else if (!options_.workload_reversal_cancellation) {
            decision.action = OnlineMigrationAction::SuppressedByLifecycle;
            decision.reason = "workload-reversal cancellation disabled by ablation";
        } else {
            // Reversal cancellation bypasses start persistence/cooldown. Those
            // filters must not keep an obsolete private candidate running.
            if (options_.on_before_action)
                options_.on_before_action(OnlineMigrationAction::RequestCancellation);
            if (index_.cancel_migration()) {
                cancellation_requested_ = true;
                last_action_window_ = windows_;
                decision.action = OnlineMigrationAction::RequestCancellation;
                decision.reason = "workload returned to authoritative source";
            } else {
                decision.action = OnlineMigrationAction::SuppressedByLifecycle;
                decision.reason = "cancellation lost lifecycle/publication race; no rollback";
            }
        }
        return;
    }
    if (desired == active) {
        decision.reason = "recommended family already authoritative";
        return;
    }
    if (persistence_ < options_.persistence_windows) {
        decision.reason = "preference persistence not met";
        return;
    }
    if (last_action_window_ && windows_ - *last_action_window_ < options_.cooldown_windows) {
        decision.action = OnlineMigrationAction::SuppressedByCooldown;
        decision.reason = "start cooldown not elapsed";
        return;
    }
    if (options_.on_before_action)
        options_.on_before_action(OnlineMigrationAction::StartMigration);
    if (index_.start_migration(desired)) {
        last_action_window_ = windows_;
        cancellation_requested_ = false;
        decision.action = OnlineMigrationAction::StartMigration;
        decision.reason = "persistent preference differs from authoritative family";
    } else {
        decision.action = OnlineMigrationAction::SuppressedByLifecycle;
        decision.reason = "start rejected after active family/lifecycle changed";
    }
}

void OnlineMigrationController::decide_cost(OnlineControllerDecision& event, const OnlineMigrationStatus& status) {
    const auto& cost = *options_.cost;
    event.estimated_horizon = cost.horizon_operations;
    event.resource_budget_bytes = cost.temporary_budget_bytes;
    event.observed_entries = index_.size();
    if (terminal(status.state) && status.state != MigrationState::Idle)
        event.observed_migration_ns = status.total_time.count();
    const auto active = event.active_family;
    const bool guarded = status.state == MigrationState::Cancelled && status.reason != "explicit cancellation";
    const bool adverse = guarded || status.state == MigrationState::Failed;
    // This order also determines the winner of an exact net benefit tie.
    for (const auto candidate : {IndexChoice::BPlusTree, IndexChoice::PGM, IndexChoice::OfficialDynamicPGM}) {
        if (candidate == active || (candidate == IndexChoice::OfficialDynamicPGM && !cost.include_official)) continue;
        if (migration_backend_available(candidate)) {
            event.scores.push_back(score_migration(cost, active, candidate, event.workload,
                                                    *event.observed_entries, adverse && candidate == status.target));
        } else {
            MigrationCostScore unavailable{};
            unavailable.target = candidate;
            unavailable.reason = "backend unavailable in this build";
            event.scores.push_back(std::move(unavailable));
        }
    }
    if (!terminal(status.state)) {
        cost_previous_.reset();
        cost_persistence_ = 0;
        event.action = OnlineMigrationAction::SuppressedByLifecycle;
        event.reason = "continue current migration";
        if (status.cutover_committed) { event.reason = "published; drain old readers"; return; }
        if (cancellation_requested_ || !options_.workload_reversal_cancellation) return;
        const auto stay = forecast_service(cost, active, event.workload, *event.observed_entries, true);
        const auto finish = forecast_service(cost, status.target, event.workload, *event.observed_entries, false);
        if (!stay || !finish || !std::isfinite(cost.reversal_margin_ns_per_operation) ||
            cost.reversal_margin_ns_per_operation < 0 ||
            *finish - *stay <= cost.reversal_margin_ns_per_operation) return;
        if (options_.on_before_action) options_.on_before_action(OnlineMigrationAction::RequestCancellation);
        if (index_.cancel_migration()) {
            event.action = OnlineMigrationAction::RequestCancellation;
            event.reason = "conservative reversal favors the authoritative source";
            cancellation_requested_ = true;
            last_action_window_ = windows_;
        } else event.reason = "publication or lifecycle won cancellation race";
        return;
    }
    const MigrationCostScore* best = nullptr;
    if (event.drift && (!event.drift->ready || event.drift->pending || event.drift->confirmed)) {
        cost_previous_.reset();
        cost_persistence_ = 0;
        event.reason = !event.drift->ready ? "drift baseline warming" : "drift transition; restart preference persistence";
        return;
    }
    for (const auto& score : event.scores) {
        if (options_.admission) {
            auto admission = assess_admission(*options_.admission, active, score.target, *event.observed_entries,
                status.pending_mutations, mutation_rate_, score.net_ns, cost.minimum_net_ns, cost_persistence_,
                cost.horizon_operations);
            // Preserve explicit cost-model vetoes such as insufficient replay capacity.
            if (admission.outcome == AdmissionOutcome::Admit && !score.eligible)
                admission.outcome = AdmissionOutcome::Defer;
            event.admissions.emplace_back(score.target, admission);
            if (admission.outcome != AdmissionOutcome::Admit) continue;
        } else if (!score.eligible) continue;
        if (!best || *score.net_ns > *best->net_ns) best = &score;
    }
    if (!best) {
        cost_previous_.reset();
        cost_persistence_ = 0;
        event.reason = event.scores.empty() ? "no alternative candidate" : event.scores.size() == 1
            ? event.scores.front().reason : "no alternative meets cost and eligibility requirements";
        return;
    }
    event.selected = best->target;
    if (cost_previous_ != event.selected) {
        cost_previous_ = event.selected;
        cost_persistence_ = 1;
    } else if (cost_persistence_ < options_.persistence_windows) ++cost_persistence_;
    if (cost_persistence_ < options_.persistence_windows) {
        for (auto& item : event.admissions) if (item.first == *event.selected) item.second.outcome = AdmissionOutcome::Defer;
        event.reason = "cost preference persistence not met";
        return;
    }
    if (last_action_window_ && windows_ - *last_action_window_ < options_.cooldown_windows) {
        for (auto& item : event.admissions) if (item.first == *event.selected) item.second.outcome = AdmissionOutcome::Defer;
        event.action = OnlineMigrationAction::SuppressedByCooldown;
        event.reason = "start cooldown not elapsed";
        return;
    }
    if (options_.on_before_action) options_.on_before_action(OnlineMigrationAction::StartMigration);
    if (index_.start_migration(*event.selected)) {
        event.action = OnlineMigrationAction::StartMigration;
        event.reason = "persistent conservative net benefit";
        last_action_window_ = windows_;
    } else {
        event.action = OnlineMigrationAction::SuppressedByLifecycle;
        event.reason = "start rejected after lifecycle changed";
    }
}
