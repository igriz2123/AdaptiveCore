#pragma once

#include "../adaptive/IndexChoice.h"
#include "../index/Index.h"
#include "MigrationMemoryProfile.h"

#include <atomic>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

enum class MigrationState {
    Idle, Snapshotting, Building, CatchingUp, ReadyToCutover,
    CuttingOver, DrainingOldReaders, Completed, Cancelled, Failed
};

enum class MigrationSchedulingMode { Adaptive, MeasureOnly, FixedBudget };

struct MigrationSchedulingOptions {
    std::chrono::nanoseconds latency_target{250000};
    std::chrono::microseconds pause{100};
    MigrationSchedulingMode mode = MigrationSchedulingMode::Adaptive;
};

enum class MigrationSchedulingReason { InsufficientSamples, Normal, Latency, Backlog, Deadline, FixedBudget };
const char* migration_scheduling_reason(MigrationSchedulingReason reason);

// Thread-local instrumentation scope for one foreground index call.
struct ForegroundLockTimes {
    std::chrono::nanoseconds gate{0}, generation{0};
};

class ForegroundWaitMeasurement {
public:
    explicit ForegroundWaitMeasurement(std::chrono::nanoseconds& wait, ForegroundLockTimes* split = nullptr);
    ~ForegroundWaitMeasurement();
    ForegroundWaitMeasurement(const ForegroundWaitMeasurement&) = delete;
    ForegroundWaitMeasurement& operator=(const ForegroundWaitMeasurement&) = delete;

private:
    std::chrono::nanoseconds* previous_;
    ForegroundLockTimes* previous_split_;
};

struct MigrationSchedulingDecision {
    MigrationState stage;
    std::uint64_t sequence_lag;
    std::size_t pending, sample_count, work_units;
    std::chrono::nanoseconds foreground_p95, target;
    std::chrono::microseconds requested_pause;
    MigrationSchedulingReason reason;
};

const char* migration_state_name(MigrationState state);

struct OnlineMigrationOptions {
    std::size_t snapshot_batch_size = 32;
    std::size_t replay_batch_size = 64;
    std::size_t maximum_pending_mutations = 4096;
    std::size_t bplus_tree_order = 4;
    std::size_t pgm_error_bound = 32;
    std::chrono::milliseconds migration_timeout{30000};
    // Optional observation/test hooks, always outside internal locks.
    // Hooks must return promptly and must not invoke start/wait/destruction.
    std::function<void(MigrationState)> on_stage;
    std::function<void(std::size_t)> on_snapshot_batch;
    // Candidate entries copied/inserted so far; PGM reports at its existing
    // cooperative checkpoints. A count between zero and snapshot size proves
    // construction has started and has not finished.
    std::function<void(std::size_t)> on_build_progress;
    // Applied sequence and entries remaining in the detached replay batch.
    std::function<void(std::uint64_t, std::size_t)> on_replay_progress;
    // Foreground-side hook after value preparation, immediately before admission.
    // All other hooks run on the worker.
    std::function<void()> on_before_insert_gate;
    // Apply the terminal effect per key in each detached contiguous batch.
    bool compress_detached_replay = false;
    bool selective_detached_replay = false;
    bool observe_memory_components = false;
    bool event_memory_profile = false;
    std::size_t event_memory_threshold = 0;
    // Optional fault/coordination hook before a compressed physical application.
    std::function<void(int)> on_before_compressed_apply;
    std::optional<MigrationSchedulingOptions> scheduler;
    std::function<void(const MigrationSchedulingDecision&)> on_schedule;
};

