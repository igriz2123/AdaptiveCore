#include "BenchmarkReporter.h"
#include "MatchedWorkloadExperiment.h"

#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace {
template <class T> std::string cell(const T& value) {
    std::ostringstream stream;
    stream << std::boolalpha << std::setprecision(17) << value;
    return stream.str();
}
template <class T> std::string cell(const std::optional<T>& value) { return value ? cell(*value) : ""; }
void row(std::ofstream& output, const std::vector<std::string>& cells) {
    bool first = true;
    for (const auto& value : cells) {
        if (!first) output << ',';
        first = false;
        if (value.find_first_of(",\"\r\n") == std::string::npos) output << value;
        else {
            output << '"';
            for (char character : value) { if (character == '"') output << '"'; output << character; }
            output << '"';
        }
    }
    output << '\n';
}
const char* recommendation(OnlineFamilyRecommendation family) {
    if (family == OnlineFamilyRecommendation::PGM) return "PGM";
    if (family == OnlineFamilyRecommendation::BPlusTree) return "BPlusTree";
    return "Hold";
}
const char* action(OnlineMigrationAction value) {
    switch (value) {
    case OnlineMigrationAction::NoAction: return "NoAction";
    case OnlineMigrationAction::StartMigration: return "StartMigration";
    case OnlineMigrationAction::RequestCancellation: return "RequestCancellation";
    case OnlineMigrationAction::SuppressedByCooldown: return "SuppressedByCooldown";
    case OnlineMigrationAction::SuppressedByLifecycle: return "SuppressedByLifecycle";
    }
    return "Unknown";
}
constexpr const char* metadata_header =
    "SchemaVersion,RunId,Configuration,Mode,SourceLabel,Seed,TraceGenerator,TraceFingerprint,PhaseOperationCounts,"
    "RequestedInitialFamily,ActualInitialFamily,RequestedDirection,Clients,InitialEntries,OperationCount,"
    "ControllerWindow,PersistenceWindows,CooldownWindows,BPlusTreeOrder,PGMEpsilon,ControlledStartAfter,"
    "SnapshotBatchSize,ReplayBatchSize,MaximumPendingMutations,MigrationTimeoutMs,"
    "SettleTimeoutMs,HooksEnabled,Compiler,CxxStandard,AssertionsDisabled,MeasurementTier,OperationChecksEnabled,FreshProcess,Repetition,ExecutionOrder";
std::vector<std::string> metadata(const MatchedRunResult& run) {
    const auto& config = run.config;
    std::string phases;
    for (auto count : run.phase_operation_counts) {
        if (!phases.empty()) phases += ';';
        phases += std::to_string(count);
    }
    const bool hooks = config.migration.on_stage || config.migration.on_snapshot_batch ||
        config.migration.on_build_progress || config.migration.on_replay_progress ||
        config.migration.on_before_insert_gate || config.controller.on_before_action || config.on_foreground_complete;
    const auto target = config.initial_family == IndexChoice::PGM ? IndexChoice::BPlusTree : IndexChoice::PGM;
#ifdef __VERSION__
    const std::string compiler = __VERSION__;
#else
    const std::string compiler = "unknown";
#endif
#ifdef NDEBUG
    const bool assertions_disabled = true;
#else
    const bool assertions_disabled = false;
#endif
    return {"2", config.run_id, matched_configuration_name(config.configuration), matched_mode_name(config.mode),
        config.source_label, cell(run.seed), run.trace_generator, cell(run.trace_fingerprint), phases,
        to_string(config.initial_family), to_string(run.actual_initial_family),
        config.mode == MatchedMode::Controlled ? std::string(to_string(config.initial_family)) + "->" + to_string(target)
                                               : "WorkloadSelected",
        cell(config.clients), cell(run.initial_entries), cell(run.total_operations), cell(config.controller.window_size),
        cell(config.controller.persistence_windows), cell(config.controller.cooldown_windows), cell(config.migration.bplus_tree_order),
        cell(config.migration.pgm_error_bound), config.mode == MatchedMode::Controlled ? cell(config.controlled_start_after) : "",
        cell(config.migration.snapshot_batch_size), cell(config.migration.replay_batch_size),
        cell(config.migration.maximum_pending_mutations), cell(config.migration.migration_timeout.count()),
        cell(config.settle_timeout.count()), cell(hooks), compiler, cell(__cplusplus), cell(assertions_disabled),
        config.measurement_tier, cell(config.measurement_tier != "direct"), cell(config.fresh_process), cell(config.repetition), cell(config.execution_order)};
}
void emit(std::ofstream& output, const MatchedRunResult& run, const std::vector<std::string>& fields) {
    auto cells = metadata(run);
    cells.insert(cells.end(), fields.begin(), fields.end());
    row(output, cells);
}
}

