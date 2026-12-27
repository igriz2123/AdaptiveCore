#include "../migration/MigrationBackend.h"
#include "../migration/OnlineAdaptiveIndex.h"
#include "BenchmarkRunner.h"
#include "ProcessResources.h"

#include <algorithm>
#include <atomic>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <numeric>
#include <stdexcept>

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

namespace {
IndexChoice family(const std::string& name) {
    if (name == "bplus") return IndexChoice::BPlusTree;
    if (name == "pgm") return IndexChoice::PGM;
    if (name == "official") return IndexChoice::OfficialDynamicPGM;
    throw std::invalid_argument("unknown backend");
}

unsigned number(const std::string& s, unsigned minimum, unsigned maximum) {
    if (s.empty() || s.find_first_not_of("0123456789") != std::string::npos)
        throw std::invalid_argument("expected unsigned integer");
    const auto n = std::stoul(s);
    if (n < minimum || n > maximum) throw std::invalid_argument("number outside demo limits");
    return static_cast<unsigned>(n);
}

const char* boolean(bool b) { return b ? "true" : "false"; }
template <typename T> void metric(const std::optional<T>& value) {
    if (value) std::cout << *value;
    else std::cout << "null";
}

struct Client {
    std::vector<std::int64_t> latencies;
    std::size_t point = 0, range = 0, put = 0, erase = 0;
    bool correct = true;
};

void run(IndexChoice source, IndexChoice target, unsigned size, unsigned clients,
         unsigned writes, unsigned ranges, const std::string& mode, const std::string& commands,
         bool compression, std::optional<unsigned> latency_target_us) {
    const bool automatic = mode == "migrate" || mode == "cancel";
    if (!migration_backend_available(source) || !migration_backend_available(target) ||
        (mode != "manual" && mode != "migrate" && mode != "cancel") ||
        writes + ranges > 100 || (automatic && source == target) || (clients != 1 && clients != 4) || size % clients)
        throw std::invalid_argument("unsupported demo configuration");

    std::mutex output;
    const auto emit = [&](auto body) {
        std::lock_guard<std::mutex> lock(output);
        body();
        std::cout << '\n' << std::flush;
    };
    std::atomic<bool> stop{false}, abort_pause{false}, reverse{false}, failed{false};
    std::atomic<std::size_t> operations{0}, window_point{0}, window_range{0}, window_put{0}, window_erase{0};
    const auto origin = Clock::now();
    OnlineAdaptiveIndex* observed = nullptr;
    const auto snapshot = [&](const char* kind, const OnlineMigrationStatus& state) {
        emit([&] {
            const auto active = state.cutover_committed ? state.target : state.source;
            const bool terminal = state.state == MigrationState::Idle || state.state == MigrationState::Completed ||
                state.state == MigrationState::Cancelled || state.state == MigrationState::Failed;
            std::cout << "{\"type\":\"" << kind << "\",\"ms\":"
                      << std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - origin).count()
                      << ",\"active\":\"" << to_string(active) << "\",\"candidate\":";
            if (terminal || state.cutover_committed) std::cout << "null";
            else std::cout << '"' << to_string(state.target) << '"';
            std::cout << ",\"stage\":\"" << migration_state_name(state.state)
                      << "\",\"source_sequence\":" << state.source_sequence
                      << ",\"candidate_sequence\":" << state.candidate_sequence
                      << ",\"lag\":" << state.sequence_lag << ",\"pending\":" << state.pending_mutations
                      << ",\"maximum_pending\":" << state.maximum_backlog
                      << ",\"detached\":" << state.in_flight_replay_unapplied
                      << ",\"captured\":" << state.captured_mutations << ",\"replayed\":" << state.replayed_mutations
                      << ",\"published\":" << boolean(state.cutover_committed)
                      << ",\"cutover_ns\":" << state.cutover_time.count()
                      << ",\"retired\":" << boolean(state.retired_generation_present)
                      << ",\"reclaimed\":" << boolean(state.old_index_reclaimed)
                      << ",\"log_entries\":" << state.log_current_entries
                      << ",\"physical_replay\":" << state.physical_replay_operations << '}';
        });
    };
    OnlineMigrationOptions options;
    options.migration_timeout = 5s;
    options.maximum_pending_mutations = 4096;
    options.compress_detached_replay = compression;
    if (latency_target_us) {
        options.scheduler = MigrationSchedulingOptions{std::chrono::microseconds(*latency_target_us)};
        options.on_schedule = [&](const MigrationSchedulingDecision& decision) {
            emit([&] {
                std::cout << "{\"type\":\"scheduler\",\"target_ns\":" << decision.target.count()
                          << ",\"foreground_p95_ns\":";
                if (decision.sample_count >= 16) std::cout << decision.foreground_p95.count();
                else std::cout << "null";
                std::cout << ",\"reason\":\"" << migration_scheduling_reason(decision.reason)
                          << "\",\"pause_us\":" << decision.requested_pause.count() << '}';
            });
        };
    }
    options.on_stage = [&](MigrationState stage) {
        snapshot("stage", observed->migration_status());
        if (mode == "cancel" && stage == MigrationState::Building && !abort_pause.load()) {
            const auto limit = Clock::now() + 1500ms;
            while (Clock::now() < limit && !abort_pause.load() && !stop.load()) std::this_thread::sleep_for(5ms);
        }
    };
    OnlineAdaptiveIndex index(source, options);
    observed = &index;
    const auto resources = sample_process_resources();
    std::vector<std::string> expected(size, "seed");
    for (unsigned key = 0; key < size; ++key) index.insert(key, expected[key]);
    std::vector<Client> records(clients);
    std::vector<std::thread> threads;
    threads.reserve(clients);
    const auto joining = [&] {
        stop = true;
        abort_pause = true;
        for (auto& worker : threads) if (worker.joinable()) worker.join();
    };
    std::size_t attempts = 0, completed = 0, cancelled = 0;
    auto previous = MigrationState::Idle;
    bool terminal_counted = true;
    const auto observe_outcome = [&] {
        const auto status = index.migration_status();
        if (!terminal_counted && (status.state == MigrationState::Completed || status.state == MigrationState::Cancelled ||
                                  status.state == MigrationState::Failed)) {
            completed += status.state == MigrationState::Completed;
            cancelled += status.state == MigrationState::Cancelled;
            terminal_counted = true;
            snapshot("terminal", status);
        }
        previous = status.state;
        return status;
    };
    const auto begin_migration = [&] {
        const auto state = observe_outcome();
        const auto current = state.cutover_committed ? state.target : state.source;
        const auto desired = current == target ? source : target;
        const bool accepted = terminal_counted && desired != current && index.start_migration(desired);
        if (accepted) { ++attempts; terminal_counted = false; }
        emit([&] { std::cout << "{\"type\":\"action\",\"name\":\"migrate\",\"accepted\":" << boolean(accepted) << '}'; });
    };
    const auto cancel = [&] {
        const bool accepted = index.cancel_migration();
        abort_pause = true;
        emit([&] { std::cout << "{\"type\":\"action\",\"name\":\"cancel\",\"accepted\":" << boolean(accepted) << '}'; });
    };
    const auto start = Clock::now();
    try {
        for (unsigned id = 0; id < clients; ++id) threads.emplace_back([&, id] {
            auto& record = records[id];
            try {
                for (unsigned n = 0; n < 12000 && !stop; ++n) {
                    const unsigned slot = (n * 37 + id * 7) % 100;
                    const auto key = static_cast<int>((n * 17 % (size / clients)) * clients + id);
                    auto& value = expected[key];
                    const unsigned write_pct = reverse ? 100 - writes - ranges : writes;
                    const auto before = Clock::now();
                    if (slot < write_pct) {
                        if (n % 13 == 0 && !value.empty()) {
                            record.correct &= index.erase(key);
                            value.clear();
                            ++record.erase;
                            ++window_erase;
                        } else {
                            value = std::to_string(n);
                            index.insert(key, value);
                            ++record.put;
                            ++window_put;
                        }
                    } else if (slot < write_pct + ranges) {
                        const auto reply = index.range(key, key);
                        record.correct &= value.empty() ? reply.empty() :
                            reply.size() == 1 && reply[0] == Index::Entry{key, value};
                        ++record.range;
                        ++window_range;
                    } else {
                        const auto result = index.find(key);
                        record.correct &= value.empty() ? !result : result == value;
                        ++record.point;
                        ++window_point;
                    }
                    const auto service = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - before);
                    record.latencies.push_back(service.count());
                    if (latency_target_us) index.observe_foreground_service(service);
                    ++operations;
                    if (n % 8 == 0) std::this_thread::sleep_for(4ms);
                }
            } catch (...) { failed = true; stop = true; }
        });
        std::size_t seen_commands = 0, seen_operations = 0;
        bool started = false, cancellation_sent = false;
        auto last = start;
        while (!stop && Clock::now() - start < 6s) {
            std::ifstream input(commands);
            std::size_t line = 0;
            for (std::string command; std::getline(input, command);) {
                if (++line <= seen_commands) continue;
                seen_commands = line;
                if (command == "stop") { stop = true; break; }
                if (command == "migrate") begin_migration();
                if (command == "cancel") cancel();
                if (command == "reverse") {
                    reverse = !reverse.load();
                    emit([&] { std::cout << "{\"type\":\"action\",\"name\":\"reverse\",\"accepted\":true}"; });
                }
            }
            const auto state = observe_outcome();
            const auto now = Clock::now();
            if (automatic && !started && now - start >= 650ms) { begin_migration(); started = true; }
            if (mode == "cancel" && previous == MigrationState::Building && !cancellation_sent && now - start >= 1100ms) {
                reverse = true;
                cancel();
                cancellation_sent = true;
            }
            if (now - last >= 200ms) {
                const auto count = operations.load();
                const auto cpu = resource_difference(resources, sample_process_resources());
                emit([&] {
                    std::cout << "{\"type\":\"metrics\",\"operations\":" << count << ",\"rate\":"
                              << (count - seen_operations) / std::chrono::duration<double>(now - last).count()
                              << ",\"point\":" << window_point.load() << ",\"range\":" << window_range.load()
                              << ",\"put\":" << window_put.load() << ",\"erase\":" << window_erase.load()
                              << ",\"attempts\":" << attempts << ",\"completed\":" << completed << ",\"cancelled\":" << cancelled
                              << ",\"cpu_ms\":"; metric(cpu.cpu_total_ms);
                    std::cout << ",\"working_set_bytes\":"; metric(cpu.working_set_end_bytes);
                    std::cout << ",\"private_bytes\":"; metric(cpu.private_commit_end_bytes);
                    std::cout << '}';
                });
                snapshot("state", state);
                seen_operations = count;
                last = now;
            }
            std::this_thread::sleep_for(18ms);
        }
    } catch (...) { joining(); index.cancel_migration(); throw; }
    joining();
    index.cancel_migration();
    if (!index.wait_for_migration(5s)) throw std::runtime_error("demo migration did not settle");
    const auto state = observe_outcome();
    std::vector<Index::Entry> reference;
    for (unsigned key = 0; key < size; ++key)
        if (!expected[key].empty()) reference.emplace_back(key, expected[key]);
    bool valid = !failed && index.range(0, size - 1) == reference && state.log_current_entries == 0 &&
                 !state.retired_generation_present && state.state != MigrationState::Failed;
    std::vector<std::int64_t> latencies;
    for (const auto& record : records) {
        valid &= record.correct;
        latencies.insert(latencies.end(), record.latencies.begin(), record.latencies.end());
    }
    snapshot("state", state);
    const auto latency = BenchmarkRunner::summarize_latencies(latencies);
    emit([&] {
        std::cout << "{\"type\":\"result\",\"valid\":" << boolean(valid) << ",\"operations\":" << operations
                  << ",\"dataset_size\":" << reference.size() << ",\"attempts\":" << attempts
                  << ",\"completed\":" << completed << ",\"cancelled\":" << cancelled
                  << ",\"p50_ns\":"; metric(latencies.empty() ? std::optional<double>{} : latency.p50_nanoseconds);
        std::cout << ",\"p95_ns\":"; metric(latencies.empty() ? std::optional<double>{} : latency.p95_nanoseconds);
        std::cout << ",\"p99_ns\":"; metric(latencies.empty() ? std::optional<double>{} : latency.p99_nanoseconds);
        std::cout << '}';
    });
    if (!valid) throw std::runtime_error("demo final-state validation failed");
}
}

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string(argv[1]) == "--availability") {
            std::cout << "{\"official\":" << boolean(migration_backend_available(IndexChoice::OfficialDynamicPGM)) << "}\n";
            return 0;
        }
        if (argc != 9 && argc != 11)
            throw std::invalid_argument("expected source target size clients write% range% mode command-file [compression target-us]");
        const bool compression = argc == 11 && number(argv[9], 0, 1) == 1;
        const auto target_us = argc == 11 ? number(argv[10], 0, 100000) : 0;
        run(family(argv[1]), family(argv[2]), number(argv[3], 256, 4096), number(argv[4], 1, 4),
            number(argv[5], 0, 100), number(argv[6], 0, 100), argv[7], argv[8], compression,
            target_us ? std::make_optional(target_us) : std::nullopt);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
