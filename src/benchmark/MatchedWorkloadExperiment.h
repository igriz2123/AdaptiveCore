#pragma once

#include "WorkloadTrace.h"
#include "BenchmarkRunner.h"
#include "ProcessResources.h"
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
    std::string measurement_tier = "checked";
    bool fresh_process = false;
    std::size_t repetition = 0, execution_order = 0;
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
    std::optional<std::size_t> log_current_entries, log_peak_entries, log_current_estimated_bytes, log_peak_estimated_bytes;
    std::optional<std::size_t> snapshot_entries, snapshot_estimated_logical_bytes, candidate_entries, candidate_pgm_model_bytes;
    std::optional<std::int64_t> model_prepare_ns, cutover_lock_wait_ns, reclamation_ns;
    std::optional<std::uint64_t> source_sequence, candidate_sequence, sequence_lag, maximum_observed_sequence_lag;
    std::optional<std::size_t> queued_pending_entries, in_flight_replay_entries, in_flight_replay_estimated_bytes;
    std::optional<std::size_t> in_flight_replay_unapplied;
    std::optional<std::size_t> new_key_inserts, existing_key_updates, successful_deletes, candidate_pgm_model_rebuild_count;
    std::optional<std::size_t> preserved_value_entries, preserved_value_estimated_bytes;
    std::optional<bool> retired_generation_present;
    std::optional<std::int64_t> capture_interval_ns;
    std::optional<double> arrival_mutations_per_second;
    std::optional<std::int64_t> catchup_wall_ns;
    std::optional<double> effective_replay_mutations_per_second;
    std::optional<std::size_t> preserved_value_peak_entries, preserved_value_peak_estimated_bytes;
    std::optional<std::int64_t> temporary_state_clear_ns;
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
    std::optional<std::uint64_t> active_mutation_sequence, expected_mutation_sequence;
    RunResources resources;
    std::int64_t initialization_ns = 0, measured_call_ns = 0, trace_prepare_ns = 0, measurement_envelope_ns = 0;
    std::size_t trace_new_key_inserts = 0, trace_existing_key_updates = 0, trace_successful_deletes = 0, trace_reinserts = 0;
    std::optional<std::size_t> fixed_pgm_foreground_rebuild_count;
};
