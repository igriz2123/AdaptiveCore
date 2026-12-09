#include "MatchedWorkloadExperiment.h"
#include "../index/BPlusTree.h"
#include "../index/PGMIndex.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <exception>
#include <limits>
#include <memory>
#include <stdexcept>
#include <thread>

namespace {
using Clock = std::chrono::steady_clock;
std::int64_t elapsed(Clock::time_point begin) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - begin).count();
}
bool terminal(MigrationState state) {
    return state == MigrationState::Idle || state == MigrationState::Completed ||
           state == MigrationState::Cancelled || state == MigrationState::Failed;
}
thread_local std::size_t observed_request_id = 0;

std::unique_ptr<Index> concrete(IndexChoice family, const OnlineMigrationOptions& options) {
    if (family == IndexChoice::BPlusTree) return std::make_unique<BPlusTree>(options.bplus_tree_order);
    if (family == IndexChoice::PGM) return std::make_unique<PGMIndex>(options.pgm_error_bound);
    throw std::invalid_argument("Matched initial/forced family must be BPlusTree or PGM");
}
TraceExpected execute(Index& index, const ChangingWorkloadRequest& request) {
    TraceExpected result;
    switch (request.operation) {
    case OperationType::Insert: index.insert(request.key, request.value); break;
    case OperationType::Delete: result.deleted = index.erase(request.key); break;
    case OperationType::PointLookup: result.point_value = index.find(request.key); break;
    case OperationType::RangeQuery: result.range_entries = index.range(request.key, request.upper_key); break;
    default: throw std::invalid_argument("Unknown operation");
    }
    return result;
}
bool equal(const TraceExpected& actual, const TraceExpected& expected) {
    return actual.point_value == expected.point_value && actual.deleted == expected.deleted &&
           actual.range_entries == expected.range_entries;
}