struct OnlineMigrationStatus {
    MigrationState state = MigrationState::Idle;
    IndexChoice source = IndexChoice::BPlusTree;
    IndexChoice target = IndexChoice::BPlusTree;
    std::uint64_t snapshot_sequence = 0;
    std::uint64_t candidate_sequence = 0;
    std::uint64_t cutover_sequence = 0;
    std::size_t snapshot_entries = 0;
    std::size_t candidate_entries = 0;
    std::size_t captured_mutations = 0;
    std::size_t replayed_mutations = 0;
    std::size_t physical_replay_operations = 0;
    std::size_t compressed_batches = 0;
    std::size_t distinct_keys_across_batches = 0;
    std::chrono::nanoseconds coalescing_time{0};
    std::chrono::nanoseconds compression_estimation_time{0};
    std::size_t selective_compressed_batches = 0;
    std::size_t scheduler_checkpoints = 0, scheduler_paced_checkpoints = 0;
    std::chrono::nanoseconds scheduler_pause_time{0}, scheduler_decision_time{0};
    std::size_t pending_mutations = 0;
    std::size_t maximum_backlog = 0;
    std::size_t replay_rounds = 0;
    // Retained records: pending queue PLUS detached replay batch, including
    // provisional records. Estimate = sizeof(Mutation) + value.size(); excludes
    // deque blocks/allocator overhead and may double-count inline string bytes.
    std::size_t log_current_entries = 0, log_peak_entries = 0;
    std::size_t log_current_estimated_bytes = 0, log_peak_estimated_bytes = 0;
    std::size_t snapshot_estimated_logical_bytes = 0;
    std::optional<std::size_t> canonical_estimated_logical_bytes, retained_snapshot_estimated_logical_bytes;
    std::optional<MigrationMemoryProfile> event_memory;
    std::optional<std::size_t> candidate_pgm_model_bytes;
    std::uint64_t source_sequence = 0, sequence_lag = 0, maximum_observed_sequence_lag = 0;
    std::size_t in_flight_replay_entries = 0, in_flight_replay_estimated_bytes = 0;
    std::size_t in_flight_replay_unapplied = 0;
    std::size_t new_key_inserts = 0, existing_key_updates = 0, successful_deletes = 0;
    std::optional<std::size_t> candidate_pgm_model_rebuild_count;
    std::chrono::nanoseconds capture_time{0};
    std::optional<std::chrono::nanoseconds> catchup_wall_time;
    std::size_t preserved_value_entries = 0, preserved_value_estimated_bytes = 0;
    std::size_t preserved_value_peak_entries = 0, preserved_value_peak_estimated_bytes = 0;
    std::chrono::nanoseconds temporary_state_clear_time{0};
    bool retired_generation_present = false;
    bool cutover_committed = false;
    bool old_index_reclaimed = false;
    std::string reason;
    std::chrono::nanoseconds snapshot_time{0};
    std::chrono::nanoseconds build_time{0};
    std::chrono::nanoseconds replay_time{0};
    std::chrono::nanoseconds model_prepare_time{0};
    std::chrono::nanoseconds cutover_lock_wait{0};
    std::chrono::nanoseconds cutover_time{0};
    std::chrono::nanoseconds reader_drain_time{0};
    std::chrono::nanoseconds reclamation_time{0};
    std::chrono::nanoseconds total_time{0};
    std::chrono::nanoseconds cancellation_latency{0};
};

class OnlineAdaptiveIndex final : public Index {
    struct Generation;
public:
    // A generation lease is for a request already admitted, not future live reads.
    // Its lifetime may span cutover; subsequent lease reads observe that generation.
    class ReadLease {
    public:
        ReadLease(const ReadLease&) = delete;
        ReadLease& operator=(const ReadLease&) = delete;
        ReadLease(ReadLease&& other) noexcept;
        ReadLease& operator=(ReadLease&& other) noexcept;
        ~ReadLease();
        std::optional<std::string> find(int key) const;
        std::vector<Entry> range(int lower, int upper) const;
        std::size_t size() const;
    private:
        friend class OnlineAdaptiveIndex;
        explicit ReadLease(std::shared_ptr<Generation> generation);
        void release();
        std::shared_ptr<Generation> generation_;
    };

