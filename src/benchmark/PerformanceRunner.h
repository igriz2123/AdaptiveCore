#pragma once
#include "WorkloadTrace.h"
#include "BenchmarkRunner.h"
#include "ProcessResources.h"
#include "../adaptive/AdaptiveIndex.h"
#include "../adaptive/OnlineMigrationController.h"

enum class PerformanceBackend { BPlusTree, PGM, Historical, Online, OfficialDynamicPGM };
enum class ArrivalMode { Direct, Unlimited, Scheduled };
enum class PerformanceControl { Manual, Controller, ControllerNoCancellation, CostAware, CostAwareThree, DriftAware, FeasibilityAware };
const char* performance_backend_name(PerformanceBackend);
const char* arrival_mode_name(ArrivalMode);
const char* performance_control_name(PerformanceControl);

struct PerformanceOptions {
    std::string run_id, source_label = "unrecorded-working-tree";
    PerformanceBackend backend = PerformanceBackend::BPlusTree;
    ArrivalMode arrival = ArrivalMode::Unlimited;
    PerformanceControl control = PerformanceControl::Manual;
    IndexChoice initial = IndexChoice::BPlusTree, target = IndexChoice::PGM;
    std::size_t clients = 1, manual_start_id = 129;
    double offered_operations_per_second = 0;
    std::chrono::microseconds spin_window{0};
    std::chrono::milliseconds telemetry_window{100}, settle_timeout{5000};
    bool latency_sampling = true, telemetry = true, resource_sampling = true;
    bool operation_csv = true;
    bool compact_operation_csv = false;
    bool burst_arrivals = false;
    bool scheduling_measurement = false;
    bool memory_observations = false;
    std::optional<MigrationMemoryBudget> controlled_memory_budget;
    std::optional<double> controlled_projected_log_bytes;
    bool cancel_after_snapshot = false;
    std::chrono::nanoseconds scheduling_latency_target{250000};
    bool followup_transitions = false;
    bool pressure_validation = false;
    bool checked_replies = false, backend_comparison = false;
    bool scalability = false;
    // Default preserves full timing. Reduced profile omits unsampled start clocks;
    // exact completion/mutation/replay windows remain, admission windows unavailable.
    std::size_t latency_sample_stride = 1;
    bool completion_only_timing = false;
    std::string measurement_profile = "FullOrCustom";
    OnlineMigrationOptions migration;
    OnlineControllerOptions controller;
    std::size_t repetition = 1, execution_order = 1;
};

