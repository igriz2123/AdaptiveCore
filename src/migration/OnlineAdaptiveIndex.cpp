#include "OnlineAdaptiveIndex.h"

#include "MigrationBackend.h"

#include <algorithm>
#include <limits>
#include <stdexcept>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
using Clock = std::chrono::steady_clock;
std::chrono::nanoseconds elapsed(Clock::time_point begin) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - begin);
}
bool terminal(MigrationState state) {
    return state == MigrationState::Idle || state == MigrationState::Completed ||
           state == MigrationState::Cancelled || state == MigrationState::Failed;
}
struct MigrationStopped {};

class MigrationPacer {
public:
    MigrationPacer() {
#ifdef _WIN32
        timer_ = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002, TIMER_ALL_ACCESS);
#endif
    }
    ~MigrationPacer() {
#ifdef _WIN32
        if (timer_) CloseHandle(timer_);
#endif
    }
    void wait(std::chrono::microseconds delay) {
#ifdef _WIN32
        LARGE_INTEGER due;
        due.QuadPart = -delay.count() * 10;
        if (timer_ && SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE) &&
            WaitForSingleObject(timer_, 1) == WAIT_OBJECT_0) return;
        // This toolchain may round sub-millisecond sleep requests down to zero.
        Sleep(1);
#else
        std::this_thread::sleep_until(Clock::now() + delay);
#endif
    }

private:
#ifdef _WIN32
    HANDLE timer_ = nullptr;
#endif
};

thread_local std::chrono::nanoseconds* measured_wait = nullptr;
thread_local ForegroundLockTimes* split_wait = nullptr;

std::unique_lock<std::mutex> foreground_lock(std::mutex& mutex, bool gate = false) {
    if (!measured_wait) return std::unique_lock<std::mutex>(mutex);
    const auto began = Clock::now();
    std::unique_lock<std::mutex> lock(mutex);
    const auto wait = elapsed(began);
    *measured_wait += wait;
    if (split_wait) (gate ? split_wait->gate : split_wait->generation) += wait;
    return lock;
}
}

ForegroundWaitMeasurement::ForegroundWaitMeasurement(std::chrono::nanoseconds& wait, ForegroundLockTimes* split)
    : previous_(measured_wait), previous_split_(split_wait) {
    measured_wait = &wait;
    split_wait = split;
}

ForegroundWaitMeasurement::~ForegroundWaitMeasurement() {
    measured_wait = previous_;
    split_wait = previous_split_;
}

struct OnlineAdaptiveIndex::Generation {
    IndexChoice choice;
    const MigrationBackend* backend; // Non-owning, immutable process-lifetime strategy.
    std::unique_ptr<Index> index;
    mutable std::mutex data_mutex; // PGM find can mutate its model.
    std::mutex readers_mutex;
    std::condition_variable readers_changed;
    std::size_t readers = 0;
};

const char* migration_state_name(MigrationState state) {
    switch (state) {
    case MigrationState::Idle: return "Idle";
    case MigrationState::Snapshotting: return "Snapshotting";
    case MigrationState::Building: return "Building";
    case MigrationState::CatchingUp: return "CatchingUp";
    case MigrationState::ReadyToCutover: return "ReadyToCutover";
    case MigrationState::CuttingOver: return "CuttingOver";
    case MigrationState::DrainingOldReaders: return "DrainingOldReaders";
    case MigrationState::Completed: return "Completed";
    case MigrationState::Cancelled: return "Cancelled";
    case MigrationState::Failed: return "Failed";
    }
    return "Unknown";
}

const char* migration_scheduling_reason(MigrationSchedulingReason reason) {
    switch (reason) {
    case MigrationSchedulingReason::InsufficientSamples: return "insufficient recent samples";
    case MigrationSchedulingReason::Normal: return "within hysteresis band or below target";
    case MigrationSchedulingReason::Latency: return "foreground latency pressure";
    case MigrationSchedulingReason::Backlog: return "logical backlog pressure";
    case MigrationSchedulingReason::Deadline: return "migration deadline approaching";
    case MigrationSchedulingReason::FixedBudget: return "fixed background budget";
    }
    return "unknown";
}

OnlineAdaptiveIndex::ReadLease::ReadLease(std::shared_ptr<Generation> generation)
    : generation_(std::move(generation)) {
    std::lock_guard<std::mutex> lock(generation_->readers_mutex);
    ++generation_->readers;
}
OnlineAdaptiveIndex::ReadLease::ReadLease(ReadLease&& other) noexcept
    : generation_(std::move(other.generation_)) {}