    explicit OnlineAdaptiveIndex(IndexChoice initial = IndexChoice::BPlusTree,
                                 OnlineMigrationOptions options = {});
    ~OnlineAdaptiveIndex() override;
    OnlineAdaptiveIndex(const OnlineAdaptiveIndex&) = delete;
    OnlineAdaptiveIndex& operator=(const OnlineAdaptiveIndex&) = delete;

    void insert(int key, const std::string& value) override;
    // Return this mutation's sequence while still under the existing write gate.
    std::uint64_t insert_sequenced(int key, const std::string& value);
    std::optional<std::string> find(int key) const override;
    bool erase(int key) override;
    std::optional<std::uint64_t> erase_sequenced(int key);
    std::vector<Entry> range(int lower, int upper) const override;
    std::size_t size() const override;
    ReadLease acquire_read() const;

    bool start_migration(IndexChoice target);
    // False once cutover has committed: cancellation never rolls back live data.
    bool cancel_migration();
    bool wait_for_migration(std::chrono::milliseconds timeout);
    IndexChoice current_choice() const;
    std::uint64_t mutation_sequence() const;
    OnlineMigrationStatus migration_status() const;
    void observe_foreground_service(std::chrono::nanoseconds service);

private:
    struct Mutation {
        std::uint64_t sequence;
        int key;
        std::optional<std::string> value; // null means successful delete
    };
    std::shared_ptr<Generation> make_generation(IndexChoice choice) const;
    void preserve_snapshot_value(int key);
    bool queue_mutation(const Mutation& mutation);
    static std::size_t mutation_estimated_bytes(const Mutation& mutation);
    void discard_last_mutation(); // gate_ held; undo provisional accounting.
    void close_capture(); // Same capture transition, plus its interval endpoint.
    void record_source_progress(); // gate_ held; diagnostic high-water observation.
    void require_healthy() const;
    bool stop_requested();
    void check_stop();
    void schedule_work(MigrationState stage);
    void account_memory(MigrationMemoryEvent event); // gate_ held
    void observe(MigrationState state);
    void run_migration(IndexChoice target) noexcept;
    void finish(MigrationState state, std::string reason,
                std::chrono::steady_clock::time_point started);

    OnlineMigrationOptions options_;
    mutable std::mutex gate_;
    std::mutex lifecycle_;
    std::condition_variable finished_;
    std::shared_ptr<Generation> active_;
    std::map<int, std::string> canonical_;
    std::size_t canonical_logical_bytes_ = 0;
    std::size_t candidate_payload_bytes_ = 0, candidate_model_bytes_ = 0, retired_payload_bytes_ = 0;
    std::size_t snapshot_payload_bytes_ = 0, detached_payload_bytes_ = 0, compression_payload_bytes_ = 0;
    std::uint64_t sequence_ = 0;
    bool poisoned_ = false;
    bool capture_ = false;
    bool snapshot_open_ = false;
    std::optional<int> snapshot_cursor_;
    // First post-boundary value for each not-yet-scanned key. Includes tombstones
    // for newly inserted keys; merge scanning retains keys deleted after boundary.
    std::map<int, std::optional<std::string>> snapshot_values_;
    std::deque<Mutation> pending_;
    std::size_t pending_estimated_bytes_ = 0, preserved_estimated_bytes_ = 0;
    OnlineMigrationStatus status_;
    std::atomic<bool> cancel_{false};
    std::atomic<std::uint64_t> applied_candidate_sequence_{0};
    std::atomic<bool> shutdown_{false};
    std::chrono::steady_clock::time_point started_;
    std::chrono::steady_clock::time_point deadline_;
    std::optional<std::chrono::steady_clock::time_point> cancellation_requested_at_;
    std::mutex scheduling_samples_mutex_;
    std::array<std::chrono::nanoseconds, 64> scheduling_samples_{};
    std::size_t scheduling_sample_count_ = 0;
    std::chrono::steady_clock::time_point last_sample_at_{};
    std::size_t scheduler_units_ = 0;
    std::size_t fixed_budget_checkpoints_ = 0;
    bool scheduler_throttled_ = false;
    std::thread worker_;
};
