#include "PerformanceRunner.h"
#include "ArrivalScheduler.h"
#include "../index/BPlusTree.h"
#include "../index/PGMIndex.h"
#include "../migration/MigrationBackend.h"
#ifdef ADAPTIVECORE_ENABLE_OFFICIAL_PGM
#include "../index/OfficialDynamicPGMIndex.h"
#endif
#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <exception>
#include <limits>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <stdexcept>
#include <thread>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace {
#ifdef _WIN32
// Use the native reader/writer lock rather than the MinGW pthread wrapper.
class FixedAccess {
public:
    FixedAccess() = default;
    FixedAccess(const FixedAccess&) = delete;
    FixedAccess& operator=(const FixedAccess&) = delete;
    void lock() { AcquireSRWLockExclusive(&lock_); }
    void unlock() { ReleaseSRWLockExclusive(&lock_); }
    void lock_shared() { AcquireSRWLockShared(&lock_); }
    void unlock_shared() { ReleaseSRWLockShared(&lock_); }
private:
    SRWLOCK lock_ = SRWLOCK_INIT;
};
#else
using FixedAccess = std::shared_mutex;
#endif
using Clock = std::chrono::steady_clock;
std::int64_t since(Clock::time_point origin) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - origin).count();
}
bool terminal(MigrationState s) { return s == MigrationState::Idle || s == MigrationState::Completed || s == MigrationState::Cancelled || s == MigrationState::Failed; }
bool write(OperationType t) { return t == OperationType::Insert || t == OperationType::Delete; }
struct Lane {
    explicit Lane(std::size_t size) : slots(size) {}
    std::vector<std::size_t> slots;
    std::size_t head = 0, tail = 0;
    bool closed = false;
    std::mutex mutex;
    std::condition_variable changed;
};
}
const char* performance_backend_name(PerformanceBackend b) {
    switch (b) { case PerformanceBackend::BPlusTree: return "FixedBPlusTree"; case PerformanceBackend::PGM: return "FixedPGM";
        case PerformanceBackend::Historical: return "HistoricalAdaptiveIndex"; case PerformanceBackend::Online: return "OnlineAdaptiveIndex";
        case PerformanceBackend::OfficialDynamicPGM: return "FixedOfficialDynamicPGM"; }
    return "Unknown";
}
const char* arrival_mode_name(ArrivalMode a) { return a == ArrivalMode::Scheduled ? "ScheduledOpenLoop" : a == ArrivalMode::Direct ? "DirectCalibration" : "UnlimitedClosedLoop"; }
const char* performance_control_name(PerformanceControl c) {
    if (c == PerformanceControl::CostAware) return "CostAware";
    if (c == PerformanceControl::CostAwareThree) return "CostAwareThree";
    if (c == PerformanceControl::DriftAware) return "DriftAware";
    if (c == PerformanceControl::FeasibilityAware) return "FeasibilityAware";
    return c == PerformanceControl::Manual ? "ManualTarget" : c == PerformanceControl::Controller
        ? "ControllerCancellationEnabled" : "ControllerReversalCancellationDisabled";
}
std::int64_t scheduled_arrival_ns(std::size_t position, double rate) {
    if (!std::isfinite(rate) || rate <= 0) throw std::invalid_argument("Offered rate must be finite and positive");
    const long double value = static_cast<long double>(position) * 1e9L / rate;
    if (value >= std::numeric_limits<std::int64_t>::max()) throw std::overflow_error("Arrival schedule exceeds nanosecond range");
    return static_cast<std::int64_t>(value);
}
bool performance_latency_sample_selected(std::size_t id, std::uint32_t seed, std::size_t stride) {
    if (!stride) throw std::invalid_argument("Latency sample stride must be positive");
    std::uint64_t x = static_cast<std::uint64_t>(id) ^ (static_cast<std::uint64_t>(seed) << 32);
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return ((x ^ (x >> 31)) % stride) == 0;
}