// One coarse backend mutex, also covering synchronous rebuild. The optional map
// exists ONLY for the additional forced-rebuild control, not the fixed indexes.
class BaselineFacade {
public:
    explicit BaselineFacade(const MatchedExperimentConfig& config) : config_(config) {
        if (config.configuration == MatchedConfiguration::AdaptiveIndex) {
            index_ = std::make_unique<AdaptiveIndex>(config.controller.window_size,
                config.controller.cooldown_windows, config.migration.bplus_tree_order,
                config.migration.pgm_error_bound);
            adaptive_ = static_cast<AdaptiveIndex*>(index_.get());
        } else {
            family_ = config.configuration == MatchedConfiguration::FixedPGM ? IndexChoice::PGM
                : config.configuration == MatchedConfiguration::FixedBPlusTree ? IndexChoice::BPlusTree
                : config.initial_family;
            index_ = concrete(family_, config.migration);
        }
    }
    void initialize(const WorkloadTrace& trace) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& entry : trace.initial_entries) {
            index_->insert(entry.first, entry.second);
            if (forced()) canonical_.emplace(entry);
        }
        if (adaptive_) {
            // Historical constructor starts Hash. Prime its existing public API
            // outside measurement, ending at an empty observation window.
            const auto budget = config_.controller.window_size * (config_.controller.cooldown_windows + 3);
            for (std::size_t count = 0;
                 adaptive_->current_choice() != config_.initial_family || adaptive_->current_window().total_operations != 0;
                 ++count) {
                if (count >= budget) throw std::logic_error("Could not prime historical AdaptiveIndex");
                if (config_.initial_family == IndexChoice::PGM) index_->find(trace.initial_entries.front().first);
                else index_->range(trace.initial_entries.front().first, trace.initial_entries.front().first);
            }
            setup_operations = adaptive_->operation_count();
            family_ = adaptive_->current_choice();
        }
        if (!adaptive_ && family_ == IndexChoice::PGM) index_->find(trace.initial_entries.front().first); // Untimed initial model readiness.
    }
    TraceExpected request(const TraceOperation& operation) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (pending_force_) {
            force_under_lock(pending_force_->first, pending_force_->second);
            pending_force_.reset();
        }
        const auto switches = adaptive_ ? adaptive_->switch_count() : 0;
        auto result = execute(*index_, operation.request);
        if (forced()) {
            if (operation.request.operation == OperationType::Insert)
                canonical_[operation.request.key] = operation.request.value;
            else if (operation.request.operation == OperationType::Delete) canonical_.erase(operation.request.key);
        }
        if (adaptive_ && adaptive_->switch_count() != switches) {
            const auto event = adaptive_->switch_events().back();
            MatchedMigrationRecord record;
            record.mechanism = "HistoricalAdaptiveRebuild";
            record.source = event.old_choice; record.target = event.new_choice;
            record.state = MigrationState::Completed;
            record.start_operation_id = operation.id;
            record.cutover_operation_id = record.completion_operation_id = operation.id;
            record.boundary_ids_exact = true;
            record.duration_ns = event.duration.count();
            records.push_back(std::move(record));
        }
        return result;
    }
    void arm_force(IndexChoice target, std::size_t boundary) {
        std::lock_guard<std::mutex> lock(mutex_);
        pending_force_ = std::make_pair(target, boundary);
    }
    void force_under_lock(IndexChoice target, std::size_t boundary) {
        const auto started = Clock::now();
        auto replacement = concrete(target, config_.migration);
        const auto copy_started = Clock::now();
        std::vector<Index::Entry> snapshot(canonical_.begin(), canonical_.end());
        const auto copy_time = elapsed(copy_started);
        const auto build_started = Clock::now();
        if (target == IndexChoice::PGM) static_cast<PGMIndex*>(replacement.get())->bulk_load(snapshot);
        else for (const auto& entry : snapshot) replacement->insert(entry.first, entry.second);
        const auto build_time = elapsed(build_started);
        const auto barrier_started = Clock::now();
        index_ = std::move(replacement);
        MatchedMigrationRecord record;
        record.mechanism = "ForcedSynchronousRebuild";
        record.source = family_; record.target = target;
        family_ = target;
        record.state = MigrationState::Completed;
        record.start_operation_id = boundary;
        record.cutover_operation_id = record.completion_operation_id = boundary;
        record.boundary_ids_exact = true;
        record.snapshot_ns = copy_time; record.build_ns = build_time;
        record.barrier_ns = elapsed(barrier_started);
        record.duration_ns = elapsed(started);
        records.push_back(std::move(record));
    }
    std::vector<Index::Entry> contents() {
        std::lock_guard<std::mutex> lock(mutex_);
        return index_->range(std::numeric_limits<int>::min(), std::numeric_limits<int>::max());
    }
    IndexChoice family() const { return family_; } // Setup-only, before clients.
    std::optional<std::size_t> pgm_model_count() const {
        if (config_.configuration != MatchedConfiguration::FixedPGM) return {};
        return static_cast<PGMIndex*>(index_.get())->model_rebuild_count_for_testing();
    }
    std::size_t setup_operations = 0;
    std::vector<MatchedMigrationRecord> records; // Read after all clients join.
private:
    bool forced() const { return config_.configuration == MatchedConfiguration::ForcedSynchronous; }
    MatchedExperimentConfig config_;
    std::mutex mutex_;
    std::unique_ptr<Index> index_;
    AdaptiveIndex* adaptive_ = nullptr;
    IndexChoice family_ = IndexChoice::BPlusTree;
    std::map<int, std::string> canonical_;
    std::optional<std::pair<IndexChoice, std::size_t>> pending_force_;
};

bool conflicts(const ChangingWorkloadRequest& left, const ChangingWorkloadRequest& right) {
    const auto writes = [](OperationType type) { return type == OperationType::Insert || type == OperationType::Delete; };
    if (!writes(left.operation) && !writes(right.operation)) return false;
    const int left_end = left.operation == OperationType::RangeQuery ? left.upper_key : left.key;
    const int right_end = right.operation == OperationType::RangeQuery ? right.upper_key : right.key;
    return left.key <= left_end && right.key <= right_end && left.key <= right_end && right.key <= left_end;
}
std::vector<std::pair<std::size_t, std::size_t>> waves(const WorkloadTrace& trace, const MatchedExperimentConfig& config) {
    std::vector<std::pair<std::size_t, std::size_t>> result;
    for (std::size_t begin = 0; begin < trace.operations.size();) {
        std::size_t end = begin + 1;
        while (end < trace.operations.size() && end - begin < config.clients &&
               trace.operations[end].phase_id == trace.operations[begin].phase_id &&
               !(config.mode == MatchedMode::Controlled && end == config.controlled_start_after)) {
            bool conflict = false;
            for (std::size_t prior = begin; prior < end; ++prior)
                conflict = conflict || conflicts(trace.operations[prior].request, trace.operations[end].request);
            if (conflict) break;
            ++end;
        }
        result.emplace_back(begin, end);
        begin = end;
    }
    return result;
}