OnlineAdaptiveIndex::ReadLease& OnlineAdaptiveIndex::ReadLease::operator=(ReadLease&& other) noexcept {
    if (this != &other) { release(); generation_ = std::move(other.generation_); }
    return *this;
}
void OnlineAdaptiveIndex::ReadLease::release() {
    if (!generation_) return;
    {
        std::lock_guard<std::mutex> lock(generation_->readers_mutex);
        --generation_->readers;
    }
    generation_->readers_changed.notify_all();
    generation_.reset();
}
OnlineAdaptiveIndex::ReadLease::~ReadLease() { release(); }
std::optional<std::string> OnlineAdaptiveIndex::ReadLease::find(int key) const {
    if (!generation_) throw std::logic_error("Moved-from read lease");
    auto lock = foreground_lock(generation_->data_mutex);
    return generation_->index->find(key);
}
std::vector<Index::Entry> OnlineAdaptiveIndex::ReadLease::range(int lower, int upper) const {
    if (!generation_) throw std::logic_error("Moved-from read lease");
    auto lock = foreground_lock(generation_->data_mutex);
    return generation_->index->range(lower, upper);
}
std::size_t OnlineAdaptiveIndex::ReadLease::size() const {
    if (!generation_) throw std::logic_error("Moved-from read lease");
    std::lock_guard<std::mutex> lock(generation_->data_mutex);
    return generation_->index->size();
}

OnlineAdaptiveIndex::OnlineAdaptiveIndex(IndexChoice initial, OnlineMigrationOptions options)
    : options_(std::move(options)) {
    if (!options_.snapshot_batch_size || !options_.replay_batch_size ||
        !options_.maximum_pending_mutations || options_.migration_timeout.count() <= 0)
        throw std::invalid_argument("Migration batches, backlog and timeout must be positive");
    if (options_.selective_detached_replay && options_.compress_detached_replay)
        throw std::invalid_argument("Choose one detached replay policy");
    if (options_.scheduler && (options_.scheduler->latency_target.count() <= 0 ||
        options_.scheduler->pause.count() <= 0 || options_.scheduler->pause > std::chrono::microseconds(500)))
        throw std::invalid_argument("Scheduling target and bounded pause must be positive");
    active_ = make_generation(initial);
    status_.source = status_.target = initial;
}
OnlineAdaptiveIndex::~OnlineAdaptiveIndex() {
    std::lock_guard<std::mutex> lifecycle(lifecycle_);
    shutdown_.store(true);
    cancel_.store(true);
    if (worker_.joinable()) worker_.join();
}
std::shared_ptr<OnlineAdaptiveIndex::Generation>
OnlineAdaptiveIndex::make_generation(IndexChoice choice) const {
    auto result = std::make_shared<Generation>();
    result->backend = &migration_backend_for(choice);
    result->choice = result->backend->choice();
    result->index = result->backend->create_empty({options_.bplus_tree_order, options_.pgm_error_bound});
    return result;
}
void OnlineAdaptiveIndex::require_healthy() const {
    if (poisoned_) throw std::runtime_error("Foreground index mutation failed; instance is fail-closed");
}
OnlineAdaptiveIndex::ReadLease OnlineAdaptiveIndex::acquire_read() const {
    auto lock = foreground_lock(gate_, true);
    require_healthy();
    return ReadLease(active_);
}
std::optional<std::string> OnlineAdaptiveIndex::find(int key) const {
    return acquire_read().find(key);
}
std::vector<Index::Entry> OnlineAdaptiveIndex::range(int lower, int upper) const {
    return acquire_read().range(lower, upper);
}
std::size_t OnlineAdaptiveIndex::size() const { return acquire_read().size(); }

void OnlineAdaptiveIndex::preserve_snapshot_value(int key) {
    if (!capture_ || !snapshot_open_ || (snapshot_cursor_ && key <= *snapshot_cursor_) ||
        snapshot_values_.count(key)) return;
    const auto existing = canonical_.find(key);
    snapshot_values_.emplace(key, existing == canonical_.end()
        ? std::optional<std::string>{} : std::optional<std::string>{existing->second});
    preserved_estimated_bytes_ += sizeof(decltype(snapshot_values_)::value_type) +
        (existing == canonical_.end() ? 0 : existing->second.size());
    status_.preserved_value_peak_entries = std::max(status_.preserved_value_peak_entries, snapshot_values_.size());
    status_.preserved_value_peak_estimated_bytes = std::max(status_.preserved_value_peak_estimated_bytes, preserved_estimated_bytes_);
}
std::size_t OnlineAdaptiveIndex::mutation_estimated_bytes(const Mutation& mutation) {
    return sizeof(Mutation) + (mutation.value ? mutation.value->size() : 0);
}
void OnlineAdaptiveIndex::close_capture() {
    if (capture_) status_.capture_time = elapsed(started_);
    capture_ = false;
}
void OnlineAdaptiveIndex::record_source_progress() {
    status_.source_sequence = sequence_;
    const auto lag = sequence_ - applied_candidate_sequence_.load();
    status_.maximum_observed_sequence_lag = std::max(status_.maximum_observed_sequence_lag, lag);
}
void OnlineAdaptiveIndex::discard_last_mutation() {
    status_.log_current_estimated_bytes -= mutation_estimated_bytes(pending_.back());
    pending_estimated_bytes_ -= mutation_estimated_bytes(pending_.back());
    --status_.log_current_entries;
    pending_.pop_back();
}
bool OnlineAdaptiveIndex::queue_mutation(const Mutation& mutation) {
    if (!capture_) return false;
    if (pending_.size() >= options_.maximum_pending_mutations) {
        status_.reason = "delta backlog limit";
        close_capture();
        cancellation_requested_at_ = Clock::now();
        cancel_.store(true);
        return false; // Foreground writes still proceed against the source.
    }
    pending_.push_back(mutation); // Allocate log storage before mutating the source.
    ++status_.log_current_entries;
    status_.log_current_estimated_bytes += mutation_estimated_bytes(mutation);
    pending_estimated_bytes_ += mutation_estimated_bytes(mutation);
    status_.log_peak_entries = std::max(status_.log_peak_entries, status_.log_current_entries);
    status_.log_peak_estimated_bytes = std::max(status_.log_peak_estimated_bytes, status_.log_current_estimated_bytes);
    return true;
}