PerformanceResult run_performance(const WorkloadTrace& trace, const PerformanceOptions& options) {
    const bool drift = options.control == PerformanceControl::DriftAware;
    const bool admission = options.control == PerformanceControl::FeasibilityAware;
    const bool cost_three = options.control == PerformanceControl::CostAwareThree || drift || admission;
    const bool cost_mode = options.control == PerformanceControl::CostAware || cost_three;
    const bool official = options.backend == PerformanceBackend::OfficialDynamicPGM ||
        options.initial == IndexChoice::OfficialDynamicPGM ||
        (options.backend == PerformanceBackend::Online && options.control == PerformanceControl::Manual &&
         options.target == IndexChoice::OfficialDynamicPGM);
    if (official) {
        (void)migration_backend_for(IndexChoice::OfficialDynamicPGM);
        if ((options.control != PerformanceControl::Manual && !cost_three) || options.backend == PerformanceBackend::Historical)
            throw std::invalid_argument("Official Dynamic PGM requires explicit benchmark configuration");
    }
    if (options.checked_replies && (!options.backend_comparison || options.clients != 1 ||
        trace.expected.size() != trace.operations.size()))
        throw std::invalid_argument("Checked backend comparison requires one client and prepared replies");
    if (options.scalability && (!options.backend_comparison || options.arrival != ArrivalMode::Scheduled ||
        options.backend == PerformanceBackend::Historical || options.control != PerformanceControl::Manual ||
        (options.backend == PerformanceBackend::PGM && options.clients != 1)))
        throw std::invalid_argument("Scalability mode requires scheduled explicit arms; fixed educational PGM uses one client");
    if ((options.backend != PerformanceBackend::BPlusTree && options.backend != PerformanceBackend::PGM && options.backend != PerformanceBackend::Historical && options.backend != PerformanceBackend::Online && options.backend != PerformanceBackend::OfficialDynamicPGM) ||
        (options.arrival != ArrivalMode::Direct && options.arrival != ArrivalMode::Unlimited && options.arrival != ArrivalMode::Scheduled) ||
        (options.control != PerformanceControl::Manual && options.control != PerformanceControl::Controller &&
         options.control != PerformanceControl::ControllerNoCancellation && !cost_mode) ||
        (cost_mode != options.controller.cost.has_value()) ||
        (cost_mode && options.controller.cost->include_official != cost_three) ||
        (options.controller.drift.has_value() != drift) ||
        (options.controller.admission.has_value() != admission) ||
        (options.backend != PerformanceBackend::Online && options.control != PerformanceControl::Manual))
        throw std::invalid_argument("Invalid backend/arrival/control mode combination");
    if (options.pressure_validation && (options.control != PerformanceControl::Manual ||
        options.followup_transitions || (options.backend == PerformanceBackend::Online && !options.telemetry)))
        throw std::invalid_argument("Pressure validation requires manual mode and online telemetry");
    if (!options.latency_sample_stride || (options.completion_only_timing && !options.latency_sampling) ||
        options.run_id.empty() || trace.initial_entries.empty() || trace.operations.empty() ||
        (options.clients != 1 && options.clients != 4 && (!options.scalability || (options.clients != 2 && options.clients != 8))) ||
        (options.arrival == ArrivalMode::Direct && options.clients != 1) ||
        (options.arrival == ArrivalMode::Scheduled && !options.latency_sampling) ||
        (options.telemetry && !options.latency_sampling) || options.telemetry_window.count() <= 0 || options.settle_timeout.count() <= 0 ||
        (options.initial != IndexChoice::BPlusTree && options.initial != IndexChoice::PGM && options.initial != IndexChoice::OfficialDynamicPGM) ||
        (options.backend == PerformanceBackend::Online && options.control == PerformanceControl::Manual &&
         (options.target == options.initial || options.manual_start_id == 0 || options.manual_start_id > trace.operations.size())))
        throw std::invalid_argument("Invalid performance configuration");
    if (options.arrival == ArrivalMode::Scheduled) scheduled_arrival_ns(trace.operations.size() - 1, options.offered_operations_per_second);
    if ((options.migration.scheduler && !options.scheduling_measurement) ||
        (options.burst_arrivals && options.arrival != ArrivalMode::Scheduled))
        throw std::invalid_argument("Invalid adaptive scheduling measurement options");
    for (std::size_t i = 0; i < trace.operations.size(); ++i)
        if (trace.operations[i].id != i + 1) throw std::invalid_argument("Trace IDs must be contiguous");

    const auto envelope = Clock::now();
    const auto resource_start = options.resource_sampling ? sample_process_resources() : ProcessResourceSample{};
    const auto call_started = Clock::now();
    PerformanceResult result;
    result.options = options; result.seed = trace.seed; result.fingerprint = trace.fingerprint; result.generator = trace.generator;
    result.initial_entries = trace.initial_entries.size(); result.operations = trace.operations.size();
    result.samples.resize(result.operations); result.mutation_order.resize(result.operations);
    if (options.telemetry) result.replay_events.resize(result.operations);
    if (options.migration.scheduler) result.schedule_events.reserve(8192);
    std::size_t journal_size = 0;
    std::atomic<std::size_t> replay_size{0};
    std::atomic<std::uint64_t> generation{0};
    std::atomic<std::size_t> build_checkpoint_entries{0};
    std::size_t historical_setup_operations = 0;
    std::atomic<bool> stop{false};
    std::exception_ptr error;
    std::mutex error_mutex, event_mutex, backend_mutex, writer_mutex, start_mutex;
    FixedAccess fixed_access;
    std::condition_variable start_changed;
    bool go = false;
    std::atomic<bool> observer_stop{false};
    ProcessResourceSample foreground_resource_start;
    auto origin = Clock::now();
    std::unique_ptr<Index> native;
    std::unique_ptr<OnlineAdaptiveIndex> online;
    std::unique_ptr<OnlineMigrationController> controller;
    const auto start_controlled = [&] {
        if (options.controlled_memory_budget) {
            result.controlled_memory_decision = assess_memory_budget(*options.controlled_memory_budget,
                options.initial, options.target, online->size(), options.controlled_projected_log_bytes, 0);
            if (result.controlled_memory_decision->outcome != MemoryAdmissionOutcome::Admit) return true;
        }
        return online->start_migration(options.target);
    };
    const auto archive = [&] {
        if (!online) return;
        const auto status = online->migration_status();
        if (!terminal(status.state) || status.state == MigrationState::Idle) return;
        std::lock_guard<std::mutex> lock(event_mutex);
        if (!result.migrations.empty() && result.migrations.back().terminal_observed_ns == 0) {
            result.migrations.back().status = status;
            result.migrations.back().terminal_observed_ns = since(origin);
            if (options.followup_transitions)
                result.migrations.back().build_checkpoint_entries = build_checkpoint_entries.load(std::memory_order_relaxed);
        }
    };
    const auto init_started = Clock::now();
    std::uint64_t last_replay_sequence = 0; // Migration-worker callbacks only.
    if (options.backend == PerformanceBackend::Online) {
        auto migration = options.migration;
        if (migration.scheduler) {
            const auto original_schedule_hook = migration.on_schedule;
            migration.on_schedule = [&, original_schedule_hook](const MigrationSchedulingDecision& decision) {
                if (result.schedule_events.size() < 8192)
                    result.schedule_events.emplace_back(since(origin), decision);
                if (original_schedule_hook) original_schedule_hook(decision);
            };
        }
        const auto stage_hook = migration.on_stage;
        migration.on_stage = [&, stage_hook](MigrationState stage) {
            if (stage == MigrationState::Snapshotting) {
                build_checkpoint_entries.store(0, std::memory_order_relaxed);
                const auto status = online->migration_status();
                last_replay_sequence = status.snapshot_sequence;
                const auto ordinal = ++generation;
                std::lock_guard<std::mutex> lock(event_mutex);
                result.migrations.push_back({ordinal, since(origin), 0, status, 0, 0, {}});
            }
            if (stage == MigrationState::ReadyToCutover || stage == MigrationState::DrainingOldReaders) {
                const auto observed = since(origin);
                std::lock_guard<std::mutex> lock(event_mutex);
                if (!result.migrations.empty()) {
                    auto& record = result.migrations.back();
                    if (stage == MigrationState::ReadyToCutover) record.ready_observed_ns = observed;
                    else record.publication_observed_ns = observed;
                }
            }
            if (stage_hook) stage_hook(stage);
            if (options.cancel_after_snapshot && stage == MigrationState::Building) online->cancel_migration();
        };
        if (options.followup_transitions) {
            const auto build_hook = migration.on_build_progress;
            migration.on_build_progress = [&, build_hook](std::size_t entries) {
                build_checkpoint_entries.store(entries, std::memory_order_relaxed);
                if (build_hook) build_hook(entries);
            };
        }
        const auto replay_hook = migration.on_replay_progress;
        if (options.telemetry || replay_hook) migration.on_replay_progress = [&, replay_hook](std::uint64_t sequence, std::size_t remaining) {
            if (options.telemetry) {
                const auto position = replay_size.load();
                if (position >= result.replay_events.size()) throw std::logic_error("Replay telemetry capacity exceeded");
                result.replay_events[position] = {since(origin), generation.load(), sequence,
                                                  static_cast<std::size_t>(sequence - last_replay_sequence)};
                last_replay_sequence = sequence;
                replay_size.store(position + 1);
            }
            if (replay_hook) replay_hook(sequence, remaining);
        };
        online = std::make_unique<OnlineAdaptiveIndex>(options.initial, migration);
        for (const auto& entry : trace.initial_entries) online->insert(entry.first, entry.second);
        if (options.initial == IndexChoice::PGM) online->find(trace.initial_entries.front().first);
        if (options.control != PerformanceControl::Manual) {
            auto control = options.controller;
            const auto action_hook = control.on_before_action;
            control.workload_reversal_cancellation = options.control != PerformanceControl::ControllerNoCancellation;
            control.on_before_action = [&, action_hook](OnlineMigrationAction action) { archive(); if (action_hook) action_hook(action); };
            controller = std::make_unique<OnlineMigrationController>(*online, control);
        }
    } else {
        if (options.backend == PerformanceBackend::PGM) native = std::make_unique<PGMIndex>(options.migration.pgm_error_bound);
        else if (options.backend == PerformanceBackend::OfficialDynamicPGM)
            native = migration_backend_for(IndexChoice::OfficialDynamicPGM).create_empty({});
        else if (options.backend == PerformanceBackend::Historical) native = std::make_unique<AdaptiveIndex>(options.controller.window_size,
            options.controller.cooldown_windows, options.migration.bplus_tree_order, options.migration.pgm_error_bound);
        else native = std::make_unique<BPlusTree>(options.migration.bplus_tree_order);
        for (const auto& entry : trace.initial_entries) native->insert(entry.first, entry.second);
        if (options.backend == PerformanceBackend::PGM) native->find(trace.initial_entries.front().first);
        if (options.backend == PerformanceBackend::Historical) {
            auto& adaptive = static_cast<AdaptiveIndex&>(*native);
            const auto budget = options.controller.window_size * (options.controller.cooldown_windows + 3);
            for (std::size_t n = 0; adaptive.current_choice() != options.initial || adaptive.current_window().total_operations != 0; ++n) {
                if (n >= budget) throw std::runtime_error("Historical baseline priming failed");
                if (options.initial == IndexChoice::PGM) adaptive.find(trace.initial_entries.front().first);
                else adaptive.range(trace.initial_entries.front().first, trace.initial_entries.front().first);
            }
            historical_setup_operations = adaptive.operation_count();
        }
    }
    result.initialization_ns = since(init_started);
    result.actual_initial_family = options.backend == PerformanceBackend::PGM ? IndexChoice::PGM :
        options.backend == PerformanceBackend::BPlusTree ? IndexChoice::BPlusTree :
        options.backend == PerformanceBackend::OfficialDynamicPGM ? IndexChoice::OfficialDynamicPGM : options.initial;
    const auto pgm_initial = options.backend == PerformanceBackend::PGM ? static_cast<PGMIndex*>(native.get())->model_rebuild_count_for_testing() : 0;
    if (options.backend_comparison && native) {
        if (options.backend == PerformanceBackend::PGM)
            result.initial_model_bytes = static_cast<const PGMIndex&>(*native).model_memory_bytes();
#ifdef ADAPTIVECORE_ENABLE_OFFICIAL_PGM
        if (options.backend == PerformanceBackend::OfficialDynamicPGM)
            result.initial_model_bytes = static_cast<const OfficialDynamicPGMIndex&>(*native).model_bytes();
#endif
    }
    std::vector<std::unique_ptr<Lane>> lanes;
    for (std::size_t client = 0; client < options.clients; ++client)
        lanes.push_back(std::make_unique<Lane>((result.operations + options.clients - 1) / options.clients));
    ArrivalScheduler scheduler(options.spin_window);
    result.scheduler_mechanism = options.arrival == ArrivalMode::Scheduled ? scheduler.mechanism() : "NoArrivalScheduler";
    const auto fail = [&](std::exception_ptr value) { std::lock_guard<std::mutex> lock(error_mutex); if (!error) error = value; stop.store(true); };
    const auto execute = [&](std::size_t position, std::size_t client) {
        auto& record = result.samples[position];
        record.id = trace.operations[position].id; record.client = client;
        record.latency_sampled = options.latency_sampling && performance_latency_sample_selected(record.id, trace.seed, options.latency_sample_stride);
        if (options.latency_sampling && (!options.completion_only_timing || record.latency_sampled)) {
            record.start_ns = since(origin);
            if (options.arrival != ArrivalMode::Scheduled) record.scheduled_ns = record.dispatch_ns = record.start_ns;
        }
        const auto& request = trace.operations[position].request;
        record.operation = request.operation;
        if (online && !options.scalability && options.control == PerformanceControl::Manual && record.id == options.manual_start_id) {
            archive();
            if (!start_controlled()) throw std::runtime_error("Manual target rejected");
        }
        const auto invoke = [&](Index& index) {
            std::chrono::nanoseconds wait{0};
            std::optional<ForegroundWaitMeasurement> measure;
            if (online && options.memory_observations) record.foreground_lock_times.emplace();
            if (online && (options.scheduling_measurement || options.memory_observations))
                measure.emplace(wait, record.foreground_lock_times ? &*record.foreground_lock_times : nullptr);
            switch (request.operation) {
            case OperationType::Insert:
                if (online && options.scalability)
                    record.logical_mutation_sequence = online->insert_sequenced(request.key, request.value);
                else index.insert(request.key, request.value);
                break;
            case OperationType::Delete:
                if (online && options.scalability) {
                    record.logical_mutation_sequence = online->erase_sequenced(request.key).value_or(0);
                    record.delete_succeeded = record.logical_mutation_sequence != 0;
                } else record.delete_succeeded = index.erase(request.key);
                if (options.checked_replies) result.reply_mismatches += record.delete_succeeded != trace.expected[position].deleted;
                break;
            case OperationType::PointLookup: {
                const auto reply = index.find(request.key);
                if (options.checked_replies) result.reply_mismatches += reply != trace.expected[position].point_value;
                break;
            }
            case OperationType::RangeQuery: {
                const auto reply = index.range(request.key, request.upper_key);
                if (options.checked_replies) result.reply_mismatches += reply != trace.expected[position].range_entries;
                break;
            }
            default: throw std::invalid_argument("Unknown operation");
            }
            if (write(request.operation)) {
                if (options.latency_sampling) record.mutation_ns = since(origin);
                if (!options.scalability) result.mutation_order[journal_size++] = position;
                else if (!online) record.fixed_mutation_order = ++journal_size;
            }
            if (measure) record.foreground_index_wait_ns = wait.count();
        };
        const auto service_started = options.scheduling_measurement ? Clock::now() : Clock::time_point{};
        if (options.scalability) {
            if (online) invoke(*online);
            else if (write(request.operation)) { std::unique_lock<FixedAccess> lock(fixed_access); invoke(*native); }
            else { std::shared_lock<FixedAccess> lock(fixed_access); invoke(*native); }
        } else if (online) {
            if (write(request.operation)) {
                const auto wait_started = options.scheduling_measurement ? Clock::now() : Clock::time_point{};
                std::lock_guard<std::mutex> lock(writer_mutex);
                if (options.scheduling_measurement) record.harness_writer_wait_ns = since(wait_started);
                invoke(*online);
            }
            else invoke(*online);
        } else { std::lock_guard<std::mutex> lock(backend_mutex); invoke(*native); }
        if (online && options.scheduling_measurement) {
            const auto service = std::chrono::nanoseconds(since(service_started));
            if (options.migration.scheduler) online->observe_foreground_service(service);
        }
        if (controller) {
            if (admission) controller->observe(request.operation, request.key, request.operation == OperationType::Insert ||
                                             (request.operation == OperationType::Delete && record.delete_succeeded));
            else controller->observe(request.operation, request.key);
        }
        if (options.latency_sampling) record.completion_ns = since(origin);
        if (options.latency_sampling && options.arrival != ArrivalMode::Scheduled && options.completion_only_timing && !record.latency_sampled)
            record.scheduled_ns = record.dispatch_ns = record.completion_ns; // No independent arrival in closed loop.
        ++record.executions;
    };
    std::vector<std::thread> workers;
    std::thread observer;
    const auto close_lanes = [&] {
        for (auto& lane : lanes) { { std::lock_guard<std::mutex> lock(lane->mutex); lane->closed = true; } lane->changed.notify_all(); }
    };
    const auto join_workers = [&] { for (auto& worker : workers) if (worker.joinable()) worker.join(); };
    const auto join_observer = [&] {
        observer_stop.store(true);
        if (observer.joinable()) observer.join();
    };
    try {
        if (options.arrival != ArrivalMode::Direct) {
            for (std::size_t client = 0; client < options.clients; ++client) workers.emplace_back([&, client] {
                try {
                    { std::unique_lock<std::mutex> lock(start_mutex); start_changed.wait(lock, [&] { return go || stop.load(); }); }
                    if (options.arrival == ArrivalMode::Unlimited) {
                        for (auto position = client; position < result.operations && !stop.load(); position += options.clients) execute(position, client);
                    } else {
                        auto& lane = *lanes[client];
                        while (!stop.load()) {
                            std::size_t position;
                            { std::unique_lock<std::mutex> lock(lane.mutex);
                              lane.changed.wait(lock, [&] { return lane.head < lane.tail || lane.closed || stop.load(); });
                              if (stop.load() || lane.head == lane.tail) break;
                              position = lane.slots[lane.head++]; }
                            execute(position, client);
                        }
                    }
                } catch (...) { fail(std::current_exception()); close_lanes(); }
            });
        }
        if (options.telemetry && online) observer = std::thread([&] {
            try {
                { std::unique_lock<std::mutex> lock(start_mutex); start_changed.wait(lock, [&] { return go || stop.load(); }); }
                const auto width = std::chrono::duration_cast<std::chrono::nanoseconds>(options.telemetry_window).count();
                ArrivalScheduler observation_timer(std::chrono::microseconds(0));
                result.observer_mechanism = observation_timer.mechanism();
                for (std::int64_t end = width; !stop.load() && !observer_stop.load();) {
                    observation_timer.wait_until(origin + std::chrono::nanoseconds(end), &observer_stop);
                    if (observer_stop.load() || stop.load()) break;
                    PerformanceStatusSample sample;
                    sample.nominal_end_ns = end; sample.read_start_ns = since(origin);
                    sample.status = online->migration_status(); sample.generation = generation.load();
                    sample.active_mutation_sequence = online->mutation_sequence();
                    sample.read_end_ns = since(origin); result.observations.push_back(std::move(sample));
                    // Skip missed deadlines; never fabricate catch-up observations.
                    end = (since(origin) / width + 1) * width;
                }
            } catch (...) { fail(std::current_exception()); close_lanes(); }
        });
        if (options.resource_sampling) foreground_resource_start = sample_process_resources();
        { std::lock_guard<std::mutex> lock(start_mutex); origin = Clock::now(); go = true; }
        start_changed.notify_all();
        if (options.arrival == ArrivalMode::Direct) {
            for (std::size_t position = 0; position < result.operations; ++position) execute(position, 0);
        } else if (options.arrival == ArrivalMode::Scheduled) {
            for (std::size_t position = 0; position < result.operations && !stop.load(); ++position) {
                auto& record = result.samples[position];
                const auto arrival_position = options.burst_arrivals ? position / 8 * 8 : position;
                record.scheduled_ns = scheduled_arrival_ns(arrival_position, options.offered_operations_per_second);
                scheduler.wait_until(origin + std::chrono::nanoseconds(record.scheduled_ns), &stop);
                if (stop.load()) break;
                if (online && options.scalability && position + 1 == options.manual_start_id &&
                    !start_controlled())
                    throw std::runtime_error("Scheduled migration trigger rejected");
                auto& lane = *lanes[position % options.clients];
                { std::lock_guard<std::mutex> lock(lane.mutex);
                  record.dispatch_ns = since(origin); lane.slots[lane.tail++] = position; }
                lane.changed.notify_one();
            }
            result.dispatcher_runtime_ns = since(origin);
            close_lanes();
        }
        join_workers();
    } catch (...) {
        fail(std::current_exception()); { std::lock_guard<std::mutex> lock(start_mutex); go = true; }
        start_changed.notify_all(); close_lanes(); join_workers();
    }
    result.foreground_ns = since(origin); result.dispatcher_spin_ns = scheduler.spin_ns();
    result.dispatcher_sleep_section_ns = scheduler.sleep_section_ns();
    if (options.arrival == ArrivalMode::Scheduled)
        result.dispatcher_nonwait_wall_ns = std::max<std::int64_t>(0, result.dispatcher_runtime_ns - result.dispatcher_sleep_section_ns - result.dispatcher_spin_ns);
    if (options.resource_sampling) result.foreground_resources = resource_difference(foreground_resource_start, sample_process_resources());
    const auto settle_started = Clock::now();
    try {
        if (online && !online->wait_for_migration(options.settle_timeout)) {
            if (options.followup_transitions) throw std::runtime_error("Follow-up migration failed to settle");
            online->cancel_migration(); // Settlement cleanup, not workload-reversal ablation.
            if (!online->wait_for_migration(options.settle_timeout)) throw std::runtime_error("Online worker failed to settle");
        }
        archive();
    } catch (...) { fail(std::current_exception()); }
    join_observer(); result.settlement_ns = since(settle_started);
    const auto validation_started = Clock::now();
    if (!error) {
        if (options.scalability) {
            result.mutation_order.clear();
            for (std::size_t position = 0; position < result.samples.size(); ++position) {
                auto& record = result.samples[position];
                if (record.logical_mutation_sequence || record.fixed_mutation_order)
                    result.mutation_order.push_back(position);
                else if (online && record.operation == OperationType::Delete) {
                    record.failed_delete = true;
                    ++result.failed_deletes;
                }
            }
            const auto order = [&](std::size_t position) {
                const auto& record = result.samples[position];
                return online ? record.logical_mutation_sequence : record.fixed_mutation_order;
            };
            std::sort(result.mutation_order.begin(), result.mutation_order.end(),
                      [&](std::size_t a, std::size_t b) { return order(a) < order(b); });
        } else result.mutation_order.resize(journal_size);
        result.replay_events.resize(replay_size.load());
        // Only this post-run validation touches a harness reference map/set.
        std::map<int, std::string> reference(trace.initial_entries.begin(), trace.initial_entries.end());
        std::set<int> deleted;
        std::uint64_t inferred_sequence=trace.initial_entries.size();
        for (auto position : result.mutation_order) {
            const auto& request = trace.operations[position].request;
            auto& record = result.samples[position];
            if (request.operation == OperationType::Insert) {
                if (reference.count(request.key)) { record.overwrite = true; ++result.overwrites; }
                else { record.new_key_insert = true; ++result.new_key_inserts; if (deleted.erase(request.key)) { record.reinsert = true; ++result.reinserts; } }
                reference[request.key] = request.value;
            } else {
                const bool existed = reference.erase(request.key) != 0;
                result.journal_result_mismatches += existed != record.delete_succeeded;
                if (existed) { record.successful_delete = true; ++result.successful_deletes; deleted.insert(request.key); }
                else { record.failed_delete = true; ++result.failed_deletes; }
            }
            if(online&&(record.new_key_insert||record.overwrite||record.successful_delete)) {
                ++inferred_sequence;
                if (options.scalability) result.journal_result_mismatches += record.logical_mutation_sequence != inferred_sequence;
                else record.logical_mutation_sequence = inferred_sequence;
                for(const auto& migration:result.migrations)
                    if(record.logical_mutation_sequence>migration.status.snapshot_sequence&&record.logical_mutation_sequence<=migration.status.source_sequence)
                        record.captured_migration_ordinal=migration.generation;
            }
        }
        const auto final = online ? online->range(std::numeric_limits<int>::min(), std::numeric_limits<int>::max()) : native->range(std::numeric_limits<int>::min(), std::numeric_limits<int>::max());
        const std::vector<Index::Entry> expected(reference.begin(), reference.end());
        result.exact_final_state = final == expected; result.final_entries = final.size();
        result.sequential_oracle_equal = reference == trace.final_reference;
        if (online) {
            result.final_active_mutation_sequence = online->mutation_sequence();
            result.expected_active_mutation_sequence = trace.initial_entries.size() + result.new_key_inserts + result.overwrites + result.successful_deletes;
            if (options.pressure_validation || options.backend_comparison) result.final_active_family = online->current_choice();
        }
        std::map<int, std::string> actual(final.begin(), final.end());
        for (const auto& entry : reference) { const auto it = actual.find(entry.first); if (it == actual.end() || it->second != entry.second) ++result.final_mismatches; }
        for (const auto& entry : actual) if (!reference.count(entry.first)) ++result.final_mismatches;
        result.exact_once = std::all_of(result.samples.begin(), result.samples.end(), [](const auto& r) { return r.executions == 1; });
        if (options.backend == PerformanceBackend::PGM) result.fixed_pgm_foreground_rebuilds = static_cast<PGMIndex*>(native.get())->model_rebuild_count_for_testing() - pgm_initial;
        if (options.backend_comparison && native) {
            if (options.backend == PerformanceBackend::PGM)
                result.final_model_bytes = static_cast<const PGMIndex&>(*native).model_memory_bytes();
#ifdef ADAPTIVECORE_ENABLE_OFFICIAL_PGM
            if (options.backend == PerformanceBackend::OfficialDynamicPGM) {
                const auto& adapter = static_cast<const OfficialDynamicPGMIndex&>(*native);
                result.final_model_bytes = adapter.model_bytes();
                result.final_structure_bytes = adapter.structure_bytes();
            }
#endif
        }
        if (controller) result.decisions = controller->decision_events();
        if (options.followup_transitions && options.backend == PerformanceBackend::Historical) {
            for (auto event : static_cast<AdaptiveIndex&>(*native).switch_events()) {
                if (event.operation_number <= historical_setup_operations) continue;
                event.operation_number -= historical_setup_operations;
                result.historical_switches.push_back(std::move(event));
            }
        }
    }
    result.validation_ns = since(validation_started);
    controller.reset(); online.reset(); native.reset(); // Joins migration worker before any captured state dies.
    result.teardown_complete = true;
    if (error) std::rethrow_exception(error);
    if (options.latency_sampling) {
        std::vector<std::int64_t> lateness, queue, waiting, service, response;
        for (const auto& r : result.samples) {
            if (!r.latency_sampled) continue;
            lateness.push_back(r.dispatch_ns - r.scheduled_ns); queue.push_back(r.start_ns - r.scheduled_ns);
            waiting.push_back(r.start_ns - r.dispatch_ns); service.push_back(r.completion_ns - r.start_ns);
            response.push_back(r.completion_ns - r.scheduled_ns);
        }
        result.scheduler_lateness = BenchmarkRunner::summarize_latencies(lateness);
        result.queue_delay = BenchmarkRunner::summarize_latencies(queue); result.queue_wait = BenchmarkRunner::summarize_latencies(waiting);
        result.service_latency = BenchmarkRunner::summarize_latencies(service); result.response_latency = BenchmarkRunner::summarize_latencies(response);
    }
    if (options.telemetry) result.windows = build_performance_windows(result);
    if (result.foreground_ns > 0) result.achieved_operations_per_second = result.operations * 1e9 / result.foreground_ns;
    result.total_call_ns = since(call_started);
    if (options.resource_sampling) result.resources = resource_difference(resource_start, sample_process_resources());
    result.resource_envelope_ns = since(envelope);
    return result;
}

