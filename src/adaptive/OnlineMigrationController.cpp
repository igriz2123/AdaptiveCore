#include "OnlineMigrationController.h"

#include <stdexcept>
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
    std::lock_guard<std::mutex> lock(mutex_);
    ++operations_;
    // Counts only: no per-key map allocation or per-request event logging.
    analyzer_.record(operation);
    if (!analyzer_.window_complete()) return;
    const auto workload = analyzer_.snapshot();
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
    events_.push_back(std::move(event)); // Reserve history before issuing a command.
    auto& decision = events_.back();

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
