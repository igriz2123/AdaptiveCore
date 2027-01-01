#include "PerformanceRunner.h"
#include <array>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace {
template <class T> std::string cell(const T& value) { std::ostringstream s; s << std::boolalpha << std::setprecision(17) << value; return s.str(); }
template <class T> std::string cell(const std::optional<T>& value) { return value ? cell(*value) : ""; }
void row(std::ofstream& f, const std::vector<std::string>& values) {
    bool first = true;
    for (const auto& value : values) {
        if (!first) f << ',';
        first = false;
        if (value.find_first_of(",\"\r\n") == std::string::npos) f << value;
        else { f << '"'; for (char c : value) { if (c == '"') f << '"'; f << c; } f << '"'; }
    }
    f << '\n';
}
constexpr const char* meta_header = "PerformanceSchemaVersion,RunId,ExecutionMode,Backend,ArrivalMode,ControlMode,Seed,TraceFingerprint,TraceGenerator,Clients,InitialEntries,Operations,OfferedOpsPerSecond,RequestedInitialFamily,ActualInitialFamily,TargetFamily,ManualStartOperationId,TelemetryWindowNs,TelemetryEnabled,LatencySamplingEnabled,ResourceSamplingEnabled,OperationCsvEnabled,SpinWindowUs,SchedulerMechanism,SourceLabel,Repetition,ExecutionOrder,BPlusTreeOrder,PGMEpsilon,ControllerWindow,PersistenceWindows,CooldownWindows,MaximumPendingMutations,MigrationTimeoutMs,SettleTimeoutMs,Compiler,CxxStandard,AssertionsDisabled,TimeOrigin,FinalValidationOrder,ConcurrentReadResultsChecked,LatencySampleStride,LatencySamplingRule,AdmissionTimestampsComplete,MeasurementProfile,ObserverMechanism,WindowStateSemantics";
std::vector<std::string> metadata(const PerformanceResult& r) {
    const auto& o = r.options;
#ifdef NDEBUG
    const bool disabled = true;
#else
    const bool disabled = false;
#endif
#ifdef __VERSION__
    const std::string compiler = __VERSION__;
#else
    const std::string compiler = "unknown";
#endif
    return {"3", o.run_id, "Performance", performance_backend_name(o.backend), arrival_mode_name(o.arrival),
        o.backend == PerformanceBackend::Online ? performance_control_name(o.control) : o.backend == PerformanceBackend::Historical ? "HistoricalInternalPolicy" : "NotApplicable",
        cell(r.seed), cell(r.fingerprint), r.generator, cell(o.clients), cell(r.initial_entries), cell(r.operations),
        o.arrival == ArrivalMode::Scheduled ? cell(o.offered_operations_per_second) : "", to_string(o.initial),to_string(r.actual_initial_family),
        o.backend == PerformanceBackend::Online && o.control == PerformanceControl::Manual ? to_string(o.target) : "",
        o.backend == PerformanceBackend::Online && o.control == PerformanceControl::Manual ? cell(o.manual_start_id) : "",
        cell(std::chrono::duration_cast<std::chrono::nanoseconds>(o.telemetry_window).count()), cell(o.telemetry), cell(o.latency_sampling), cell(o.resource_sampling),cell(o.operation_csv),
        cell(o.spin_window.count()), r.scheduler_mechanism, o.source_label, cell(o.repetition), cell(o.execution_order),
        cell(o.migration.bplus_tree_order), cell(o.migration.pgm_error_bound), cell(o.controller.window_size), cell(o.controller.persistence_windows),
        cell(o.controller.cooldown_windows), cell(o.migration.maximum_pending_mutations), cell(o.migration.migration_timeout.count()), cell(o.settle_timeout.count()),
        compiler, cell(__cplusplus), cell(disabled), "SteadyClockExperimentStart", "ActualSerializedWriteJournal", "false",
        cell(o.latency_sample_stride), "SplitMix64IdSeedModuloStride",cell(!o.completion_only_timing),o.measurement_profile,r.observer_mechanism,"LastActualReadEndInHalfOpenWindowNoInterpolation"};
}
void emit(std::ofstream& f, const PerformanceResult& r, std::vector<std::string> fields) {
    auto values = metadata(r); values.insert(values.end(), fields.begin(), fields.end()); row(f, values);
}
const char* operation_kind(const PerformanceOperation& op) {
    switch (op.operation) {
    case OperationType::PointLookup: return "point";
    case OperationType::RangeQuery: return "range";
    case OperationType::Insert: return op.overwrite ? "overwrite" : "insert";
    case OperationType::Delete: return op.delete_succeeded ? "delete" : "missing_delete";
    default: throw std::logic_error("Unexpected performance operation");
    }
}
}
void write_performance_results(const std::string& path, const PerformanceResult& r) {
    const auto rebuild_count = [&](const OnlineMigrationStatus& status) {
        return !r.options.backend_comparison || status.target == IndexChoice::PGM
            ? cell(status.candidate_pgm_model_rebuild_count) : "";
    };
    const std::filesystem::path directory(path);
    if (path.empty()) throw std::invalid_argument("Specify fresh performance output");
    if (!directory.parent_path().empty()) std::filesystem::create_directories(directory.parent_path());
    if (!std::filesystem::create_directory(directory)) throw std::runtime_error("Refusing existing performance directory");
    const std::array<const char*, 8> names{"performance_run.csv","performance_latency.csv","performance_operations.csv","performance_windows.csv","performance_migrations.csv","performance_controller.csv","performance_replay.csv","performance_observations.csv"};
    std::array<std::ofstream, 8> files;
    for (std::size_t i = 0; i < files.size(); ++i) { files[i].open(directory / names[i]); if (!files[i]) throw std::runtime_error("Cannot create performance output"); }
    if (r.options.backend_comparison) {
        std::ofstream study(directory / "backend_comparison.csv");
        if (!study) throw std::runtime_error("Cannot create backend comparison output");
        study << "CheckedReplies,ReplyMismatches,FinalActiveFamily,InitialBackendModelBytes,FinalBackendModelBytes,FinalBackendIndexStructureBytes\n";
        row(study, {cell(r.options.checked_replies), cell(r.reply_mismatches),
                    r.final_active_family ? to_string(*r.final_active_family) : to_string(r.actual_initial_family),
                    cell(r.initial_model_bytes), cell(r.final_model_bytes), cell(r.final_structure_bytes)});
        study.flush();
        if (!study) throw std::runtime_error("Cannot write backend comparison output");
    }
    files[0] << meta_header << ",InitializationNs,ForegroundRuntimeNs,SettlementNs,PostRunValidationNs,CompleteCallNs,ResourceEnvelopeNs,AchievedOpsPerSecond,DispatcherSpinNs,FinalEntries,ExactFinalState,ExactOnce,JournalResultMismatches,FinalMismatches,SequentialOracleEqualDiagnostic,TeardownComplete,NewKeyInserts,Overwrites,SuccessfulDeletes,FailedDeletes,ReinsertsAfterDelete,FixedPgmForegroundRebuilds,ProcessCpuUserMs,ProcessCpuSystemMs,ProcessCpuTotalMs,ProcessCpuCoreEquivalentPercent,WorkingSetStartBytes,WorkingSetEndBytes,PeakWorkingSetBytes,PrivateCommitStartBytes,PrivateCommitEndBytes,ResourceMetricStatus,ForegroundCpuUserMs,ForegroundCpuSystemMs,ForegroundCpuTotalMs,ForegroundCpuCoreEquivalentPercent,DispatcherRuntimeNs,DispatcherSleepSectionNs,DispatcherNonWaitWallNs,FinalActiveMutationSequence,ExpectedActiveMutationSequence,LastSuccessfulMutationReturnNs,LastScheduledArrivalNs,LastDispatchNs\n";
    std::optional<double> cpu_percent;
    if (r.resources.cpu_total_ms && r.total_call_ns > 0) cpu_percent = *r.resources.cpu_total_ms * 1e6 / r.total_call_ns * 100;
    std::optional<double> foreground_percent;
    if (r.foreground_resources.cpu_total_ms && r.foreground_ns > 0) foreground_percent = *r.foreground_resources.cpu_total_ms * 1e6 / r.foreground_ns * 100;
    std::int64_t last_mutation=0,last_scheduled=0,last_dispatch=0;
    for (const auto& op:r.samples) {
        if(op.new_key_insert||op.overwrite||op.successful_delete) last_mutation=std::max(last_mutation,op.mutation_ns);
        last_scheduled=std::max(last_scheduled,op.scheduled_ns);last_dispatch=std::max(last_dispatch,op.dispatch_ns);
    }
    emit(files[0], r, {cell(r.initialization_ns),cell(r.foreground_ns),cell(r.settlement_ns),cell(r.validation_ns),cell(r.total_call_ns),cell(r.resource_envelope_ns),cell(r.achieved_operations_per_second),cell(r.dispatcher_spin_ns),
        cell(r.final_entries),cell(r.exact_final_state),cell(r.exact_once),cell(r.journal_result_mismatches),cell(r.final_mismatches),cell(r.sequential_oracle_equal),cell(r.teardown_complete),
        cell(r.new_key_inserts),cell(r.overwrites),cell(r.successful_deletes),cell(r.failed_deletes),cell(r.reinserts),cell(r.fixed_pgm_foreground_rebuilds),
        cell(r.resources.cpu_user_ms),cell(r.resources.cpu_system_ms),cell(r.resources.cpu_total_ms),cell(cpu_percent),cell(r.resources.working_set_start_bytes),cell(r.resources.working_set_end_bytes),cell(r.resources.peak_working_set_bytes),
        cell(r.resources.private_commit_start_bytes),cell(r.resources.private_commit_end_bytes),r.resources.status,
        cell(r.foreground_resources.cpu_user_ms),cell(r.foreground_resources.cpu_system_ms),cell(r.foreground_resources.cpu_total_ms),cell(foreground_percent),
        cell(r.dispatcher_runtime_ns),cell(r.dispatcher_sleep_section_ns),cell(r.dispatcher_nonwait_wall_ns),cell(r.final_active_mutation_sequence),cell(r.expected_active_mutation_sequence),cell(last_mutation),cell(last_scheduled),cell(last_dispatch)});
    files[1] << meta_header << ",Definition,SampleCount,MeanNs,P50Ns,P95Ns,P99Ns,MaximumNs\n";
    for (const auto& item : std::array<std::pair<const char*, const LatencySummary*>,5>{{{"SchedulerLateness",&r.scheduler_lateness},{"QueueDelay",&r.queue_delay},{"QueueWaitAfterDispatch",&r.queue_wait},{"ServiceLatency",&r.service_latency},{"ResponseLatency",&r.response_latency}}}) {
        const auto& s = *item.second; const bool available=r.options.latency_sampling&&s.samples;
        emit(files[1],r,{item.first,cell(s.samples),available ? cell(s.average_nanoseconds) : "",available ? cell(s.p50_nanoseconds) : "",available ? cell(s.p95_nanoseconds) : "",available ? cell(s.p99_nanoseconds) : "",available ? cell(s.maximum_nanoseconds) : ""});
    }
    if (!r.options.compact_operation_csv) files[2] << meta_header << ',';
    files[2] << "OperationId,Client,Executions,ScheduledNs,DispatchNs,ActualStartNs,CompletionNs,MutationCompletionNs,SchedulerLatenessNs,QueueDelayNs,QueueWaitNs,ServiceLatencyNs,ResponseLatencyNs,NewKeyInsert,Overwrite,SuccessfulDelete,FailedDelete,ReinsertAfterDelete,LogicalMutationSequence,CapturedMigrationOrdinal";
    if (r.options.backend_comparison) files[2] << ",OperationKind";
    if (r.options.scheduling_measurement) files[2] << ",HarnessWriterWaitNs,ForegroundIndexWaitNs";
    if (r.options.memory_observations) files[2] << ",AdmissionGateWaitNs,GenerationLockWaitNs";
    files[2] << '\n';
    for (const auto& s : r.samples) {
        if (!r.options.latency_sampling || !r.options.operation_csv || !s.latency_sampled) continue;
        std::vector<std::string> fields{cell(s.id),cell(s.client),cell(static_cast<unsigned>(s.executions)),cell(s.scheduled_ns),cell(s.dispatch_ns),cell(s.start_ns),cell(s.completion_ns),
            s.new_key_insert || s.overwrite || s.successful_delete || s.failed_delete ? cell(s.mutation_ns) : "",cell(s.dispatch_ns-s.scheduled_ns),cell(s.start_ns-s.scheduled_ns),cell(s.start_ns-s.dispatch_ns),cell(s.completion_ns-s.start_ns),cell(s.completion_ns-s.scheduled_ns),
            cell(s.new_key_insert),cell(s.overwrite),cell(s.successful_delete),cell(s.failed_delete),cell(s.reinsert),s.logical_mutation_sequence?cell(s.logical_mutation_sequence):"",s.captured_migration_ordinal?cell(s.captured_migration_ordinal):""};
        if (r.options.backend_comparison) fields.emplace_back(operation_kind(s));
        if (r.options.scheduling_measurement) {
            fields.push_back(cell(s.harness_writer_wait_ns));
            fields.push_back(cell(s.foreground_index_wait_ns));
        }
        if (r.options.memory_observations) {
            fields.push_back(s.foreground_lock_times ? cell(s.foreground_lock_times->gate.count()) : "");
            fields.push_back(s.foreground_lock_times ? cell(s.foreground_lock_times->generation.count()) : "");
        }
        if (r.options.compact_operation_csv) row(files[2], fields);
        else emit(files[2],r,std::move(fields));
    }
    files[3] << meta_header << ",IntervalStartNs,IntervalEndNs,PartialInterval,ScheduledCount,DispatchedCount,AdmittedCount,CompletedCount,SuccessfulMutations,ReplayApplications,LambdaMutationsPerSecond,MuApplicationsPerSecond,NewKeyInserts,Overwrites,SuccessfulDeletes,FailedDeletes,Reinserts,OfferedNotAdmitted,DispatchedNotStarted,ActiveRequests,StatusNominalEndNs,StatusReadStartNs,StatusReadEndNs,StatusObservationLatenessNs,ObservedMigrationOrdinal,MigrationStage,SourceSequence,CandidateSequence,SequenceLag,MaximumObservedSequenceLag,PendingEntries,PendingEstimatedBytes,DetachedRetainedEntries,DetachedUnappliedEntries,DetachedEstimatedBytes,ModelPrepareCumulativeNs,CandidatePgmRebuildCount,ActiveMutationSequence,OfferedNotCompleted,DispatchedNotCompleted,CapturedSourceMutations,SourceLambdaMutationsPerSecond,ObservationCount,FirstObservationReadEndNs,LastObservationReadEndNs,StateCoverage,CumulativeSuccessfulMutations,CumulativeReplayApplications\n";
    for (const auto& w : r.windows) {
        std::vector<std::string> fields{cell(w.start_ns),cell(w.end_ns),cell(w.partial),cell(w.scheduled),cell(w.dispatched),r.options.completion_only_timing ? "" : cell(w.admitted),cell(w.completed),cell(w.successful_mutations),cell(w.replayed),cell(w.lambda),cell(w.mu),
            cell(w.inserts),cell(w.overwrites),cell(w.deletes),cell(w.failed_deletes),cell(w.reinserts),r.options.completion_only_timing ? "" : cell(w.offered_backlog),r.options.completion_only_timing ? "" : cell(w.dispatched_queue),r.options.completion_only_timing ? "" : cell(w.active_requests)};
        if (w.observation) {
            const auto& p = *w.observation; const auto& s = p.status;
            fields.insert(fields.end(),{cell(p.nominal_end_ns),cell(p.read_start_ns),cell(p.read_end_ns),cell(p.read_end_ns-p.nominal_end_ns),cell(p.generation),migration_state_name(s.state),
                cell(s.source_sequence),cell(s.candidate_sequence),cell(s.sequence_lag),cell(s.maximum_observed_sequence_lag),cell(s.pending_mutations),cell(s.log_current_estimated_bytes-s.in_flight_replay_estimated_bytes),
                cell(s.in_flight_replay_entries),cell(s.in_flight_replay_unapplied),cell(s.in_flight_replay_estimated_bytes),s.target == IndexChoice::PGM ? cell(s.model_prepare_time.count()) : "",rebuild_count(s),cell(p.active_mutation_sequence)});
        } else fields.resize(fields.size()+18);
        fields.push_back(cell(w.offered_outstanding)); fields.push_back(cell(w.dispatched_outstanding));
        fields.push_back(r.options.backend==PerformanceBackend::Online?cell(w.captured_source_mutations):"");
        fields.push_back(r.options.backend==PerformanceBackend::Online?cell(w.source_lambda):"");
        fields.insert(fields.end(),{cell(w.observation_count),w.observation_count?cell(w.first_observation_ns):"",w.observation_count?cell(w.last_observation_ns):"",w.observation_count?"Observed":"Missing",cell(w.cumulative_mutations),cell(w.cumulative_replayed)});
        emit(files[3],r,std::move(fields));
    }
    files[4] << meta_header << ",MigrationOrdinal,StartObservedNs,TerminalObservedNs,State,Reason,SourceFamily,"
        << (r.options.followup_transitions || r.options.pressure_validation ? "MigrationTargetFamily" : "TargetFamily")
        << ",SnapshotSequence,CandidateSequence,CutoverSequence,SourceSequence,FinalSequenceLag,MaximumObservedSequenceLag,CapturedMutations,ReplayedMutations,MaximumPendingEntries,PeakRetainedLogEntries,PeakRetainedLogEstimatedBytes,SnapshotNs,BuildNs,ActiveReplayNs,CatchupWallNs,ModelPrepareNs,GateWaitNs,CutoverNs,ReaderDrainNs,ReclamationNs,TemporaryStateClearNs,MigrationTotalNs,CandidatePgmRebuildCount,ReadyDwellNs,CancelledCandidateDestructionNs,ConstructionStrategy,ReadyObservedNs,PublicationObservedUpperBoundNs,PhysicalReplayOperations,CompressedBatches,DistinctKeysAcrossBatches,CoalescingNs,CancellationCleanupNs,SchedulerCheckpoints,SchedulerPacedCheckpoints,SchedulerPauseNs,SchedulerDecisionNs,CompressionEstimationNs,SelectiveCompressedBatches\n";
    for (const auto& m : r.migrations) {
        const auto& s = m.status;
        emit(files[4],r,{cell(m.generation),cell(m.start_observed_ns),cell(m.terminal_observed_ns),migration_state_name(s.state),s.reason,to_string(s.source),to_string(s.target),cell(s.snapshot_sequence),cell(s.candidate_sequence),cell(s.cutover_sequence),cell(s.source_sequence),cell(s.sequence_lag),cell(s.maximum_observed_sequence_lag),
            cell(s.captured_mutations),cell(s.replayed_mutations),cell(s.maximum_backlog),cell(s.log_peak_entries),cell(s.log_peak_estimated_bytes),cell(s.snapshot_time.count()),cell(s.build_time.count()),cell(s.replay_time.count()),s.catchup_wall_time ? cell(s.catchup_wall_time->count()) : "",s.target == IndexChoice::PGM ? cell(s.model_prepare_time.count()) : "",cell(s.cutover_lock_wait.count()),cell(s.cutover_time.count()),cell(s.reader_drain_time.count()),cell(s.reclamation_time.count()),cell(s.temporary_state_clear_time.count()),cell(s.total_time.count()),rebuild_count(s),"","",s.target==IndexChoice::PGM?"SortedBulkConstructionPlusPreparation":"IncrementalInsertConstruction",cell(m.ready_observed_ns),cell(m.publication_observed_ns),
            cell(s.physical_replay_operations),cell(s.compressed_batches),r.options.migration.compress_detached_replay ? cell(s.distinct_keys_across_batches) : "",cell(s.coalescing_time.count()),s.state == MigrationState::Cancelled ? cell(s.cancellation_latency.count()) : "",
            cell(s.scheduler_checkpoints),cell(s.scheduler_paced_checkpoints),cell(s.scheduler_pause_time.count()),
            cell(s.scheduler_decision_time.count()),cell(s.compression_estimation_time.count()),cell(s.selective_compressed_batches)});
    }
    files[5] << meta_header << ",ObservationNumber,WindowNumber,ActiveFamily,Recommendation,Action,Reason";
    if (r.options.followup_transitions) files[5] << ",ObservedMigrationState,ObservedMigrationTarget,ObservedCutoverCommitted";
    files[5] << '\n';
    for (const auto& d : r.decisions) {
        std::vector<std::string> fields{cell(d.operation_number), cell(d.window_number), to_string(d.active_family),
            cell(static_cast<int>(d.recommendation)), cell(static_cast<int>(d.action)), d.reason};
        if (r.options.followup_transitions) {
            fields.push_back(migration_state_name(d.migration_state));
            fields.push_back(d.migration_target ? to_string(*d.migration_target) : "");
            fields.push_back(cell(d.cutover_committed));
        }
        emit(files[5], r, std::move(fields));
    }
    if (r.options.controller.cost) {
        std::ofstream costs(directory / "decision_costs.csv");
        costs << "Window,Observation,Active,Candidate,Point,Range,Insert,Delete,Entries,Horizon,"
                 "ActiveLowerNsPerOp,TargetUpperNsPerOp,SavingsNs,ConstructionNs,PreparationNs,ReplayNs,"
                 "MigrationNs,NetNs,ProjectedMutations,TemporaryBytes,BudgetBytes,Eligible,Selected,"
                 "Action,Reason,ScoreReason,ObservedState,ObservedMigrationNs\n";
        for (const auto& d : r.decisions) for (const auto& s : d.scores)
            row(costs, {cell(d.window_number), cell(d.operation_number), to_string(d.active_family), to_string(s.target),
                        cell(d.workload.point_lookups), cell(d.workload.range_queries), cell(d.workload.inserts),
                        cell(d.workload.deletes), cell(d.observed_entries), cell(d.estimated_horizon),
                        cell(s.active_ns), cell(s.target_ns), cell(s.guaranteed_savings_ns), cell(s.construction_ns),
                        cell(s.preparation_ns), cell(s.replay_ns), cell(s.migration_ns), cell(s.net_ns),
                        cell(s.projected_mutations), cell(s.temporary_bytes), cell(d.resource_budget_bytes),
                        cell(s.eligible), cell(d.selected == s.target), cell(static_cast<int>(d.action)),
                        d.reason, s.reason, migration_state_name(d.migration_state), cell(d.observed_migration_ns)});
        costs.flush();
        if (!costs) throw std::runtime_error("Cannot write cost decisions");
        if (!r.options.controller.cost->stage_profiles.empty()) {
            std::ofstream stages(directory / "migration_stage_forecasts.csv");
            stages << "Window,Source,Target,Entries,SnapshotNs,BuildNs,ReplayNs,CatchupNs,PreparationNs,PublicationNs,ReaderDrainNs,ReclamationNs,TotalNs\n";
            for (const auto& d : r.decisions) for (const auto& score : d.scores) if (score.stages) {
                const auto& s = *score.stages;
                row(stages, {cell(d.window_number), to_string(s.source), to_string(s.target), cell(s.entries),
                    cell(s.snapshot_ns), cell(s.build_ns), cell(s.replay_ns), cell(s.catchup_ns),
                    cell(s.preparation_ns), cell(s.publication_ns), cell(s.reader_drain_ns),
                    cell(s.reclamation_ns), cell(s.total_ns)});
            }
            stages.flush();
            if (!stages) throw std::runtime_error("Cannot write stage forecasts");
        }
    }
    if (r.options.controller.admission) {
        std::ofstream stream(directory / "migration_admission.csv");
        stream << "Observation,Source,Target,Outcome,SuccessfulMutationsPerSecond,SnapshotNs,BuildNs,PreparationNs,PendingLogical,ProjectedPreReplay,ProjectedPeak,EstimatedBytes,NetNs,PersistentWindows,HorizonOperations,Selected,Action,BudgetBytes";
        const auto& memory_budget = r.options.controller.admission->event_memory_budget;
        if (memory_budget) stream << ",EventMemoryOutcome,EventMemoryForecastBytes,EventMemoryBudgetBytes";
        stream << '\n';
        for (const auto& d : r.decisions) for (const auto& [target, a] : d.admissions)
        {
            std::vector<std::string> fields{cell(d.operation_number), to_string(d.active_family), to_string(target), admission_outcome_name(a.outcome),
                         cell(a.observed_mutations_per_second), cell(a.snapshot_ns), cell(a.construction_ns), cell(a.preparation_ns),
                         cell(a.pending), cell(a.projected_pending), cell(a.projected_peak_pending), cell(a.temporary_bytes),
                         cell(a.net_ns), cell(a.persistence), cell(a.horizon), cell(d.selected == target), cell(static_cast<int>(d.action)),
                         cell(r.options.controller.admission->memory_budget_bytes)};
            if (memory_budget) {
                fields.push_back(memory_admission_outcome_name(a.memory ? a.memory->outcome : MemoryAdmissionOutcome::Hold));
                fields.push_back(a.memory ? cell(a.memory->predicted_bytes) : "");
                fields.push_back(cell(memory_budget->limit_bytes));
            }
            row(stream, fields);
        }
        stream.flush();
        if (!stream) throw std::runtime_error("Cannot write admission telemetry");
    }
    if (r.controlled_memory_decision) {
        std::ofstream forecast(directory / "controlled_memory_admission.csv");
        forecast << "Outcome,ForecastBytes,BudgetBytes,ProjectedLogBytes\n";
        row(forecast, {memory_admission_outcome_name(r.controlled_memory_decision->outcome),
            cell(r.controlled_memory_decision->predicted_bytes), cell(r.options.controlled_memory_budget->limit_bytes),
            cell(r.options.controlled_projected_log_bytes)});
        forecast.flush();
        if (!forecast) throw std::runtime_error("Cannot write controlled memory forecast");
    }
    if (r.options.migration.event_memory_profile) {
        constexpr std::array components{"Canonical", "Active", "Candidate", "Snapshot", "Pending", "Detached",
                                        "Compression", "Preserved", "Retired", "CandidateModel"};
        constexpr std::array events{"Start", "Snapshot", "Build", "Mutation", "Detach", "Replay", "Prepare",
                                    "Publish", "Drain", "Reclaim", "Cancel", "Finish"};
        std::ofstream profile(directory / "event_migration_memory.csv");
        profile << "MigrationOrdinal,State,SimultaneousPeakEstimatedBytes,IncrementalPeakEstimatedBytes,ThresholdBytes,AboveThresholdNs,TerminalReleasedEstimatedBytes";
        for (const auto* name : components) profile << ',' << name << "PeakBytes," << name << "AtCombinedPeakBytes";
        for (const auto* name : events) profile << ',' << name << "Events";
        profile << '\n';
        for (const auto& m : r.migrations) if (m.status.event_memory) {
            const auto& p = *m.status.event_memory;
            std::vector<std::string> fields{cell(m.generation), migration_state_name(m.status.state), cell(p.simultaneous_peak),
                cell(p.incremental_peak), cell(p.threshold), p.threshold ? cell(p.above_threshold.count()) : "", cell(p.terminal_release)};
            for (std::size_t n = 0; n < components.size(); ++n) {
                fields.push_back(cell(p.peaks[n]));
                fields.push_back(cell(p.at_combined_peak[n]));
            }
            for (auto count : p.events) fields.push_back(cell(count));
            row(profile, fields);
        }
        profile.flush();
        if (!profile) throw std::runtime_error("Cannot write event-driven memory profile");
    }
    if (r.options.controller.drift) {
        std::ofstream stream(directory / "drift_windows.csv");
        stream << "Observation,Ready,Pending,Confirmed,Regime,Distance,MixDistance,SkewDistance,RepeatedKeyFraction,ComputeNs\n";
        for (const auto& d : r.decisions) {
            const auto& s = *d.drift;
            row(stream, {cell(d.operation_number), cell(s.ready), cell(s.pending), cell(s.confirmed), cell(s.regime),
                         cell(s.distance), cell(s.mix_distance), cell(s.skew_distance), cell(s.repeated_key_fraction),
                         cell(d.drift_compute_ns)});
        }
        stream.flush();
        if (!stream) throw std::runtime_error("Cannot write workload drift telemetry");
    }
    if (r.options.scheduling_measurement) {
        std::ofstream schedule(directory / "migration_scheduler.csv");
        schedule << "ObservedNs,Stage,PendingLogical,SequenceLag,SampleCount,ForegroundP95Ns,TargetNs,WorkUnits,RequestedPauseUs,Reason\n";
        for (const auto& [observed, d] : r.schedule_events)
            row(schedule, {cell(observed), migration_state_name(d.stage), cell(d.pending), cell(d.sequence_lag),
                           cell(d.sample_count), d.sample_count >= 16 ? cell(d.foreground_p95.count()) : "",
                           cell(d.target.count()), cell(d.work_units), cell(d.requested_pause.count()),
                           migration_scheduling_reason(d.reason)});
        schedule.flush();
        if (!schedule) throw std::runtime_error("Cannot write scheduling telemetry");
    }
    files[6] << meta_header << ",ApplyObservedNs,ObservedMigrationOrdinal,MutationSequence,LogicalMutationsCovered\n";
    for (const auto& event : r.replay_events) emit(files[6],r,{cell(event.time_ns),cell(event.generation),cell(event.sequence),cell(event.logical_count)});
    files[7] << meta_header << ",StatusNominalEndNs,StatusReadStartNs,StatusReadEndNs,ObservedMigrationOrdinal,MigrationStage,SourceSequence,CandidateSequence,SequenceLag,PendingEntries,DetachedUnappliedEntries,CutoverCommitted,RetiredGenerationPresent,ActiveMutationSequence\n";
    for(const auto& p:r.observations) {
        const auto& s=p.status;
        emit(files[7],r,{cell(p.nominal_end_ns),cell(p.read_start_ns),cell(p.read_end_ns),cell(p.generation),migration_state_name(s.state),cell(s.source_sequence),cell(s.candidate_sequence),cell(s.sequence_lag),cell(s.pending_mutations),cell(s.in_flight_replay_unapplied),cell(s.cutover_committed),cell(s.retired_generation_present),cell(p.active_mutation_sequence)});
    }
    for (auto& f : files) { f.flush(); if (!f) throw std::runtime_error("Performance CSV write failed"); }
    if (r.options.memory_observations) {
        std::ofstream components(directory / "migration_components.csv");
        components << "ObservationNs,Stage,CanonicalLogicalBytes,SnapshotRetainedLogicalBytes,PreservedLogicalBytes,"
                      "PendingEstimatedBytes,DetachedEstimatedBytes,EducationalModelBytes,CandidateEntries,RetiredGenerationPresent\n";
        for (const auto& p : r.observations) {
            const auto& s = p.status;
            row(components, {cell(p.read_end_ns), migration_state_name(s.state), cell(s.canonical_estimated_logical_bytes),
                cell(s.retained_snapshot_estimated_logical_bytes), cell(s.preserved_value_estimated_bytes),
                cell(s.log_current_estimated_bytes - s.in_flight_replay_estimated_bytes),
                cell(s.in_flight_replay_estimated_bytes), cell(s.candidate_pgm_model_bytes),
                cell(s.candidate_entries), cell(s.retired_generation_present)});
        }
        components.flush();
        if (!components) throw std::runtime_error("Cannot write migration memory observations");
    }
    if (r.options.pressure_validation) {
        std::ofstream proof(directory / "pressure_validation.csv");
        proof << "TraceFingerprint,FinalActiveFamily,State,CutoverCommitted,OldIndexReclaimed,RetiredGenerationPresent,"
                 "RemainingPending,RemainingDetached,RemainingLog,RemainingPreserved,Valid\n";
        if (r.options.backend == PerformanceBackend::Online && r.migrations.size() == 1) {
            const auto& m = r.migrations.front().status;
            row(proof, {cell(r.fingerprint), r.final_active_family ? to_string(*r.final_active_family) : "",
                migration_state_name(m.state), cell(m.cutover_committed), cell(m.old_index_reclaimed),
                cell(m.retired_generation_present), cell(m.pending_mutations), cell(m.in_flight_replay_entries),
                cell(m.log_current_entries), cell(m.preserved_value_entries), cell(performance_result_valid(r))});
        }
        proof.flush();
        if (!proof) throw std::runtime_error("Pressure validation CSV write failed");
    }
    if (!r.options.followup_transitions) return;
    std::ofstream transitions(directory / "followup_transitions.csv");
    transitions << meta_header
        << ",TransitionOrdinal,TransitionMechanism,TriggerOperation,TransitionSource,TransitionTarget,State,Reason,"
           "DurationNs,SnapshotNs,ConstructionNs,ActiveReplayNs,CatchupWallNs,ModelPreparationNs,PublicationNs,GateWaitNs,"
           "CancellationToTerminalCleanupNs,TemporaryStateClearNs,SnapshotEntries,ConstructionCheckpointEntries,"
           "DiscardedConstructionCheckpointEntries,DiscardedAppliedReplayMutations,AppliedReplayMutations,CapturedMutations,"
           "CutoverCommitted,OldIndexReclaimed,RetiredGenerationPresent,RemainingLogEntries,RemainingPreservedEntries\n";
    for (const auto& m : r.migrations) {
        const auto& s = m.status;
        const bool cancelled = s.state == MigrationState::Cancelled;
        const auto stage = [](auto duration) { return duration.count() ? cell(duration.count()) : ""; };
        emit(transitions, r, {cell(m.generation), "OnlineMigration", "", to_string(s.source), to_string(s.target),
            migration_state_name(s.state), s.reason, cell(s.total_time.count()), stage(s.snapshot_time), stage(s.build_time),
            stage(s.replay_time), s.catchup_wall_time ? cell(s.catchup_wall_time->count()) : "",
            !r.options.backend_comparison || s.target == IndexChoice::PGM ? stage(s.model_prepare_time) : "",
            s.cutover_committed ? cell(s.cutover_time.count()) : "", s.cutover_committed ? cell(s.cutover_lock_wait.count()) : "",
            cancelled ? stage(s.cancellation_latency) : "", cell(s.temporary_state_clear_time.count()), cell(s.snapshot_entries),
            cell(m.build_checkpoint_entries), cancelled ? cell(m.build_checkpoint_entries) : "",
            cancelled ? cell(s.replayed_mutations) : "", cell(s.replayed_mutations), cell(s.captured_mutations),
            cell(s.cutover_committed), cell(s.old_index_reclaimed), cell(s.retired_generation_present),
            cell(s.log_current_entries), cell(s.preserved_value_entries)});
    }
    std::size_t ordinal = 0;
    for (const auto& event : r.historical_switches) {
        std::vector<std::string> fields{cell(++ordinal), "HistoricalSynchronousRebuild", cell(event.operation_number),
            to_string(event.old_choice), to_string(event.new_choice), "Completed", "", cell(event.duration.count())};
        fields.resize(28);
        emit(transitions, r, std::move(fields));
    }
    transitions.flush();
    if (!transitions) throw std::runtime_error("Follow-up transition CSV write failed");
}