// Persistent foreground clients. At most one request per client in a wave;
// deterministic assignment is (operation.id - 1) % clients.
class WaveClients {
public:
    WaveClients(std::size_t count, std::function<void(std::size_t)> execute_request)
        : count_(count), execute_(std::move(execute_request)) {
        try {
            for (std::size_t client = 0; client < count_; ++client)
                threads_.emplace_back([this, client] { worker(client); });
        } catch (...) { stop(); throw; }
    }
    ~WaveClients() { stop(); }
    void run(std::size_t begin, std::size_t end) {
        std::unique_lock<std::mutex> lock(mutex_);
        begin_ = begin; end_ = end; finished_ = 0; ++generation_;
        changed_.notify_all();
        changed_.wait(lock, [this] { return finished_ == count_; });
        if (error_) std::rethrow_exception(error_);
    }
private:
    void stop() {
        { std::lock_guard<std::mutex> lock(mutex_); stopping_ = true; }
        changed_.notify_all();
        for (auto& thread : threads_) if (thread.joinable()) thread.join();
    }
    void worker(std::size_t client) {
        std::size_t seen = 0;
        std::unique_lock<std::mutex> lock(mutex_);
        while (true) {
            changed_.wait(lock, [&] { return stopping_ || generation_ != seen; });
            if (stopping_) return;
            seen = generation_;
            const auto begin = begin_, end = end_;
            lock.unlock();
            try {
                for (auto operation = begin; operation < end; ++operation)
                    if (operation % count_ == client) execute_(operation);
            } catch (...) {
                std::lock_guard<std::mutex> error_lock(mutex_);
                if (!error_) error_ = std::current_exception();
            }
            lock.lock();
            ++finished_;
            changed_.notify_all();
        }
    }
    std::size_t count_, begin_ = 0, end_ = 0, generation_ = 0, finished_ = 0;
    bool stopping_ = false;
    std::function<void(std::size_t)> execute_;
    std::vector<std::thread> threads_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::exception_ptr error_;
};

