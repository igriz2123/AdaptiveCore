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

struct MigrationCostOptions {
    std::vector<ServiceEstimate> service;
    std::vector<TransitionEstimate> transitions;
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
    std::string reason;
    bool eligible = false;
};

std::optional<double> forecast_service(const MigrationCostOptions&, IndexChoice, const WorkloadSnapshot&,
                                       std::size_t entries, bool pessimistic);
MigrationCostScore score_migration(const MigrationCostOptions&, IndexChoice source, IndexChoice target,
                                   const WorkloadSnapshot&, std::size_t entries, bool previous_guard);