void OnlineAdaptiveIndex::insert(int key, const std::string& value) {
    (void)insert_sequenced(key, value);
}
std::uint64_t OnlineAdaptiveIndex::insert_sequenced(int key, const std::string& value) {
    std::string prepared(value);
    if (options_.on_before_insert_gate) options_.on_before_insert_gate();
    auto gate = foreground_lock(gate_, true);
    require_healthy();
    if (sequence_ == std::numeric_limits<std::uint64_t>::max())
        throw std::overflow_error("Mutation sequence exhausted");
    preserve_snapshot_value(key);
    const bool queued = queue_mutation({sequence_ + 1, key, prepared});
    auto existing = canonical_.find(key);
    const bool added = existing == canonical_.end();
    try {
        if (added) existing = canonical_.emplace(key, prepared).first;
    } catch (...) {
        if (queued) discard_last_mutation();
        throw; // Active index has not been touched.
    }
    try {
        auto data = foreground_lock(active_->data_mutex);
        active_->index->insert(key, value);
    } catch (...) {
        if (queued) discard_last_mutation();
        if (added) canonical_.erase(existing);
        poisoned_ = true; // Existing backends do not guarantee rollback on allocation failure.
        close_capture();
        cancel_.store(true);
        throw;
    }
    if (options_.observe_memory_components || options_.event_memory_profile) {
        if (added) canonical_logical_bytes_ += sizeof(decltype(canonical_)::value_type);
        else canonical_logical_bytes_ -= existing->second.size();
        canonical_logical_bytes_ += prepared.size();
    }
    if (!added) existing->second = std::move(prepared);
    ++sequence_;
    if (queued) {
        record_source_progress();
        if (added) ++status_.new_key_inserts;
        else ++status_.existing_key_updates;
        ++status_.captured_mutations;
        status_.maximum_backlog = std::max(status_.maximum_backlog, pending_.size());
    }
    if (status_.event_memory && !terminal(status_.state)) account_memory(MigrationMemoryEvent::Mutation);
    return sequence_;
}
bool OnlineAdaptiveIndex::erase(int key) {
    return erase_sequenced(key).has_value();
}
std::optional<std::uint64_t> OnlineAdaptiveIndex::erase_sequenced(int key) {
    auto gate = foreground_lock(gate_, true);
    require_healthy();
    const auto existing = canonical_.find(key);
    if (existing == canonical_.end()) return std::nullopt;
    if (sequence_ == std::numeric_limits<std::uint64_t>::max())
        throw std::overflow_error("Mutation sequence exhausted");
    preserve_snapshot_value(key);
    const bool queued = queue_mutation({sequence_ + 1, key, std::nullopt});
    try {
        auto data = foreground_lock(active_->data_mutex);
        if (!active_->index->erase(key)) throw std::logic_error("Active/canonical delete mismatch");
    } catch (...) {
        if (queued) discard_last_mutation();
        poisoned_ = true;
        close_capture();
        cancel_.store(true);
        throw;
    }
    if (options_.observe_memory_components || options_.event_memory_profile)
        canonical_logical_bytes_ -= sizeof(decltype(canonical_)::value_type) + existing->second.size();
    canonical_.erase(existing);
    ++sequence_;
    if (queued) {
        record_source_progress();
        ++status_.successful_deletes;
        ++status_.captured_mutations;
        status_.maximum_backlog = std::max(status_.maximum_backlog, pending_.size());
    }
    if (status_.event_memory && !terminal(status_.state)) account_memory(MigrationMemoryEvent::Mutation);
    return sequence_;
}

