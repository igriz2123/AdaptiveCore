#include "OnlineAdaptiveIndex.h"

#include "../index/BPlusTree.h"
#include "../index/PGMIndex.h"

#include <algorithm>
#include <limits>
#include <stdexcept>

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
}

struct OnlineAdaptiveIndex::Generation {
    IndexChoice choice;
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
    std::lock_guard<std::mutex> lock(generation_->data_mutex);
    return generation_->index->find(key);
}
std::vector<Index::Entry> OnlineAdaptiveIndex::ReadLease::range(int lower, int upper) const {
    if (!generation_) throw std::logic_error("Moved-from read lease");
    std::lock_guard<std::mutex> lock(generation_->data_mutex);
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
    result->choice = choice;
    if (choice == IndexChoice::BPlusTree)
        result->index = std::make_unique<BPlusTree>(options_.bplus_tree_order);
    else if (choice == IndexChoice::PGM)
        result->index = std::make_unique<PGMIndex>(options_.pgm_error_bound);
    else throw std::invalid_argument("Online migration supports BPlusTree and PGM only");
    return result;
}
void OnlineAdaptiveIndex::require_healthy() const {
    if (poisoned_) throw std::runtime_error("Foreground index mutation failed; instance is fail-closed");
}
OnlineAdaptiveIndex::ReadLease OnlineAdaptiveIndex::acquire_read() const {
    std::lock_guard<std::mutex> lock(gate_);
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
}
bool OnlineAdaptiveIndex::queue_mutation(const Mutation& mutation) {
    if (!capture_) return false;
    if (pending_.size() >= options_.maximum_pending_mutations) {
        status_.reason = "delta backlog limit";
        capture_ = false;
        cancellation_requested_at_ = Clock::now();
        cancel_.store(true);
        return false; // Foreground writes still proceed against the source.
    }
    pending_.push_back(mutation); // Allocate log storage before mutating the source.
    return true;
}

void OnlineAdaptiveIndex::insert(int key, const std::string& value) {
    std::string prepared(value);
    if (options_.on_before_insert_gate) options_.on_before_insert_gate();
    std::lock_guard<std::mutex> gate(gate_);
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
        if (queued) pending_.pop_back();
        throw; // Active index has not been touched.
    }
    try {
        std::lock_guard<std::mutex> data(active_->data_mutex);
        active_->index->insert(key, value);
    } catch (...) {
        if (queued) pending_.pop_back();
        if (added) canonical_.erase(existing);
        poisoned_ = true; // Existing backends do not guarantee rollback on allocation failure.
        capture_ = false;
        cancel_.store(true);
        throw;
    }
    if (!added) existing->second = std::move(prepared);
    ++sequence_;
    if (queued) {
        ++status_.captured_mutations;
        status_.maximum_backlog = std::max(status_.maximum_backlog, pending_.size());
    }
}
bool OnlineAdaptiveIndex::erase(int key) {
    std::lock_guard<std::mutex> gate(gate_);
    require_healthy();
    const auto existing = canonical_.find(key);
    if (existing == canonical_.end()) return false;
    if (sequence_ == std::numeric_limits<std::uint64_t>::max())
        throw std::overflow_error("Mutation sequence exhausted");
    preserve_snapshot_value(key);
    const bool queued = queue_mutation({sequence_ + 1, key, std::nullopt});
    try {
        std::lock_guard<std::mutex> data(active_->data_mutex);
        if (!active_->index->erase(key)) throw std::logic_error("Active/canonical delete mismatch");
    } catch (...) {
        if (queued) pending_.pop_back();
        poisoned_ = true;
        capture_ = false;
        cancel_.store(true);
        throw;
    }
    canonical_.erase(existing);
    ++sequence_;
    if (queued) {
        ++status_.captured_mutations;
        status_.maximum_backlog = std::max(status_.maximum_backlog, pending_.size());
    }
    return true;
}

