#pragma once

#include "WorkloadAnalyzer.h"
#include "../migration/OnlineAdaptiveIndex.h"

#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

enum class OnlineFamilyRecommendation { Hold, BPlusTree, PGM };
enum class OnlineMigrationAction {
    NoAction, StartMigration, RequestCancellation,
    SuppressedByCooldown, SuppressedByLifecycle
};

struct OnlineControllerOptions {
    std::size_t window_size = 64;
    std::size_t persistence_windows = 2; // One disables persistence filtering.
    std::size_t cooldown_windows = 2; // Zero disables cooldown.
    // Test-only coordination before a start/cancel API call, outside index locks.
    // Runs with the controller mutex held: must not re-enter the controller.
    std::function<void(OnlineMigrationAction)> on_before_action;
    // Experimental ablation only: suppress workload-reversal cancellation.
    // Core backlog/deadline/failure safeguards are independent and unchanged.
    bool workload_reversal_cancellation = true;
};

struct OnlineControllerDecision {
    std::size_t window_number = 0;
    std::size_t operation_number = 0; // Serialized observation count, not a mutation version.
    IndexChoice active_family = IndexChoice::BPlusTree;
    MigrationState migration_state = MigrationState::Idle;
    std::optional<IndexChoice> migration_target;
    bool cutover_committed = false;
    WorkloadSnapshot workload;
    OnlineFamilyRecommendation recommendation = OnlineFamilyRecommendation::Hold;
    OnlineMigrationAction action = OnlineMigrationAction::NoAction;
    std::string reason;
};

// Optional control-plane companion, not an Index or a migration implementation.
// Call observe after a completed request; the index must outlive the controller.
// Use one controller per index. Do not call observe from migration worker hooks.
class OnlineMigrationController {
public:
    explicit OnlineMigrationController(OnlineAdaptiveIndex& index,
                                       OnlineControllerOptions options = {});
    void observe(OperationType operation);
    WorkloadSnapshot current_window() const;
    std::vector<OnlineControllerDecision> decision_events() const;

    // Counts-only policy: >=10% writes or strictly dominant ranges -> B+Tree;
    // >=80% point reads, <=2% writes, points > ranges -> PGM; otherwise Hold.
    static OnlineFamilyRecommendation recommend(const WorkloadSnapshot& workload);

private:
    void decide(const WorkloadSnapshot& workload);

    OnlineAdaptiveIndex& index_;
    OnlineControllerOptions options_;
    mutable std::mutex mutex_;
    WorkloadAnalyzer analyzer_; // Never exposed or accessed without mutex_.
    std::size_t operations_ = 0;
    std::size_t windows_ = 0;
    OnlineFamilyRecommendation previous_ = OnlineFamilyRecommendation::Hold;
    std::size_t persistence_ = 0;
    std::optional<std::size_t> last_action_window_;
    bool cancellation_requested_ = false;
    std::vector<OnlineControllerDecision> events_;
};