void BenchmarkReporter::write_matched_csv(const std::string& output_directory,
                                          const std::vector<MatchedRunResult>& runs) {
    if (runs.empty() || output_directory.empty()) throw std::invalid_argument("Output requires runs and directory");
    const std::filesystem::path directory(output_directory);
    const std::array<const char*, 4> names{"run_summary.csv", "latency_summary.csv", "migration_events.csv", "controller_decisions.csv"};
    for (const auto* name : names)
        if (std::filesystem::exists(directory / name)) throw std::runtime_error("Refusing to overwrite existing results");
    std::filesystem::create_directories(directory);
    std::array<std::ofstream, 4> outputs;
    for (std::size_t index = 0; index < names.size(); ++index) {
        outputs[index].open(directory / names[index]);
        if (!outputs[index]) throw std::runtime_error("Unable to create matched result file");
    }
    outputs[0] << metadata_header << ",TotalRuntimeNs,ForegroundRuntimeNs,FinalValidationNs,ForegroundOpsPerSecond,ForcedTriggerApplied,LegacySetupOperations,"
        "MigrationStarted,MigrationCompleted,MigrationCancelled,MigrationCount,MigrationCompletedCount,MigrationCancelledCount,MigrationFailedCount,StartRequests,CancellationRequests,"
        "RecommendationEvents,AcceptedControllerStarts,AcceptedControllerCancellations,CooldownSuppressions,LifecycleSuppressions,"
        "FinalKeyCount,ExactReferenceEqual,LogicalMismatchCount,OperationResultMismatchCount,ExactOnceTraceExecution,"
        "LostMutationCount,DuplicateExecution,ParityViolationDetected,TeardownComplete,InitializationNs,MeasuredCallNs,TracePrepareNs,"
        "ProcessCpuUserMs,ProcessCpuSystemMs,ProcessCpuTotalMs,WorkingSetStartBytes,WorkingSetEndBytes,PeakWorkingSetBytes,ResourceMetricStatus,MeasurementEnvelopeNs,"
        "TraceNewKeyInserts,TraceExistingKeyUpdates,TraceSuccessfulDeletes,TraceReinsertsAfterDelete,FixedPgmForegroundRebuildCount,PrivateCommitStartBytes,PrivateCommitEndBytes,"
        "WorkloadReversalCancellationEnabled,ActiveMutationSequence,ExpectedMutationSequence\n";
    outputs[1] << metadata_header << ",Samples,AverageNs,P50Ns,P95Ns,P99Ns,MaximumNs\n";
    outputs[2] << metadata_header << ",MigrationNumber,Mechanism,SourceFamily,TargetFamily,State,MigrationStarted,MigrationCompleted,MigrationCancelled,"
        "StartOperationId,CutoverOperationId,CompletionOperationId,BoundaryIdsExact,MigrationDurationNs,SnapshotNs,BuildNs,ReplayNs,"
        "ReplayedMutations,ReplayBatchCount,ReplayMutationsPerSecond,MaximumBacklog,CutoverBarrierNs,OldReaderDrainNs,"
        "SnapshotSequence,CutoverSequence,ParityViolationDetected,Reason,LogCurrentEntries,LogPeakEntries,LogCurrentEstimatedBytes,LogPeakEstimatedBytes,"
        "SnapshotEntries,SnapshotEstimatedLogicalBytes,CandidateEntries,CandidatePgmModelBytes,ModelPrepareNs,CutoverLockWaitNs,ReclamationNs,"
        "SourceSequence,CandidateSequence,SequenceLag,MaximumObservedSequenceLag,QueuedPendingEntries,InFlightReplayEntries,InFlightReplayUnapplied,InFlightReplayEstimatedBytes,"
        "NewKeyInserts,ExistingKeyUpdates,SuccessfulDeletes,CandidatePgmModelRebuildCount,PreservedValueEntries,PreservedValueEstimatedBytes,RetiredGenerationPresent,CaptureIntervalNs,ArrivalMutationsPerSecond,CatchupWallNs,EffectiveReplayMutationsPerSecond,"
        "PreservedValuePeakEntries,PreservedValuePeakEstimatedBytes,TemporaryStateClearNs\n";
    outputs[3] << metadata_header << ",WindowNumber,ObservationNumber,ActiveFamily,MigrationState,MigrationTarget,CutoverCommitted,"
        "Inserts,PointLookups,Ranges,DeleteAttempts,WindowOperations,WriteRatio,PointRatio,RangeRatio,Recommendation,Action,Reason\n";
    for (const auto& run : runs) {
        std::size_t completed = 0, cancelled = 0, failed = 0, starts = 0, cancellations = 0, cooldown = 0, lifecycle = 0;
        for (const auto& migration : run.migrations) {
            completed += migration.state == MigrationState::Completed;
            cancelled += migration.state == MigrationState::Cancelled;
            failed += migration.state == MigrationState::Failed;
        }
        for (const auto& decision : run.decisions) {
            starts += decision.action == OnlineMigrationAction::StartMigration;
            cancellations += decision.action == OnlineMigrationAction::RequestCancellation;
            cooldown += decision.action == OnlineMigrationAction::SuppressedByCooldown;
            lifecycle += decision.action == OnlineMigrationAction::SuppressedByLifecycle;
        }
        emit(outputs[0], run, {cell(run.total_ns), cell(run.foreground_ns), cell(run.final_validation_ns), cell(run.foreground_operations_per_second),
            cell(run.forced_trigger_applied), cell(run.legacy_setup_operations), cell(!run.migrations.empty()), cell(completed > 0), cell(cancelled > 0),
            cell(run.migrations.size()), cell(completed), cell(cancelled),
            cell(failed), cell(run.start_requests), cell(run.cancellation_requests), cell(run.decisions.size()), cell(starts), cell(cancellations),
            cell(cooldown), cell(lifecycle), cell(run.final_key_count), cell(run.exact_reference_equal), cell(run.logical_mismatch_count),
            run.config.measurement_tier == "direct" ? "" : cell(run.result_mismatch_count), cell(run.trace_execution_complete), cell(run.lost_mutation_count), cell(run.duplicate_execution),
            cell(run.parity_violation), cell(run.teardown_complete), cell(run.initialization_ns), cell(run.measured_call_ns), cell(run.trace_prepare_ns),
            cell(run.resources.cpu_user_ms), cell(run.resources.cpu_system_ms), cell(run.resources.cpu_total_ms),
            cell(run.resources.working_set_start_bytes), cell(run.resources.working_set_end_bytes), cell(run.resources.peak_working_set_bytes), run.resources.status, cell(run.measurement_envelope_ns),
            cell(run.trace_new_key_inserts), cell(run.trace_existing_key_updates), cell(run.trace_successful_deletes), cell(run.trace_reinserts), cell(run.fixed_pgm_foreground_rebuild_count),
            cell(run.resources.private_commit_start_bytes), cell(run.resources.private_commit_end_bytes),
            run.config.mode == MatchedMode::WorkloadDriven && run.config.configuration == MatchedConfiguration::OnlineAdaptive
                ? cell(run.config.controller.workload_reversal_cancellation) : "",
            cell(run.active_mutation_sequence), cell(run.expected_mutation_sequence)});
        const auto& latency = run.latency;
        emit(outputs[1], run, {cell(latency.samples), cell(latency.average_nanoseconds), cell(latency.p50_nanoseconds),
            cell(latency.p95_nanoseconds), cell(latency.p99_nanoseconds), cell(latency.maximum_nanoseconds)});
        for (std::size_t index = 0; index < run.migrations.size(); ++index) {
            const auto& migration = run.migrations[index];
            emit(outputs[2], run, {cell(index + 1), migration.mechanism, to_string(migration.source), to_string(migration.target),
                migration_state_name(migration.state), "true", cell(migration.state == MigrationState::Completed),
                cell(migration.state == MigrationState::Cancelled), cell(migration.start_operation_id), cell(migration.cutover_operation_id),
                cell(migration.completion_operation_id), cell(migration.boundary_ids_exact), cell(migration.duration_ns), cell(migration.snapshot_ns),
                cell(migration.build_ns), cell(migration.replay_ns), cell(migration.replayed_mutations), cell(migration.replay_batches),
                cell(migration.replay_mutations_per_second), cell(migration.maximum_backlog), cell(migration.barrier_ns), cell(migration.drain_ns),
                cell(migration.snapshot_sequence), cell(migration.cutover_sequence), cell(migration.parity_violation), migration.reason,
                cell(migration.log_current_entries), cell(migration.log_peak_entries), cell(migration.log_current_estimated_bytes), cell(migration.log_peak_estimated_bytes),
                cell(migration.snapshot_entries), cell(migration.snapshot_estimated_logical_bytes), cell(migration.candidate_entries), cell(migration.candidate_pgm_model_bytes),
                cell(migration.model_prepare_ns), cell(migration.cutover_lock_wait_ns), cell(migration.reclamation_ns),
                cell(migration.source_sequence), cell(migration.candidate_sequence), cell(migration.sequence_lag), cell(migration.maximum_observed_sequence_lag),
                cell(migration.queued_pending_entries), cell(migration.in_flight_replay_entries), cell(migration.in_flight_replay_unapplied), cell(migration.in_flight_replay_estimated_bytes),
                cell(migration.new_key_inserts), cell(migration.existing_key_updates), cell(migration.successful_deletes), cell(migration.candidate_pgm_model_rebuild_count),
                cell(migration.preserved_value_entries), cell(migration.preserved_value_estimated_bytes), cell(migration.retired_generation_present),
                cell(migration.capture_interval_ns), cell(migration.arrival_mutations_per_second), cell(migration.catchup_wall_ns), cell(migration.effective_replay_mutations_per_second),
                cell(migration.preserved_value_peak_entries), cell(migration.preserved_value_peak_estimated_bytes), cell(migration.temporary_state_clear_ns)});
        }
        for (const auto& decision : run.decisions) {
            const auto& workload = decision.workload;
            emit(outputs[3], run, {cell(decision.window_number), cell(decision.operation_number), to_string(decision.active_family),
                migration_state_name(decision.migration_state), decision.migration_target ? to_string(*decision.migration_target) : "",
                cell(decision.cutover_committed), cell(workload.inserts), cell(workload.point_lookups), cell(workload.range_queries),
                cell(workload.deletes), cell(workload.total_operations), cell(workload.write_ratio), cell(workload.point_lookup_ratio),
                cell(workload.range_query_ratio), recommendation(decision.recommendation), action(decision.action), decision.reason});
        }
    }
    for (auto& output : outputs) {
        output.flush();
        if (!output) throw std::runtime_error("Unable to write matched experiment output");
    }
}
