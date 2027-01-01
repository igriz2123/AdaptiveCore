#pragma once

#include "WorkloadAnalyzer.h"
#include "IndexChoice.h"
#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

// Service estimates per operation in ns. The range/mutation interaction is
// represented by separate calibrated profiles rather than extrapolating it.
struct ServiceEstimate {
    IndexChoice family;
    unsigned workload_class; // 0 light mutation, 1 heavy mutation, 2 read-only.
    std::array<double, 4> ns; // point, range, insert, delete
    std::array<double, 4> uncertainty_ns;
    std::array<std::size_t, 4> samples;
    std::size_t entries;
};

struct TransitionEstimate {
    IndexChoice source, target;
    double construction_ns_per_entry;
    double preparation_ns_per_entry;
    double replay_ns_per_mutation;
    double overhead_ns;
    double temporary_bytes_per_entry; // Configured reservation, not intrinsic bytes.
    std::size_t entries;
};

struct AdmissionEstimate {
    IndexChoice source, target;
    std::size_t entries;
    double snapshot_ns, construction_ns, preparation_ns, temporary_bytes_per_entry;
};

struct MigrationMemoryEstimate {
    IndexChoice source, target;
    std::size_t entries;
    double peak_bytes_per_entry;
};

struct MigrationMemoryBudget {
    std::vector<MigrationMemoryEstimate> estimates;
    std::size_t limit_bytes = 0;
};

enum class MemoryAdmissionOutcome { Admit, Hold, Defer, Reject };
const char* memory_admission_outcome_name(MemoryAdmissionOutcome);
struct MemoryAdmissionDecision {
    MemoryAdmissionOutcome outcome = MemoryAdmissionOutcome::Hold;
    std::optional<double> predicted_bytes;
};
MemoryAdmissionDecision assess_memory_budget(const MigrationMemoryBudget&, IndexChoice source, IndexChoice target,
    std::size_t entries, std::optional<double> projected_log_bytes, std::size_t currently_retained_bytes);

// The total and catch-up wall time are independently calibrated envelopes.
// Replay and preparation are nested diagnostics and are never added to them.
struct MigrationStageProfile {
    IndexChoice source, target;
    std::size_t entries;
    double snapshot_ns, build_ns, replay_ns, catchup_ns;
    std::optional<double> preparation_ns;
    double publication_ns, reader_drain_ns, reclamation_ns, total_ns;
};

using MigrationStageProfiles = std::vector<MigrationStageProfile>;
std::optional<MigrationStageProfile> estimate_migration_stages(const MigrationStageProfiles&,
    IndexChoice source, IndexChoice target, std::size_t entries);

struct MigrationAdmissionOptions {
    std::vector<AdmissionEstimate> estimates;
    MigrationStageProfiles stage_profiles;
    std::optional<MigrationMemoryBudget> event_memory_budget;
    double burst_multiplier = 1.5;
    std::size_t pending_limit = 4096;
    double memory_budget_bytes = 32 * 1024 * 1024;
    double estimated_bytes_per_mutation = 192;
};

enum class AdmissionOutcome { Admit, Defer, BacklogRisk, MemoryRisk, InsufficientBenefit, InsufficientEvidence };
const char* admission_outcome_name(AdmissionOutcome outcome);

struct MigrationAdmissionDecision {
    AdmissionOutcome outcome = AdmissionOutcome::InsufficientEvidence;
    std::optional<double> observed_mutations_per_second, projected_pending, projected_peak_pending, temporary_bytes;
    std::optional<double> snapshot_ns, construction_ns, preparation_ns, net_ns;
    std::optional<MemoryAdmissionDecision> memory;
    std::size_t pending = 0, persistence = 0, horizon = 0;
};

MigrationAdmissionDecision assess_admission(const MigrationAdmissionOptions&, IndexChoice source, IndexChoice target,
    std::size_t entries, std::size_t pending, std::optional<double> success_rate, std::optional<double> net_ns,
    double minimum_net_ns, std::size_t persistence, std::size_t horizon);

struct MigrationCostOptions {
    std::vector<ServiceEstimate> service;
    std::vector<TransitionEstimate> transitions;
    MigrationStageProfiles stage_profiles;
    std::size_t horizon_operations = 4096; // Configured; no future-phase information.
    std::size_t minimum_window_operations = 64;
    std::size_t minimum_calibration_samples = 24;
    std::size_t max_pending_mutations = 4096;
    double request_rate = 8000; // Configured offered operations/s.
    double minimum_net_ns = 100000;
    double reversal_margin_ns_per_operation = 100;
    double temporary_budget_bytes = 32 * 1024 * 1024;
    double migration_budget_ns = 1000000000;
    bool include_official = false;
};

struct MigrationCostScore {
    IndexChoice target;
    std::optional<double> active_ns, target_ns, guaranteed_savings_ns, migration_ns, net_ns;
    std::optional<double> construction_ns, preparation_ns, replay_ns, projected_mutations, temporary_bytes;
    std::optional<MigrationStageProfile> stages;
    std::string reason;
    bool eligible = false;
};

std::optional<double> forecast_service(const MigrationCostOptions&, IndexChoice, const WorkloadSnapshot&,
                                       std::size_t entries, bool pessimistic);
MigrationCostScore score_migration(const MigrationCostOptions&, IndexChoice source, IndexChoice target,
                                   const WorkloadSnapshot&, std::size_t entries, bool previous_guard);
