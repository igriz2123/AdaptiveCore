#pragma once

#include "WorkloadTrace.h"
#include "BenchmarkRunner.h"
#include "../adaptive/OnlineMigrationController.h"

enum class MatchedConfiguration { FixedBPlusTree, FixedPGM, AdaptiveIndex, OnlineAdaptive, ForcedSynchronous };
enum class MatchedMode { Controlled, WorkloadDriven };
const char* matched_configuration_name(MatchedConfiguration configuration);
const char* matched_mode_name(MatchedMode mode);

struct MatchedExperimentConfig {
    std::string run_id;
    std::string source_label = "working-tree-unrecorded";
    MatchedConfiguration configuration = MatchedConfiguration::OnlineAdaptive;
    MatchedMode mode = MatchedMode::WorkloadDriven;
    IndexChoice initial_family = IndexChoice::BPlusTree;
    std::size_t clients = 1; // This milestone supports one or four.
    std::size_t controlled_start_after = 16; // Completed trace prefix, before the next operation.
    OnlineControllerOptions controller;
    OnlineMigrationOptions migration;
    std::chrono::milliseconds settle_timeout{5000};
    // Test-only: release coordinated worker hooks once foreground clients finish.
    std::function<void()> on_foreground_complete;
};

struct MatchedMigrationRecord {
    std::string mechanism;
    IndexChoice source = IndexChoice::BPlusTree, target = IndexChoice::PGM;
    MigrationState state = MigrationState::Idle;
    std::size_t start_operation_id = 0;
    std::optional<std::size_t> cutover_operation_id, completion_operation_id;
    bool boundary_ids_exact = false; // Online IDs are observed completed-prefix frontiers.
    std::int64_t duration_ns = 0;
    std::optional<std::int64_t> snapshot_ns, build_ns, replay_ns, barrier_ns, drain_ns;
    std::optional<std::size_t> replayed_mutations, replay_batches, maximum_backlog;
    std::optional<double> replay_mutations_per_second;
    std::optional<std::uint64_t> snapshot_sequence, cutover_sequence;
    bool parity_violation = false;
    std::string reason;
};

struct MatchedRunResult {
    MatchedExperimentConfig config;
    std::uint32_t seed = 0;
    std::uint64_t trace_fingerprint = 0;
    std::string trace_generator;
    std::vector<std::size_t> phase_operation_counts;
    std::size_t initial_entries = 0, total_operations = 0, legacy_setup_operations = 0;
    IndexChoice actual_initial_family = IndexChoice::BPlusTree;
    bool forced_trigger_applied = false;
    std::int64_t foreground_ns = 0, total_ns = 0, final_validation_ns = 0;
    double foreground_operations_per_second = 0;
    LatencySummary latency;
    std::vector<std::int64_t> latency_samples;
    std::vector<unsigned char> execution_counts;
    std::vector<MatchedMigrationRecord> migrations;
    std::vector<OnlineControllerDecision> decisions;
    std::size_t start_requests = 0, cancellation_requests = 0;
    std::size_t final_key_count = 0, logical_mismatch_count = 0, result_mismatch_count = 0;
    bool exact_reference_equal = false, trace_execution_complete = true;
    bool duplicate_execution = false, parity_violation = false;
    bool teardown_complete = false;
    std::optional<std::size_t> lost_mutation_count; // Not inferred from final-state differences.
};