bool OnlineAdaptiveIndex::start_migration(IndexChoice target) {
    if (target != IndexChoice::PGM && target != IndexChoice::BPlusTree)
        throw std::invalid_argument("Online migration supports BPlusTree and PGM only");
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
        status_.source = active_->choice;
        status_.target = target;
        status_.snapshot_sequence = status_.candidate_sequence = sequence_;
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
    capture_ = false;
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
    return result;
}
bool OnlineAdaptiveIndex::stop_requested() {
    if (shutdown_.load() || cancel_.load()) return true;
    if (Clock::now() < deadline_) return false;
    std::lock_guard<std::mutex> gate(gate_);
    if (!cancel_.load()) {
        status_.reason = "migration deadline";
        cancellation_requested_at_ = Clock::now();
        capture_ = false;
        cancel_.store(true);
    }
    return true;
}
void OnlineAdaptiveIndex::check_stop() { if (stop_requested()) throw MigrationStopped{}; }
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
        capture_ = snapshot_open_ = false;
        old_snapshot.swap(snapshot_values_);
        old_log.swap(pending_);
    }
    old_snapshot.clear();
    old_log.clear();
    {
        std::lock_guard<std::mutex> gate(gate_);
        status_.state = state;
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
    std::size_t partial_replayed = 0;
    const auto record_partial = [&] {
        std::lock_guard<std::mutex> gate(gate_);
        status_.candidate_entries = candidate ? candidate->index->size() : 0;
        if (preparing_model) status_.model_prepare_time += elapsed(phase_started);
        else if (replaying) {
            status_.replay_time += elapsed(phase_started);
            status_.replayed_mutations += partial_replayed;
            status_.candidate_sequence += partial_replayed;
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
                        saved = snapshot_values_.erase(saved);
                    } else batch.emplace_back(key, live->second);
                    if (live != canonical_.end() && live->first == key) ++live;
                    snapshot_cursor_ = key;
                }
            }
            // Growth of the full snapshot vector is outside the admission gate.
            for (auto& entry : batch) snapshot.push_back(std::move(entry));
            {
                std::lock_guard<std::mutex> gate(gate_);
                status_.snapshot_entries = snapshot.size();
            }
            if (options_.on_snapshot_batch) options_.on_snapshot_batch(snapshot.size());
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
        if (target == IndexChoice::PGM) {
            if (!static_cast<PGMIndex*>(candidate->index.get())->bulk_load_sorted(
                    snapshot, [this, &candidate] {
                        if (options_.on_build_progress)
                            options_.on_build_progress(candidate->index->size());
                        return stop_requested();
                    })) throw MigrationStopped{};
        } else {
            for (const auto& [key, value] : snapshot) {
                check_stop();
                candidate->index->insert(key, value);
                if (options_.on_build_progress)
                    options_.on_build_progress(candidate->index->size());
            }
        }
        std::vector<Entry>{}.swap(snapshot);
        {
            std::lock_guard<std::mutex> gate(gate_);
            status_.build_time = elapsed(build_started);
            status_.candidate_entries = candidate->index->size();
        }
        timed_phase = MigrationState::CatchingUp;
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
                {
                    std::lock_guard<std::mutex> gate(gate_);
                    for (std::size_t count = 0; count < options_.replay_batch_size && !pending_.empty(); ++count) {
                        batch.push_back(std::move(pending_.front()));
                        pending_.pop_front();
                    }
                }
                if (batch.empty()) break;
                const auto replay_started = Clock::now();
                phase_started = replay_started;
                replaying = true;
                partial_replayed = 0;
                for (const auto& mutation : batch) {
                    check_stop();
                    if (mutation.sequence != candidate_sequence + 1)
                        throw std::logic_error("Non-contiguous migration replay");
                    if (mutation.value) candidate->index->insert(mutation.key, *mutation.value);
                    else if (!candidate->index->erase(mutation.key))
                        throw std::logic_error("Migration replay delete mismatch");
                    candidate_sequence = mutation.sequence;
                    ++partial_replayed;
                    if (options_.on_replay_progress)
                        options_.on_replay_progress(candidate_sequence, batch.size() - partial_replayed);
                }
                replaying = false;
                {
                    std::lock_guard<std::mutex> gate(gate_);
                    status_.candidate_sequence = candidate_sequence;
                    status_.replayed_mutations += batch.size();
                    ++status_.replay_rounds;
                    status_.replay_time += elapsed(replay_started);
                }
            }
            const auto prepare_started = Clock::now();
            preparing_model = true;
            phase_started = prepare_started;
            if (target == IndexChoice::PGM &&
                !static_cast<PGMIndex*>(candidate->index.get())->prepare_for_reads(
                    [this] { return stop_requested(); })) throw MigrationStopped{};
            {
                std::lock_guard<std::mutex> gate(gate_);
                status_.model_prepare_time += elapsed(prepare_started);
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
                    capture_ = false;
                    cancel_.store(true);
                    throw MigrationStopped{};
                }
                if (!pending_.empty() || candidate_sequence != sequence_) continue;
                const auto barrier_started = Clock::now();
                status_.state = MigrationState::CuttingOver;
                old = std::move(active_);
                active_ = std::move(candidate);
                capture_ = false;
                published = status_.cutover_committed = true;
                status_.cutover_sequence = candidate_sequence;
                status_.candidate_entries = active_->index->size();
                status_.state = MigrationState::DrainingOldReaders;
                status_.cutover_time = elapsed(barrier_started);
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