bool OnlineAdaptiveIndex::start_migration(IndexChoice target) {
    (void)migration_backend_for(target); // Validate before taking lifecycle locks, as before.
    std::lock_guard<std::mutex> lifecycle(lifecycle_);
    {
        std::lock_guard<std::mutex> gate(gate_);
        require_healthy();
        if (!terminal(status_.state) || active_->choice == target) return false;
    }
    if (worker_.joinable()) worker_.join();
    {
        std::lock_guard<std::mutex> gate(gate_);
        status_ = {};
        if (options_.event_memory_profile) {
            status_.event_memory.emplace();
            status_.event_memory->threshold = options_.event_memory_threshold;
            account_memory(MigrationMemoryEvent::Start);
        }
        status_.source = active_->choice;
        status_.target = target;
        status_.snapshot_sequence = status_.candidate_sequence = sequence_;
        status_.source_sequence = sequence_;
        applied_candidate_sequence_.store(sequence_);
        status_.state = MigrationState::Snapshotting;
        snapshot_cursor_.reset();
        capture_ = snapshot_open_ = true;
        cancel_.store(false);
        cancellation_requested_at_.reset();
        started_ = Clock::now();
        deadline_ = started_ + options_.migration_timeout;
    }
    try { worker_ = std::thread(&OnlineAdaptiveIndex::run_migration, this, target); }
    catch (...) {
        finish(MigrationState::Failed, "worker creation failed", started_);
        throw;
    }
    return true;
}
bool OnlineAdaptiveIndex::cancel_migration() {
    std::lock_guard<std::mutex> gate(gate_);
    if (terminal(status_.state) || status_.cutover_committed) return false;
    if (!cancel_.load()) {
        status_.reason = "explicit cancellation";
        cancellation_requested_at_ = Clock::now();
    }
    close_capture();
    if (status_.event_memory) account_memory(MigrationMemoryEvent::Cancel);
    cancel_.store(true);
    return true;
}
bool OnlineAdaptiveIndex::wait_for_migration(std::chrono::milliseconds timeout) {
    std::unique_lock<std::mutex> gate(gate_);
    return finished_.wait_for(gate, timeout, [this] { return terminal(status_.state); });
}
IndexChoice OnlineAdaptiveIndex::current_choice() const {
    std::lock_guard<std::mutex> gate(gate_);
    return active_->choice;
}
std::uint64_t OnlineAdaptiveIndex::mutation_sequence() const {
    std::lock_guard<std::mutex> gate(gate_);
    return sequence_;
}
OnlineMigrationStatus OnlineAdaptiveIndex::migration_status() const {
    std::lock_guard<std::mutex> gate(gate_);
    auto result = status_;
    result.pending_mutations = pending_.size();
    result.candidate_sequence = applied_candidate_sequence_.load();
    result.sequence_lag = result.source_sequence - result.candidate_sequence;
    result.in_flight_replay_entries = result.log_current_entries - pending_.size();
    result.in_flight_replay_estimated_bytes = result.log_current_estimated_bytes - pending_estimated_bytes_;
    if (!terminal(result.state) && result.sequence_lag >= result.pending_mutations)
        result.in_flight_replay_unapplied = static_cast<std::size_t>(result.sequence_lag - result.pending_mutations);
    result.preserved_value_entries = snapshot_values_.size();
    result.preserved_value_estimated_bytes = preserved_estimated_bytes_;
    if (options_.observe_memory_components || options_.event_memory_profile)
        result.canonical_estimated_logical_bytes = canonical_logical_bytes_;
    return result;
}

void OnlineAdaptiveIndex::account_memory(MigrationMemoryEvent event) {
    status_.event_memory->observe(event, {canonical_logical_bytes_, canonical_logical_bytes_, candidate_payload_bytes_,
        snapshot_payload_bytes_, pending_estimated_bytes_, detached_payload_bytes_, compression_payload_bytes_,
        preserved_estimated_bytes_, retired_payload_bytes_, candidate_model_bytes_}, Clock::now());
}
bool OnlineAdaptiveIndex::stop_requested() {
    if (shutdown_.load() || cancel_.load()) return true;
    if (Clock::now() < deadline_) return false;
    std::lock_guard<std::mutex> gate(gate_);
    if (!cancel_.load()) {
        status_.reason = "migration deadline";
        cancellation_requested_at_ = Clock::now();
        close_capture();
        cancel_.store(true);
    }
    return true;
}
void OnlineAdaptiveIndex::check_stop() { if (stop_requested()) throw MigrationStopped{}; }

void OnlineAdaptiveIndex::observe_foreground_service(std::chrono::nanoseconds service) {
    if (!options_.scheduler || service.count() < 0) return;
    std::lock_guard<std::mutex> lock(scheduling_samples_mutex_);
    const auto now = Clock::now();
    if (now - last_sample_at_ > std::chrono::milliseconds(20)) scheduling_sample_count_ = 0;
    scheduling_samples_[scheduling_sample_count_++ % scheduling_samples_.size()] = service;
    last_sample_at_ = now;
}