class MigrationObservations {
public:
    OnlineAdaptiveIndex* index = nullptr;
    std::atomic<std::size_t> start_hint{0};
    std::atomic<std::size_t>* frontier = nullptr;
    std::vector<MatchedMigrationRecord> records;
    void stage(MigrationState state) {
        if (state != MigrationState::Snapshotting && state != MigrationState::DrainingOldReaders) return;
        const auto status = index->migration_status();
        const auto boundary = frontier->load();
        std::lock_guard<std::mutex> lock(mutex_);
        if (state == MigrationState::Snapshotting) {
            MatchedMigrationRecord record;
            record.mechanism = "OnlineMigration";
            record.start_operation_id = start_hint.load();
            record.source = status.source; record.target = status.target;
            record.state = state;
            record.snapshot_sequence = status.snapshot_sequence;
            records.push_back(std::move(record));
        } else if (!records.empty()) {
            records.back().cutover_operation_id = boundary;
            records.back().cutover_sequence = status.cutover_sequence;
        }
    }
    void archive() {
        const auto status = index->migration_status();
        if (!terminal(status.state) || status.state == MigrationState::Idle) return;
        const auto boundary = frontier->load();
        std::lock_guard<std::mutex> lock(mutex_);
        if (records.empty() || records.back().completion_operation_id) return;
        auto& record = records.back();
        record.state = status.state;
        record.completion_operation_id = boundary;
        record.duration_ns = status.total_time.count();
        record.snapshot_ns = status.snapshot_time.count(); record.build_ns = status.build_time.count();
        record.replay_ns = status.replay_time.count(); record.barrier_ns = status.cutover_time.count();
        record.drain_ns = status.reader_drain_time.count();
        record.replayed_mutations = status.replayed_mutations;
        record.replay_batches = status.replay_rounds;
        record.maximum_backlog = status.maximum_backlog;
        record.log_current_entries = status.log_current_entries;
        record.log_peak_entries = status.log_peak_entries;
        record.log_current_estimated_bytes = status.log_current_estimated_bytes;
        record.log_peak_estimated_bytes = status.log_peak_estimated_bytes;
        record.snapshot_entries = status.snapshot_entries;
        record.snapshot_estimated_logical_bytes = status.snapshot_estimated_logical_bytes;
        record.candidate_entries = status.candidate_entries;
        record.candidate_pgm_model_bytes = status.candidate_pgm_model_bytes;
        record.model_prepare_ns = status.model_prepare_time.count();
        record.cutover_lock_wait_ns = status.cutover_lock_wait.count();
        record.reclamation_ns = status.reclamation_time.count();
        record.source_sequence = status.source_sequence; record.candidate_sequence = status.candidate_sequence;
        record.sequence_lag = status.sequence_lag; record.maximum_observed_sequence_lag = status.maximum_observed_sequence_lag;
        record.queued_pending_entries = status.pending_mutations;
        record.in_flight_replay_entries = status.in_flight_replay_entries;
        record.in_flight_replay_unapplied = status.in_flight_replay_unapplied;
        record.in_flight_replay_estimated_bytes = status.in_flight_replay_estimated_bytes;
        record.new_key_inserts = status.new_key_inserts; record.existing_key_updates = status.existing_key_updates;
        record.successful_deletes = status.successful_deletes;
        record.candidate_pgm_model_rebuild_count = status.candidate_pgm_model_rebuild_count;
        record.preserved_value_entries = status.preserved_value_entries;
        record.preserved_value_estimated_bytes = status.preserved_value_estimated_bytes;
        record.preserved_value_peak_entries = status.preserved_value_peak_entries;
        record.preserved_value_peak_estimated_bytes = status.preserved_value_peak_estimated_bytes;
        record.temporary_state_clear_ns = status.temporary_state_clear_time.count();
        record.retired_generation_present = status.retired_generation_present;
        record.capture_interval_ns = status.capture_time.count();
        if (status.capture_time.count() > 0)
            record.arrival_mutations_per_second = static_cast<double>(status.captured_mutations) * 1e9 / status.capture_time.count();
        if (status.catchup_wall_time) {
            record.catchup_wall_ns = status.catchup_wall_time->count();
            if (*record.catchup_wall_ns > 0)
                record.effective_replay_mutations_per_second = static_cast<double>(status.replayed_mutations) * 1e9 / *record.catchup_wall_ns;
        }
        if (status.replay_time.count() > 0)
            record.replay_mutations_per_second = static_cast<double>(status.replayed_mutations) * 1e9 / status.replay_time.count();
        record.parity_violation = status.reason.find("Non-contiguous") != std::string::npos ||
            status.reason.find("replay delete mismatch") != std::string::npos ||
            status.state == MigrationState::Failed ||
            (status.state == MigrationState::Completed &&
             (!status.cutover_committed || status.candidate_sequence != status.cutover_sequence ||
              status.source_sequence != status.cutover_sequence || status.captured_mutations != status.replayed_mutations ||
              !status.old_index_reclaimed)) ||
            (status.state == MigrationState::Cancelled &&
             (status.cutover_committed || status.retired_generation_present || status.log_current_entries ||
              status.preserved_value_entries || status.pending_mutations));
        record.reason = status.reason;
    }
private:
    std::mutex mutex_;
};
}

const char* matched_configuration_name(MatchedConfiguration configuration) {
    switch (configuration) {
    case MatchedConfiguration::FixedBPlusTree: return "FixedBPlusTree";
    case MatchedConfiguration::FixedPGM: return "FixedPGM";
    case MatchedConfiguration::AdaptiveIndex: return "HistoricalAdaptiveIndex";
    case MatchedConfiguration::OnlineAdaptive: return "OnlineAdaptiveCore";
    case MatchedConfiguration::ForcedSynchronous: return "ForcedSynchronousRebuild";
    }
    return "Unknown";
}
const char* matched_mode_name(MatchedMode mode) { return mode == MatchedMode::Controlled ? "Controlled" : "WorkloadDriven"; }