struct PerformanceOperation {
    OperationType operation = OperationType::PointLookup;
    std::size_t id = 0, client = 0;
    std::int64_t scheduled_ns = 0, dispatch_ns = 0, start_ns = 0, completion_ns = 0, mutation_ns = 0;
    unsigned char executions = 0;
    bool delete_succeeded = false;
    bool latency_sampled = true;
    std::optional<std::int64_t> harness_writer_wait_ns;
    std::optional<std::int64_t> foreground_index_wait_ns;
    std::optional<ForegroundLockTimes> foreground_lock_times;
    std::uint64_t logical_mutation_sequence=0, captured_migration_ordinal=0;
    std::uint64_t fixed_mutation_order=0;
    // Classification is assigned by post-run ordered journal replay.
    bool new_key_insert = false, overwrite = false, successful_delete = false, failed_delete = false, reinsert = false;
};
struct PerformanceReplay {
    std::int64_t time_ns = 0;
    std::uint64_t generation = 0, sequence = 0;
    std::size_t logical_count = 1;
};
struct PerformanceStatusSample {
    std::int64_t nominal_end_ns = 0, read_start_ns = 0, read_end_ns = 0;
    std::uint64_t generation = 0;
    OnlineMigrationStatus status;
    std::uint64_t active_mutation_sequence = 0; // Separate gate-protected read within observation span.
};
struct PerformanceWindow {
    std::int64_t start_ns = 0, end_ns = 0;
    bool partial = false;
    std::size_t scheduled = 0, dispatched = 0, admitted = 0, completed = 0, successful_mutations = 0, replayed = 0;
    std::size_t inserts = 0, overwrites = 0, deletes = 0, failed_deletes = 0, reinserts = 0;
    std::int64_t offered_backlog = 0, dispatched_queue = 0, active_requests = 0;
    std::int64_t offered_outstanding = 0, dispatched_outstanding = 0;
    double lambda = 0, mu = 0;
    std::size_t captured_source_mutations=0;
    double source_lambda=0;
    std::size_t observation_count=0;
    std::int64_t first_observation_ns=0, last_observation_ns=0;
    std::size_t cumulative_mutations=0, cumulative_replayed=0;
    std::optional<PerformanceStatusSample> observation;
};
struct PerformanceMigration {
    std::uint64_t generation = 0;
    std::int64_t start_observed_ns = 0, terminal_observed_ns = 0;
    OnlineMigrationStatus status;
    // Publication lies between the last Ready hook and the Draining hook.
    // These are observation bounds, not exact publication timestamps.
    std::int64_t ready_observed_ns=0, publication_observed_ns=0;
    std::optional<std::size_t> build_checkpoint_entries;
};
struct PerformanceResult {
    PerformanceOptions options;
    std::uint32_t seed = 0;
    std::uint64_t fingerprint = 0;
    std::string generator, scheduler_mechanism;
    std::string observer_mechanism="Disabled";
    std::size_t initial_entries = 0, operations = 0, final_entries = 0;
    std::size_t journal_result_mismatches = 0, final_mismatches = 0;
    std::size_t new_key_inserts = 0, overwrites = 0, successful_deletes = 0, failed_deletes = 0, reinserts = 0;
    bool exact_final_state = false, exact_once = false, teardown_complete = false;
    bool sequential_oracle_equal = false; // Diagnostic only with reordered concurrent writes.
    std::int64_t initialization_ns = 0, foreground_ns = 0, settlement_ns = 0, validation_ns = 0, total_call_ns = 0, resource_envelope_ns = 0;
    std::int64_t dispatcher_spin_ns = 0;
    std::int64_t dispatcher_runtime_ns = 0, dispatcher_sleep_section_ns = 0, dispatcher_nonwait_wall_ns = 0;
    double achieved_operations_per_second = 0;
    std::vector<PerformanceOperation> samples;
    std::vector<std::size_t> mutation_order;
    std::vector<PerformanceReplay> replay_events;
    std::vector<PerformanceStatusSample> observations;
    std::vector<PerformanceWindow> windows;
    std::vector<PerformanceMigration> migrations;
    std::optional<MemoryAdmissionDecision> controlled_memory_decision;
    std::vector<std::pair<std::int64_t, MigrationSchedulingDecision>> schedule_events;
    std::vector<OnlineControllerDecision> decisions;
    std::vector<AdaptiveSwitchEvent> historical_switches;
    LatencySummary scheduler_lateness, queue_delay, queue_wait, service_latency, response_latency;
    RunResources resources;
    RunResources foreground_resources; // Same OS abstraction, separately bracketed foreground CPU.
    std::optional<std::size_t> fixed_pgm_foreground_rebuilds;
    std::size_t reply_mismatches = 0;
    std::optional<std::size_t> initial_model_bytes, final_model_bytes, final_structure_bytes;
    IndexChoice actual_initial_family = IndexChoice::BPlusTree;
    std::optional<std::uint64_t> final_active_mutation_sequence, expected_active_mutation_sequence;
    std::optional<IndexChoice> final_active_family;
};

// Relative steady-clock nanoseconds, operation 1 arrives at origin.
std::int64_t scheduled_arrival_ns(std::size_t zero_based_position, double offered_rate);
bool performance_latency_sample_selected(std::size_t id, std::uint32_t seed, std::size_t stride);
std::vector<PerformanceWindow> build_performance_windows(const PerformanceResult& result);
PerformanceResult run_performance(const WorkloadTrace&, const PerformanceOptions&);
bool performance_result_valid(const PerformanceResult&);
void write_performance_results(const std::string& fresh_directory, const PerformanceResult&);