void OnlineAdaptiveIndex::schedule_work(MigrationState stage) {
    constexpr std::size_t budget = 32;
    if (!options_.scheduler || ++scheduler_units_ < budget) return;
    scheduler_units_ = 0;
    const auto mode = options_.scheduler->mode;
    if (mode == MigrationSchedulingMode::FixedBudget) ++fixed_budget_checkpoints_;
    const auto began = Clock::now();
    MigrationSchedulingDecision decision{};
    decision.stage = stage;
    decision.work_units = budget;
    decision.target = options_.scheduler->latency_target;
    {
        std::lock_guard<std::mutex> gate(gate_);
        decision.pending = pending_.size();
        decision.sequence_lag = sequence_ - applied_candidate_sequence_.load();
    }
    decltype(scheduling_samples_) samples{};
    {
        std::lock_guard<std::mutex> lock(scheduling_samples_mutex_);
        if (began - last_sample_at_ <= std::chrono::milliseconds(20)) {
            samples = scheduling_samples_;
            decision.sample_count = std::min(scheduling_sample_count_, samples.size());
        }
    }
    if (decision.sample_count >= 16) {
        const auto percentile = samples.begin() + (decision.sample_count * 95 + 99) / 100 - 1;
        std::nth_element(samples.begin(), percentile, samples.begin() + decision.sample_count);
        decision.foreground_p95 = *percentile;
    }
    const auto high_backlog = std::max<std::size_t>(1, options_.maximum_pending_mutations / 4);
    if (deadline_ - began <= options_.migration_timeout / 4)
        decision.reason = MigrationSchedulingReason::Deadline;
    else if (decision.sequence_lag >= high_backlog)
        decision.reason = MigrationSchedulingReason::Backlog;
    else if (decision.sample_count < 16)
        decision.reason = MigrationSchedulingReason::InsufficientSamples;
    else {
        if (decision.foreground_p95 > decision.target) scheduler_throttled_ = true;
        else if (decision.foreground_p95 <= decision.target * .8) scheduler_throttled_ = false;
        decision.reason = scheduler_throttled_ ? MigrationSchedulingReason::Latency : MigrationSchedulingReason::Normal;
    }
    const bool resource_pressure = decision.reason == MigrationSchedulingReason::Backlog ||
                                   decision.reason == MigrationSchedulingReason::Deadline;
    if (mode == MigrationSchedulingMode::FixedBudget && fixed_budget_checkpoints_ == 8) {
        fixed_budget_checkpoints_ = 0;
        if (!resource_pressure) decision.reason = MigrationSchedulingReason::FixedBudget;
    }
    const bool pace = (mode == MigrationSchedulingMode::Adaptive && decision.reason == MigrationSchedulingReason::Latency) ||
                      decision.reason == MigrationSchedulingReason::FixedBudget;
    if (pace && !cancel_.load() && !shutdown_.load())
        decision.requested_pause = options_.scheduler->pause;
    const auto decision_ns = elapsed(began);
    std::chrono::nanoseconds pause_elapsed{0};
    if (decision.requested_pause.count()) {
        const auto pause_started = Clock::now();
        thread_local MigrationPacer pacer;
        pacer.wait(decision.requested_pause);
        pause_elapsed = elapsed(pause_started);
    }
    {
        std::lock_guard<std::mutex> gate(gate_);
        ++status_.scheduler_checkpoints;
        status_.scheduler_paced_checkpoints += decision.requested_pause.count() != 0;
        status_.scheduler_decision_time += decision_ns;
        status_.scheduler_pause_time += pause_elapsed;
    }
    if (options_.on_schedule) options_.on_schedule(decision);
}
void OnlineAdaptiveIndex::observe(MigrationState state) {
    {
        std::lock_guard<std::mutex> gate(gate_);
        status_.state = state;
    }
    if (options_.on_stage) options_.on_stage(state);
    check_stop();
}
void OnlineAdaptiveIndex::finish(MigrationState state, std::string reason, Clock::time_point started) {
    // Destroy temporary containers outside the admission gate.
    std::map<int, std::optional<std::string>> old_snapshot;
    std::deque<Mutation> old_log;
    {
        std::lock_guard<std::mutex> gate(gate_);
        close_capture();
        snapshot_open_ = false;
        old_snapshot.swap(snapshot_values_);
        old_log.swap(pending_);
        pending_estimated_bytes_ = preserved_estimated_bytes_ = 0;
    }
    const auto clear_started = Clock::now();
    old_snapshot.clear();
    old_log.clear();
    {
        std::lock_guard<std::mutex> gate(gate_);
        status_.state = state;
        status_.temporary_state_clear_time = elapsed(clear_started);
        status_.log_current_entries = status_.log_current_estimated_bytes = 0;
        if (status_.event_memory) {
            candidate_payload_bytes_ = candidate_model_bytes_ = snapshot_payload_bytes_ = 0;
            detached_payload_bytes_ = compression_payload_bytes_ = 0;
            account_memory(MigrationMemoryEvent::Finish);
        }
        if (options_.observe_memory_components) status_.retained_snapshot_estimated_logical_bytes = 0;
        if (!reason.empty()) status_.reason = std::move(reason);
        status_.total_time = elapsed(started);
        if (cancellation_requested_at_)
            status_.cancellation_latency = elapsed(*cancellation_requested_at_);
    }
    finished_.notify_all();
}