MatchedRunResult ChangingWorkloadExperiment::run_matched(const WorkloadTrace& trace, const MatchedExperimentConfig& config) {
    if (config.run_id.empty() || (config.clients != 1 && config.clients != 4) ||
        trace.initial_entries.empty() || trace.operations.empty() || trace.expected.size() != trace.operations.size() ||
        config.settle_timeout.count() <= 0 || config.controller.window_size == 0 ||
        config.controller.persistence_windows == 0 ||
        (config.initial_family != IndexChoice::BPlusTree && config.initial_family != IndexChoice::PGM) ||
        (config.mode == MatchedMode::Controlled && config.controlled_start_after >= trace.operations.size()) ||
        (config.configuration == MatchedConfiguration::ForcedSynchronous && config.mode != MatchedMode::Controlled))
        throw std::invalid_argument("Invalid matched experiment configuration/trace");
    MatchedRunResult result;
    result.config = config; result.seed = trace.seed; result.trace_fingerprint = trace.fingerprint;
    result.trace_generator = trace.generator;
    result.trace_new_key_inserts = trace.new_key_inserts; result.trace_existing_key_updates = trace.existing_key_updates;
    result.trace_successful_deletes = trace.successful_deletes; result.trace_reinserts = trace.reinsert_after_delete;
    for (const auto& phase : trace.phases) result.phase_operation_counts.push_back(phase.end_operation - phase.begin_operation);
    result.initial_entries = trace.initial_entries.size(); result.total_operations = trace.operations.size();
    result.latency_samples.resize(trace.operations.size()); result.execution_counts.resize(trace.operations.size());
    std::vector<unsigned char> mismatches(trace.operations.size());
    auto done = std::make_unique<std::atomic<bool>[]>(trace.operations.size());
    for (std::size_t position = 0; position < trace.operations.size(); ++position) done[position].store(false);
    std::atomic<std::size_t> frontier{0}, start_requests{0}, cancellation_requests{0};
    MigrationObservations observations;
    observations.frontier = &frontier;
    std::unique_ptr<OnlineAdaptiveIndex> online;
    std::unique_ptr<OnlineMigrationController> controller;
    std::unique_ptr<BaselineFacade> baseline;
    const auto initialization_started = Clock::now();
    if (config.configuration == MatchedConfiguration::OnlineAdaptive) {
        auto migration = config.migration;
        const auto stage_hook = migration.on_stage;
        migration.on_stage = [&, stage_hook](MigrationState state) {
            observations.stage(state);
            if (stage_hook) stage_hook(state);
        };
        online = std::make_unique<OnlineAdaptiveIndex>(config.initial_family, migration);
        observations.index = online.get();
        for (const auto& entry : trace.initial_entries) online->insert(entry.first, entry.second);
        if (config.initial_family == IndexChoice::PGM) online->find(trace.initial_entries.front().first);
        result.actual_initial_family = config.initial_family;
        if (config.mode == MatchedMode::WorkloadDriven) {
            auto control = config.controller;
            const auto action_hook = control.on_before_action;
            control.on_before_action = [&, action_hook](OnlineMigrationAction action) {
                observations.archive(); // Retain terminal metrics before another start clears status.
                if (action == OnlineMigrationAction::StartMigration) {
                    observations.start_hint.store(observed_request_id);
                    ++start_requests;
                } else if (action == OnlineMigrationAction::RequestCancellation) ++cancellation_requests;
                if (action_hook) action_hook(action);
            };
            controller = std::make_unique<OnlineMigrationController>(*online, control);
        }
    } else {
        baseline = std::make_unique<BaselineFacade>(config);
        baseline->initialize(trace);
        result.actual_initial_family = baseline->family();
        result.legacy_setup_operations = baseline->setup_operations;
    }
    result.initialization_ns = elapsed(initialization_started);
    const auto pgm_initial_count = baseline ? baseline->pgm_model_count() : std::optional<std::size_t>{};
    const auto schedule = waves(trace, config);
    bool foreground_hook_called = false;
    const auto settle = [&] {
        if (!foreground_hook_called && config.on_foreground_complete) {
            foreground_hook_called = true;
            config.on_foreground_complete();
        }
        if (online) {
            if (!online->wait_for_migration(config.settle_timeout)) {
                online->cancel_migration();
                if (!online->wait_for_migration(config.settle_timeout))
                    throw std::runtime_error("Migration failed to settle before teardown");
            }
            observations.archive();
        }
    };
    auto clients = std::make_unique<WaveClients>(config.clients, [&](std::size_t position) {
        const auto& operation = trace.operations[position];
        observed_request_id = operation.id;
        const auto started = Clock::now();
        const auto actual = online ? execute(*online, operation.request) : baseline->request(operation);
        if (controller) controller->observe(operation.request.operation);
        result.latency_samples[position] = elapsed(started);
        ++result.execution_counts[position];
        mismatches[position] = !equal(actual, trace.expected[position]);
        done[position].store(true);
        auto completed = frontier.load();
        while (completed < trace.operations.size() && done[completed].load()) {
            if (frontier.compare_exchange_weak(completed, completed + 1)) ++completed;
        }
    });
    const auto run_started = Clock::now();
    try {
        for (const auto& wave : schedule) {
            if (config.mode == MatchedMode::Controlled && wave.first == config.controlled_start_after) {
                const auto target = config.initial_family == IndexChoice::PGM ? IndexChoice::BPlusTree : IndexChoice::PGM;
                if (online) {
                    observations.start_hint.store(wave.first);
                    ++start_requests;
                    result.forced_trigger_applied = online->start_migration(target);
                    if (!result.forced_trigger_applied) throw std::logic_error("Controlled migration was rejected");
                } else if (config.configuration == MatchedConfiguration::ForcedSynchronous) {
                    baseline->arm_force(target, wave.first);
                    result.forced_trigger_applied = true;
                }
            }
            clients->run(wave.first, wave.second);
        }
        result.foreground_ns = elapsed(run_started);
        clients.reset(); // Join foreground clients before settling or checking contents.
        settle();
    } catch (...) {
        clients.reset();
        settle();
        throw;
    }
    const auto validation_started = Clock::now();
    const auto final = online ? online->range(std::numeric_limits<int>::min(), std::numeric_limits<int>::max()) : baseline->contents();
    const std::vector<Index::Entry> expected(trace.final_reference.begin(), trace.final_reference.end());
    result.exact_reference_equal = final == expected;
    if (online) {
        result.active_mutation_sequence = online->mutation_sequence();
        result.expected_mutation_sequence = trace.initial_entries.size() + trace.new_key_inserts +
            trace.existing_key_updates + trace.successful_deletes;
        result.parity_violation = result.active_mutation_sequence != result.expected_mutation_sequence;
    }
    result.final_key_count = final.size();
    std::map<int, std::string> actual(final.begin(), final.end());
    for (const auto& entry : trace.final_reference) {
        const auto found = actual.find(entry.first);
        if (found == actual.end() || found->second != entry.second) ++result.logical_mismatch_count;
    }
    for (const auto& entry : actual) if (!trace.final_reference.count(entry.first)) ++result.logical_mismatch_count;
    for (std::size_t position = 0; position < trace.operations.size(); ++position) {
        result.result_mismatch_count += mismatches[position];
        result.trace_execution_complete = result.trace_execution_complete && result.execution_counts[position] == 1;
        result.duplicate_execution = result.duplicate_execution || result.execution_counts[position] > 1;
    }
    if (controller) result.decisions = controller->decision_events();
    result.migrations = online ? observations.records : baseline->records;
    for (const auto& migration : result.migrations) result.parity_violation = result.parity_violation || migration.parity_violation;
    result.start_requests = online ? start_requests.load() : result.migrations.size();
    result.cancellation_requests = cancellation_requests.load();
    result.final_validation_ns = elapsed(validation_started);
    if (pgm_initial_count) result.fixed_pgm_foreground_rebuild_count = *baseline->pgm_model_count() - *pgm_initial_count;
    controller.reset();
    online.reset(); // Destructor joins its worker even if terminal notification preceded exit.
    baseline.reset();
    result.total_ns = elapsed(run_started) - result.final_validation_ns;
    result.latency = BenchmarkRunner::summarize_latencies(result.latency_samples);
    if (result.foreground_ns > 0)
        result.foreground_operations_per_second = static_cast<double>(trace.operations.size()) * 1e9 / result.foreground_ns;
    result.teardown_complete = true;
    return result;
}