std::vector<PerformanceWindow> build_performance_windows(const PerformanceResult& result) {
    const auto width = std::chrono::duration_cast<std::chrono::nanoseconds>(result.options.telemetry_window).count();
    if (width <= 0) throw std::invalid_argument("Window width must be positive");
    std::int64_t finish = result.foreground_ns + result.settlement_ns;
    for (const auto& replay : result.replay_events) finish = std::max(finish, replay.time_ns + 1);
    for (const auto& r : result.samples) finish = std::max(finish, r.completion_ns + 1);
    for (const auto& s : result.observations) finish = std::max(finish, s.read_end_ns + 1);
    const auto count = static_cast<std::size_t>(finish / width + (finish % width != 0));
    std::vector<PerformanceWindow> windows(count);
    for (std::size_t i = 0; i < count; ++i) {
        windows[i].start_ns = static_cast<std::int64_t>(i) * width;
        windows[i].end_ns = std::min(finish, windows[i].start_ns + width); windows[i].partial = windows[i].end_ns - windows[i].start_ns != width;
    }
    const auto bucket = [&](std::int64_t time) -> PerformanceWindow& { return windows.at(static_cast<std::size_t>(time / width)); };
    for (const auto& r : result.samples) {
        ++bucket(r.scheduled_ns).scheduled; ++bucket(r.dispatch_ns).dispatched;
        if (!result.options.completion_only_timing) ++bucket(r.start_ns).admitted;
        ++bucket(r.completion_ns).completed;
        if (r.new_key_insert || r.overwrite || r.successful_delete || r.failed_delete) {
            auto& w = bucket(r.mutation_ns);
            w.inserts += r.new_key_insert; w.overwrites += r.overwrite; w.deletes += r.successful_delete; w.failed_deletes += r.failed_delete; w.reinserts += r.reinsert;
            w.successful_mutations += r.new_key_insert || r.overwrite || r.successful_delete;
            w.captured_source_mutations += r.captured_migration_ordinal != 0;
        }
    }
    for (const auto& replay : result.replay_events) bucket(replay.time_ns).replayed += replay.logical_count;
    for (const auto& sample : result.observations) {
        if (sample.read_end_ns >= 0) {
            auto& w = bucket(sample.read_end_ns);
            if (!w.observation_count) w.first_observation_ns = sample.read_end_ns;
            ++w.observation_count; w.last_observation_ns = sample.read_end_ns;
            w.observation = sample; // Last actual read, no interpolation/carry-forward.
        }
    }
    std::int64_t scheduled = 0, dispatched = 0, admitted = 0, completed = 0;
    for (auto& w : windows) {
        scheduled += w.scheduled; dispatched += w.dispatched; admitted += w.admitted; completed += w.completed;
        w.offered_backlog = scheduled - admitted; w.dispatched_queue = dispatched - admitted; w.active_requests = admitted - completed;
        w.offered_outstanding = scheduled - completed; w.dispatched_outstanding = dispatched - completed;
        w.cumulative_mutations += w.successful_mutations;
        w.cumulative_replayed += w.replayed;
        if (&w != windows.data()) {
            w.cumulative_mutations += (&w-1)->cumulative_mutations;
            w.cumulative_replayed += (&w-1)->cumulative_replayed;
        }
        const auto duration = w.end_ns - w.start_ns;
        if (duration > 0) { w.lambda = w.successful_mutations * 1e9 / duration; w.mu = w.replayed * 1e9 / duration;w.source_lambda=w.captured_source_mutations*1e9/duration; }
    }
    return windows;
}
bool performance_result_valid(const PerformanceResult& r) {
    if (!r.exact_final_state || !r.exact_once || r.journal_result_mismatches || r.final_mismatches || r.reply_mismatches || !r.teardown_complete) return false;
    if (r.options.backend == PerformanceBackend::Online && (!r.final_active_mutation_sequence || !r.expected_active_mutation_sequence || r.final_active_mutation_sequence != r.expected_active_mutation_sequence)) return false;
    if ((r.options.pressure_validation || r.options.backend_comparison) && r.options.backend == PerformanceBackend::Online) {
        const bool blocked = r.controlled_memory_decision &&
                             r.controlled_memory_decision->outcome != MemoryAdmissionOutcome::Admit;
        if (r.options.control == PerformanceControl::Manual && r.migrations.size() != (blocked ? 0U : 1U)) return false;
        auto expected = r.options.initial;
        for (const auto& migration : r.migrations) {
            const auto& s = migration.status;
            if (s.source != expected || s.pending_mutations || s.in_flight_replay_entries || s.log_current_entries ||
                s.preserved_value_entries || s.retired_generation_present) return false;
            if (s.state == MigrationState::Completed) {
                if (!s.old_index_reclaimed) return false;
                expected = s.target;
            } else if (s.cutover_committed) return false;
        }
        if (r.final_active_family != expected) return false;
    }
    for (const auto& m : r.migrations) {
        const auto& s = m.status;
        if (s.state == MigrationState::Failed || !terminal(s.state)) return false;
        if(static_cast<std::size_t>(std::count_if(r.samples.begin(),r.samples.end(),[&](const auto& op){return op.captured_migration_ordinal==m.generation;}))!=s.captured_mutations)return false;
        if (s.state == MigrationState::Completed && (!s.cutover_committed || s.candidate_sequence != s.cutover_sequence || s.source_sequence != s.cutover_sequence || s.captured_mutations != s.replayed_mutations)) return false;
    }
    return true;
}