void OnlineAdaptiveIndex::run_migration(IndexChoice target) noexcept {
    const auto started = started_;
    std::shared_ptr<Generation> candidate;
    bool published = false;
    MigrationState timed_phase = MigrationState::Snapshotting;
    auto phase_started = started;
    bool preparing_model = false;
    bool replaying = false;
    std::optional<Clock::time_point> catchup_started;
    std::size_t partial_replayed = 0;
    std::size_t partial_physical = 0;
    scheduler_units_ = 0;
    fixed_budget_checkpoints_ = 0;
    scheduler_throttled_ = false;
    const auto record_partial = [&] {
        std::lock_guard<std::mutex> gate(gate_);
        status_.candidate_entries = candidate ? candidate->index->size() : 0;
        if (catchup_started) status_.catchup_wall_time = elapsed(*catchup_started);
        if (preparing_model) status_.model_prepare_time += elapsed(phase_started);
        else if (replaying) {
            status_.replay_time += elapsed(phase_started);
            status_.replayed_mutations += partial_replayed;
            status_.candidate_sequence += partial_replayed;
            status_.physical_replay_operations += partial_physical;
            ++status_.replay_rounds;
        }
        else if (timed_phase == MigrationState::Snapshotting) status_.snapshot_time = elapsed(phase_started);
        else if (timed_phase == MigrationState::Building) status_.build_time = elapsed(phase_started);
    };
    try {
        observe(MigrationState::Snapshotting);
        const auto snapshot_started = Clock::now();
        phase_started = snapshot_started;
        std::vector<Entry> snapshot;
        while (true) {
            check_stop();
            bool done = false;
            std::vector<Entry> batch;
            batch.reserve(options_.snapshot_batch_size);
            {
                std::lock_guard<std::mutex> gate(gate_);
                auto live = snapshot_cursor_ ? canonical_.upper_bound(*snapshot_cursor_) : canonical_.begin();
                auto saved = snapshot_cursor_ ? snapshot_values_.upper_bound(*snapshot_cursor_) : snapshot_values_.begin();
                for (std::size_t scanned = 0; scanned < options_.snapshot_batch_size; ++scanned) {
                    if (live == canonical_.end() && saved == snapshot_values_.end()) {
                        snapshot_open_ = false;
                        done = true;
                        break;
                    }
                    const int key = saved == snapshot_values_.end() ? live->first
                        : live == canonical_.end() ? saved->first : std::min(live->first, saved->first);
                    if (saved != snapshot_values_.end() && saved->first == key) {
                        if (saved->second) batch.emplace_back(key, *saved->second);
                        preserved_estimated_bytes_ -= sizeof(decltype(snapshot_values_)::value_type) +
                            (saved->second ? saved->second->size() : 0);
                        saved = snapshot_values_.erase(saved);
                    } else batch.emplace_back(key, live->second);
                    if (live != canonical_.end() && live->first == key) ++live;
                    snapshot_cursor_ = key;
                }
            }
            // Growth of the full snapshot vector is outside the admission gate.
            std::size_t batch_logical_bytes = 0;
            for (auto& entry : batch) {
                batch_logical_bytes += sizeof(Entry) + entry.second.size();
                snapshot.push_back(std::move(entry));
            }
            {
                std::lock_guard<std::mutex> gate(gate_);
                status_.snapshot_entries = snapshot.size();
                status_.snapshot_estimated_logical_bytes += batch_logical_bytes;
                if (options_.observe_memory_components)
                    status_.retained_snapshot_estimated_logical_bytes = status_.snapshot_estimated_logical_bytes;
                if (status_.event_memory) {
                    snapshot_payload_bytes_ = status_.snapshot_estimated_logical_bytes;
                    account_memory(MigrationMemoryEvent::Snapshot);
                }
            }
            if (options_.on_snapshot_batch) options_.on_snapshot_batch(snapshot.size());
            if (options_.scheduler) schedule_work(MigrationState::Snapshotting);
            if (done) break;
            std::this_thread::yield();
        }
        {
            std::lock_guard<std::mutex> gate(gate_);
            status_.snapshot_entries = snapshot.size();
            status_.snapshot_time = elapsed(snapshot_started);
        }
        timed_phase = MigrationState::Building;
        phase_started = Clock::now();
        observe(MigrationState::Building);
        const auto build_started = Clock::now();
        phase_started = build_started;
        candidate = make_generation(target);
        const auto mean_entry_bytes = options_.event_memory_profile && !snapshot.empty()
            ? snapshot_payload_bytes_ / snapshot.size() : 0;
        auto progress = options_.on_build_progress;
        if (options_.event_memory_profile) progress = [&](std::size_t entries) {
            if (entries != 0 && (entries == snapshot.size() || entries % 64 == 0)) {
                std::lock_guard<std::mutex> gate(gate_);
                const auto bytes = entries * mean_entry_bytes;
                if (candidate_payload_bytes_ != bytes) {
                    candidate_payload_bytes_ = bytes;
                    account_memory(MigrationMemoryEvent::Build);
                }
            }
            if (options_.on_build_progress) options_.on_build_progress(entries);
        };
        if (!candidate->backend->load_sorted_snapshot(
                *candidate->index, snapshot, [this] {
                    if (options_.scheduler) schedule_work(MigrationState::Building);
                    return stop_requested();
                },
                progress)) throw MigrationStopped{};
        if (options_.event_memory_profile) {
            const auto model = candidate->backend->model_stats(*candidate->index);
            std::lock_guard<std::mutex> gate(gate_);
            candidate_model_bytes_ = model.model_bytes.value_or(0);
            candidate_payload_bytes_ = snapshot_payload_bytes_;
            account_memory(MigrationMemoryEvent::Build);
        }
        std::vector<Entry>{}.swap(snapshot);
        {
            std::lock_guard<std::mutex> gate(gate_);
            if (options_.observe_memory_components) status_.retained_snapshot_estimated_logical_bytes = 0;
            if (status_.event_memory) {
                snapshot_payload_bytes_ = 0;
                account_memory(MigrationMemoryEvent::Snapshot);
            }
            status_.build_time = elapsed(build_started);
            status_.candidate_entries = candidate->index->size();
        }
        timed_phase = MigrationState::CatchingUp;
        catchup_started = Clock::now();
        std::uint64_t candidate_sequence;
        {
            std::lock_guard<std::mutex> gate(gate_);
            candidate_sequence = status_.snapshot_sequence;
        }
        while (true) {
            observe(MigrationState::CatchingUp);
            while (true) {
                check_stop();
                std::deque<Mutation> batch;
                std::size_t batch_estimated_bytes = 0;
                {
                    std::lock_guard<std::mutex> gate(gate_);
                    for (std::size_t count = 0; count < options_.replay_batch_size && !pending_.empty(); ++count) {
                        batch_estimated_bytes += mutation_estimated_bytes(pending_.front());
                        batch.push_back(std::move(pending_.front()));
                        pending_estimated_bytes_ -= mutation_estimated_bytes(batch.back());
                        pending_.pop_front();
                    }
                    if (status_.event_memory && !batch.empty()) {
                        detached_payload_bytes_ = batch_estimated_bytes;
                        account_memory(MigrationMemoryEvent::Detach);
                    }
                }
                if (batch.empty()) break;
                const auto replay_started = Clock::now();
                phase_started = replay_started;
                replaying = true;
                partial_replayed = 0;
                partial_physical = 0;
                bool compress = options_.compress_detached_replay;
                if (options_.selective_detached_replay) {
                    const auto began = Clock::now();
                    if (batch.size() >= 8) {
                        // Collisions evict a key and can hide a repeat. Requiring an
                        // exact key match keeps the estimate conservative.
                        std::array<std::optional<int>, 64> keys{};
                        std::size_t repeated = 0, deletes = 0;
                        for (const auto& mutation : batch) {
                            auto& slot = keys[static_cast<unsigned>(mutation.key) % keys.size()];
                            repeated += slot == mutation.key;
                            slot = mutation.key;
                            deletes += !mutation.value;
                        }
                        // Require more avoided calls on cheaper inline upsert paths.
                        const auto weight = target == IndexChoice::BPlusTree ? 2U
                            : target == IndexChoice::OfficialDynamicPGM ? 3U : 4U;
                        compress = repeated * weight + std::min(repeated, deletes) >= batch.size();
                    }
                    const auto spent = elapsed(began);
                    std::lock_guard<std::mutex> gate(gate_);
                    status_.compression_estimation_time += spent;
                    status_.selective_compressed_batches += compress;
                }
                if (compress) {
                    const auto coalescing_started = Clock::now();
                    std::map<int, std::uint64_t> last;
                    auto expected = candidate_sequence;
                    for (const auto& mutation : batch) {
                        check_stop();
                        if (mutation.sequence != ++expected)
                            throw std::logic_error("Non-contiguous compressed replay interval");
                        last[mutation.key] = mutation.sequence;
                    }
                    {
                        std::lock_guard<std::mutex> gate(gate_);
                        status_.coalescing_time += elapsed(coalescing_started);
                        status_.distinct_keys_across_batches += last.size();
                        if (status_.event_memory) {
                            compression_payload_bytes_ = last.size() * sizeof(decltype(last)::value_type);
                            account_memory(MigrationMemoryEvent::Replay);
                        }
                    }
                    for (const auto& mutation : batch) {
                        check_stop();
                        if (last.at(mutation.key) != mutation.sequence) continue;
                        if (options_.scheduler) schedule_work(MigrationState::CatchingUp);
                        if (options_.on_before_compressed_apply) options_.on_before_compressed_apply(mutation.key);
                        check_stop();
                        if (mutation.value) candidate->index->insert(mutation.key, *mutation.value);
                        // A terminal delete can represent a batch-internal insert/delete
                        // pair for a key absent at the start of the interval.
                        else candidate->index->erase(mutation.key);
                        ++partial_physical;
                    }
                    check_stop();
                    candidate_sequence = expected;
                    partial_replayed = batch.size();
                    applied_candidate_sequence_.store(candidate_sequence);
                    if (options_.on_replay_progress) options_.on_replay_progress(candidate_sequence, 0);
                } else {
                    for (const auto& mutation : batch) {
                        check_stop();
                        if (mutation.sequence != candidate_sequence + 1)
                            throw std::logic_error("Non-contiguous migration replay");
                        if (options_.scheduler) {
                            schedule_work(MigrationState::CatchingUp);
                            check_stop();
                        }
                        if (mutation.value) candidate->index->insert(mutation.key, *mutation.value);
                        else if (!candidate->index->erase(mutation.key))
                            throw std::logic_error("Migration replay delete mismatch");
                        candidate_sequence = mutation.sequence;
                        applied_candidate_sequence_.store(candidate_sequence);
                        ++partial_replayed;
                        ++partial_physical;
                        if (options_.on_replay_progress)
                            options_.on_replay_progress(candidate_sequence, batch.size() - partial_replayed);
                    }
                }
                replaying = false;
                const auto batch_entries = batch.size();
                batch.clear(); // Release records before lowering retained-record counters.
                {
                    std::lock_guard<std::mutex> gate(gate_);
                    status_.candidate_sequence = candidate_sequence;
                    status_.replayed_mutations += batch_entries;
                    status_.physical_replay_operations += partial_physical;
                    if (compress) ++status_.compressed_batches;
                    status_.log_current_entries -= batch_entries;
                    status_.log_current_estimated_bytes -= batch_estimated_bytes;
                    if (status_.event_memory) {
                        detached_payload_bytes_ = compression_payload_bytes_ = 0;
                        candidate_payload_bytes_ = candidate->index->size() * mean_entry_bytes;
                        account_memory(MigrationMemoryEvent::Replay);
                    }
                    ++status_.replay_rounds;
                    status_.replay_time += elapsed(replay_started);
                }
            }
            const auto prepare_started = Clock::now();
            preparing_model = true;
            phase_started = prepare_started;
            if (!candidate->backend->prepare_for_reads(*candidate->index,
                    [this] {
                        if (options_.scheduler) schedule_work(MigrationState::CatchingUp);
                        return stop_requested();
                    })) throw MigrationStopped{};
            {
                std::lock_guard<std::mutex> gate(gate_);
                status_.model_prepare_time += elapsed(prepare_started);
                const auto model = candidate->backend->model_stats(*candidate->index);
                status_.candidate_pgm_model_bytes = model.model_bytes;
                status_.candidate_pgm_model_rebuild_count = model.model_rebuild_count;
                if (status_.event_memory) {
                    candidate_model_bytes_ = model.model_bytes.value_or(0);
                    account_memory(MigrationMemoryEvent::Prepare);
                }
            }
            preparing_model = false;
            observe(MigrationState::ReadyToCutover);
            check_stop();
            const auto lock_started = Clock::now();
            std::shared_ptr<Generation> old;
            {
                std::unique_lock<std::mutex> gate(gate_);
                status_.cutover_lock_wait += elapsed(lock_started);
                if (cancel_.load() || shutdown_.load()) throw MigrationStopped{};
                if (Clock::now() >= deadline_) {
                    status_.reason = "migration deadline";
                    cancellation_requested_at_ = Clock::now();
                    close_capture();
                    cancel_.store(true);
                    throw MigrationStopped{};
                }
                if (!pending_.empty() || candidate_sequence != sequence_) continue;
                const auto barrier_started = Clock::now();
                status_.state = MigrationState::CuttingOver;
                old = std::move(active_);
                status_.retired_generation_present = true;
                active_ = std::move(candidate);
                close_capture();
                published = status_.cutover_committed = true;
                status_.cutover_sequence = candidate_sequence;
                status_.catchup_wall_time = elapsed(*catchup_started);
                status_.candidate_entries = active_->index->size();
                status_.state = MigrationState::DrainingOldReaders;
                status_.cutover_time = elapsed(barrier_started);
                if (status_.event_memory) {
                    retired_payload_bytes_ = canonical_logical_bytes_;
                    candidate_payload_bytes_ = candidate_model_bytes_ = 0;
                    account_memory(MigrationMemoryEvent::Publish);
                    account_memory(MigrationMemoryEvent::Drain);
                }
            }
            // No further cancellation can reverse publication.
            const auto drain_started = Clock::now();
            if (options_.on_stage) {
                try { options_.on_stage(MigrationState::DrainingOldReaders); }
                catch (const std::exception& error) {
                    std::lock_guard<std::mutex> gate(gate_);
                    status_.reason = std::string("post-cutover observer failure: ") + error.what();
                } catch (...) {
                    std::lock_guard<std::mutex> gate(gate_);
                    status_.reason = "post-cutover observer failure";
                }
            }
            {
                std::unique_lock<std::mutex> readers(old->readers_mutex);
                while ((old->readers != 0 || old.use_count() != 1) && !shutdown_.load())
                    old->readers_changed.wait_for(readers, std::chrono::milliseconds(10));
            }
            const auto drain_time = elapsed(drain_started);
            bool reclaimed;
            {
                std::lock_guard<std::mutex> readers(old->readers_mutex);
                reclaimed = old->readers == 0 && old.use_count() == 1;
            }
            const auto reclaim_started = Clock::now();
            old.reset(); // If shutting down, outstanding leases still own their generation.
            {
                std::lock_guard<std::mutex> gate(gate_);
                status_.reader_drain_time = drain_time;
                status_.reclamation_time = elapsed(reclaim_started);
                status_.old_index_reclaimed = reclaimed;
                status_.retired_generation_present = false;
                if (status_.event_memory && reclaimed) {
                    retired_payload_bytes_ = 0;
                    account_memory(MigrationMemoryEvent::Reclaim);
                }
            }
            finish(MigrationState::Completed, {}, started);
            return;
        }
    } catch (const MigrationStopped&) {
        record_partial();
        candidate.reset();
        finish(MigrationState::Cancelled, {}, started);
    } catch (const std::exception& error) {
        if (!published) record_partial();
        candidate.reset();
        finish(MigrationState::Failed, error.what(), started);
    } catch (...) {
        if (!published) record_partial();
        candidate.reset();
        finish(MigrationState::Failed, "unknown worker failure", started);
    }
}
