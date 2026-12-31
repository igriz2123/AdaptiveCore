#include "../src/benchmark/ProcessResources.h"
#include "../src/migration/OnlineAdaptiveIndex.h"

#include <algorithm>
#include <array>
#include <exception>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>

namespace {
using namespace std::chrono_literals;
using Map = std::map<int, std::string>;
using Rows = std::vector<Index::Entry>;
using Clock = std::chrono::steady_clock;
using Family = IndexChoice;
using Stage = MigrationState;

enum class Kind { Put, Delete, Point, Range };
enum class Phase { Snapshot, Build, Detached, Ready, ReadyAgain, Draining, Admission, Count };
constexpr auto phase_count = static_cast<std::size_t>(Phase::Count);

const char* family(Family value) {
    if (value == Family::BPlusTree) return "bplus";
    if (value == Family::PGM) return "pgm";
    return "official";
}

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

class Pause {
public:
    void stop() {
        std::unique_lock<std::mutex> lock(mutex_);
        reached_ = true;
        changed_.notify_all();
        require(changed_.wait_for(lock, 5s, [&] { return released_; }), "worker hook was not released");
    }
    void wait() {
        std::unique_lock<std::mutex> lock(mutex_);
        require(changed_.wait_for(lock, 5s, [&] { return reached_; }), "expected hook was not reached");
    }
    void resume() {
        std::lock_guard<std::mutex> lock(mutex_);
        released_ = true;
        changed_.notify_all();
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    bool reached_ = false;
    bool released_ = false;
};

class ReleasePauses {
public:
    explicit ReleasePauses(std::array<Pause, phase_count>& pauses) : pauses_(pauses) {}
    ~ReleasePauses() { for (auto& pause : pauses_) pause.resume(); }
private:
    std::array<Pause, phase_count>& pauses_;
};

class StartBarrier {
public:
    explicit StartBarrier(std::size_t participants) : remaining_(participants) {}
    void arrive() {
        std::unique_lock<std::mutex> lock(mutex_);
        if (--remaining_ == 0) changed_.notify_all();
        else require(changed_.wait_for(lock, 5s, [&] { return remaining_ == 0; }), "client start barrier timed out");
    }
private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::size_t remaining_;
};

struct Operation {
    Operation(Kind kind, int key, int upper, std::string value = {})
        : kind(kind), key(key), upper(upper), value(std::move(value)) {}
    Kind kind;
    int key, upper;
    std::string value;
    std::size_t client = 0, begin = 0, end = 0;
    std::optional<std::string> point;
    Rows entries;
    bool deleted = false;
    std::string error;
};

Rows contents(const Map& map, int low, int high) {
    Rows rows;
    for (auto it = map.lower_bound(low); it != map.end() && it->first <= high; ++it)
        rows.push_back(*it);
    return rows;
}

bool apply(const Operation& op, Map& state) {
    switch (op.kind) {
    case Kind::Put:
        state[op.key] = op.value;
        return true;
    case Kind::Delete:
        return (state.erase(op.key) != 0) == op.deleted;
    case Kind::Point: {
        const auto it = state.find(op.key);
        return it == state.end() ? !op.point : op.point && *op.point == it->second;
    }
    case Kind::Range:
        return contents(state, op.key, op.upper) == op.entries;
    }
    return false;
}

// Each wave has at most eight calls. All possible real-time-consistent
// orders are considered, with the observed terminal map as a constraint.
class HistoryOracle {
public:
    HistoryOracle(const std::vector<Operation>& ops, const Map& final) : ops_(ops), final_(final) {
        require(!ops.empty() && ops.size() <= 8, "oracle wave must contain 1..8 calls");
        for (std::size_t i = 0; i < ops_.size(); ++i)
            for (std::size_t j = 0; j < ops_.size(); ++j)
                if (ops_[j].end < ops_[i].begin) predecessors_[i] |= 1U << j;
    }

    bool legal(unsigned used, const Map& state) const {
        if (used == (1U << ops_.size()) - 1U) return state == final_;
        for (std::size_t i = 0; i < ops_.size(); ++i) {
            const auto bit = 1U << i;
            if ((used & bit) || (predecessors_[i] & ~used)) continue;
            auto next = state;
            if (apply(ops_[i], next) && legal(used | bit, next)) return true;
        }
        return false;
    }

private:
    const std::vector<Operation>& ops_;
    const Map& final_;
    std::array<unsigned, 8> predecessors_{};
};

class Trace {
public:
    explicit Trace(std::ostream& out) : out_(out) {}
    void record_state(const std::string& label, const OnlineAdaptiveIndex& index) {
        const auto s = index.migration_status();
        out_ << "state " << label << ' ' << migration_state_name(s.state) << " family=" << family(index.current_choice())
             << " sequence=" << index.mutation_sequence() << " snapshot=" << s.snapshot_sequence
             << " candidate=" << s.candidate_sequence << " source=" << s.source_sequence
             << " cutover=" << s.cutover_sequence << " captured=" << s.captured_mutations
             << " replayed=" << s.replayed_mutations << " pending=" << s.pending_mutations
             << " detached=" << s.in_flight_replay_unapplied << " lag=" << s.sequence_lag
             << " published=" << s.cutover_committed << " retired=" << s.retired_generation_present
             << " reclaimed=" << s.old_index_reclaimed << " reason=" << std::quoted(s.reason) << '\n' << std::flush;
    }

    void map(const char* label, const Map& state) {
        out_ << label;
        for (const auto& [key, value] : state) out_ << ' ' << key << '=' << std::quoted(value);
        out_ << '\n' << std::flush;
    }

    void plan(const std::string& label, const std::vector<Operation>& ops) {
        for (std::size_t i = 0; i < ops.size(); ++i) {
            const auto& op = ops[i];
            out_ << "planned " << label << ' ' << i << ' ' << static_cast<int>(op.kind)
                 << ' ' << op.key << ' ' << op.upper << ' ' << std::quoted(op.value) << '\n';
        }
        out_ << std::flush;
    }

    void lease_rows(std::size_t client, const char* label, const Rows& rows) {
        out_ << "lease " << client << ' ' << label;
        for (const auto& [key, value] : rows) out_ << ' ' << key << '=' << std::quoted(value);
        out_ << '\n' << std::flush;
    }

    void wave(const std::string& label, const std::vector<Operation>& ops, const Map& before, const Map& after) {
        out_ << "wave " << label << '\n';
        for (const auto& op : ops) {
            out_ << "op " << op.client << ' ' << op.begin << ' ' << op.end << ' ' << static_cast<int>(op.kind)
                 << ' ' << op.key << ' ' << op.upper << ' ' << std::quoted(op.value) << " delete=" << op.deleted
                 << " point=" << (op.point ? 1 : 0) << ' ' << std::quoted(op.point.value_or(""))
                 << " error=" << std::quoted(op.error);
            for (const auto& [key, value] : op.entries) out_ << ' ' << key << '=' << std::quoted(value);
            out_ << '\n';
        }
        // Map deltas plus the initial map reconstruct every wave boundary.
        out_ << "delta";
        for (const auto& [key, value] : after) {
            const auto seen = before.find(key);
            if (seen == before.end() || seen->second != value) out_ << " put:" << key << '=' << std::quoted(value);
        }
        for (const auto& entry : before)
            if (!after.count(entry.first)) out_ << " delete:" << entry.first;
        out_ << '\n' << std::flush;
        operations += ops.size();
        ++waves;
    }

    std::size_t operations = 0, waves = 0;
private:
    std::ostream& out_;
};

Map read_map(const OnlineAdaptiveIndex& index) {
    const auto rows = index.range(std::numeric_limits<int>::min(), std::numeric_limits<int>::max());
    const Map map(rows.begin(), rows.end());
    require(Rows(map.begin(), map.end()) == rows, "full range returned duplicate or unordered rows");
    return map;
}

class ClientWave {
public:
    ClientWave(OnlineAdaptiveIndex& index, std::vector<Operation> ops)
        : ops_(std::move(ops)), barrier_(ops_.size()) {
        threads_.reserve(ops_.size());
        try {
            for (std::size_t i = 0; i < ops_.size(); ++i) {
                threads_.emplace_back([&, i] {
                    auto& op = ops_[i];
                    op.client = i;
                    try {
                        barrier_.arrive();
                        op.begin = clock_.fetch_add(1);
                        switch (op.kind) {
                        case Kind::Put: index.insert(op.key, op.value); break;
                        case Kind::Delete: op.deleted = index.erase(op.key); break;
                        case Kind::Point: op.point = index.find(op.key); break;
                        case Kind::Range: op.entries = index.range(op.key, op.upper); break;
                        }
                    } catch (const std::exception& error) {
                        op.error = error.what();
                    } catch (...) {
                        op.error = "non-standard exception";
                    }
                    op.end = clock_.fetch_add(1);
                });
            }
        } catch (...) {
            join();
            throw;
        }
    }

    ~ClientWave() { join(); }
    const std::vector<Operation>& finish() { join(); return ops_; }

private:
    void join() {
        for (auto& thread : threads_) if (thread.joinable()) thread.join();
    }

    std::vector<Operation> ops_;
    StartBarrier barrier_;
    std::atomic<std::size_t> clock_{1};
    std::vector<std::thread> threads_;
};

void verify_wave(OnlineAdaptiveIndex& index, Trace& trace, Map& prior, std::uint64_t& sequence,
                 const std::string& name, const std::vector<Operation>& ops) {
    Map observed = read_map(index);
    trace.wave(name, ops, prior, observed);
    trace.record_state(name, index);
    for (const auto& op : ops) {
        require(op.error.empty() && op.begin && op.end > op.begin, "foreground call failed");
        sequence += (op.kind == Kind::Put || (op.kind == Kind::Delete && op.deleted));
    }
    require(index.mutation_sequence() == sequence, "foreground mutation sequence discontinuity");
    // Limit the search state to the keys the wave can mutate or observe.
    for (const auto& [key, current] : observed) {
        const auto before = prior.find(key);
        if (before != prior.end() && before->second == current) continue;
        require(std::any_of(ops.begin(), ops.end(), [key](const auto& op) {
            return op.kind == Kind::Put && op.key == key;
        }), "unexpected added or modified key");
    }
    for (const auto& [key, value] : prior) {
        if (!observed.count(key)) require(std::any_of(ops.begin(), ops.end(), [key](const auto& op) {
            return op.kind == Kind::Delete && op.key == key;
        }), "unexpected removed key");
    }
    const auto relevant = [&](const Map& map) {
        Map reduced;
        for (const auto& op : ops) {
            const auto high = op.kind == Kind::Range ? op.upper : op.key;
            for (auto it = map.lower_bound(op.key); it != map.end() && it->first <= high; ++it)
                reduced.insert(*it);
        }
        return reduced;
    };
    const auto expected_final = relevant(observed);
    require(HistoryOracle(ops, expected_final).legal(0, relevant(prior)), "no legal bounded history");
    prior = std::move(observed);
}

void run_wave(OnlineAdaptiveIndex& index, Trace& trace, Map& state, std::uint64_t& sequence,
              const std::string& label, std::vector<Operation> ops) {
    trace.plan(label, ops);
    ClientWave wave(index, std::move(ops));
    verify_wave(index, trace, state, sequence, label, wave.finish());
}

enum class Mix { Read, Write, Mixed };
const char* mix_name(Mix mix) {
    return mix == Mix::Read ? "read" : mix == Mix::Write ? "write" : "mixed";
}

std::vector<Operation> workload(std::mt19937& rng, std::size_t clients, Mix mix, bool hot,
                                unsigned offset) {
    const auto& recipe = mix == Mix::Read
        ? std::array<Kind, 8>{Kind::Point,Kind::Range,Kind::Point,Kind::Point,Kind::Put,Kind::Range,Kind::Point,Kind::Delete}
        : mix == Mix::Write
        ? std::array<Kind, 8>{Kind::Put,Kind::Delete,Kind::Put,Kind::Put,Kind::Point,Kind::Delete,Kind::Range,Kind::Put}
        : std::array<Kind, 8>{Kind::Put,Kind::Delete,Kind::Point,Kind::Range,Kind::Put,Kind::Point,Kind::Delete,Kind::Range};
    std::vector<Operation> ops;
    for (std::size_t i = 0; i < clients; ++i) {
        const int base = hot ? 0 : 8 * static_cast<int>(i);
        const int key = 800 + base + static_cast<int>(rng() % (hot ? 2 : 8));
        ops.emplace_back(recipe[(i + offset) % recipe.size()], key, hot ? 802 : 807 + base,
                         "v" + std::to_string(offset) + "-" + std::to_string(i) + "-" + std::to_string(rng()));
    }
    return ops;
}

std::vector<Operation> puts(std::size_t clients, int key, const std::string& prefix) {
    std::vector<Operation> ops;
    for (std::size_t i = 0; i < clients; ++i)
        ops.emplace_back(Kind::Put,key+static_cast<int>(i),key+static_cast<int>(i),prefix+std::to_string(i));
    return ops;
}

Map initialize(OnlineAdaptiveIndex& index, Trace& trace) {
    Map state;
    for (int i = 0; i < 1024; ++i) {
        index.insert(i, "init" + std::to_string(i));
        state.emplace(i, "init" + std::to_string(i));
    }
    trace.map("initial", state);
    require(read_map(index) == state && index.mutation_sequence() == state.size(), "incorrect initial generation");
    return state;
}

void clean(const OnlineMigrationStatus& s) {
    require(!s.pending_mutations && !s.in_flight_replay_entries && !s.log_current_entries &&
            !s.preserved_value_entries && !s.retired_generation_present, "terminal state retains migration data");
}

void complete(OnlineAdaptiveIndex& index, Trace& trace, Family target, const Map& state,
              std::optional<std::uint64_t> cutover = {}) {
    require(index.wait_for_migration(5s), "migration did not terminate");
    trace.record_state("terminal",index);
    const auto s = index.migration_status();
    clean(s);
    require(s.state == Stage::Completed && s.cutover_committed && s.old_index_reclaimed &&
            index.current_choice() == target && s.cutover_sequence == s.candidate_sequence &&
            s.cutover_sequence == s.source_sequence && s.captured_mutations == s.replayed_mutations &&
            s.snapshot_sequence + s.replayed_mutations == s.cutover_sequence &&
            (!cutover || *cutover == s.cutover_sequence) && read_map(index) == state,
            "published generation violated parity, reclamation, timing order, or final state");
}

void controlled(Family source, Family target, std::size_t clients, bool cancel_first, Trace& trace) {
    std::array<Pause, phase_count> pauses;
    const auto at = [&](Phase phase) -> Pause& { return pauses[static_cast<unsigned>(phase)]; };
    std::array<bool, phase_count> touched{};
    unsigned ready_observations = 0;
    std::atomic<bool> armed{true};
    std::atomic<bool> block_writer{false};
    const auto point = [&](Phase phase) {
        auto& first = touched[static_cast<unsigned>(phase)];
        if (armed.load() && !first) { first = true; at(phase).stop(); }
    };
    OnlineMigrationOptions options;
    options.snapshot_batch_size = 32;
    options.replay_batch_size = 16;
    options.migration_timeout = 20s;
    options.on_snapshot_batch = [&](std::size_t count) { if (count > 0 && count < 1024) point(Phase::Snapshot); };
    options.on_build_progress = [&](std::size_t count) { if (count > 0 && count < 1024) point(Phase::Build); };
    options.on_replay_progress = [&](std::uint64_t, std::size_t remaining) { if (remaining) point(Phase::Detached); };
    options.on_stage = [&](Stage s) {
        if (s == Stage::ReadyToCutover) {
            if (++ready_observations == 1) point(Phase::Ready);
            else point(Phase::ReadyAgain);
        }
        if (s == Stage::DrainingOldReaders) point(Phase::Draining);
    };
    options.on_before_insert_gate = [&] {
        if (block_writer.exchange(false)) at(Phase::Admission).stop();
    };
    OnlineAdaptiveIndex index(source,options);
    ReleasePauses release_on_failure(pauses);
    Map state = initialize(index, trace);
    std::uint64_t sequence = state.size();
    std::mt19937 rng(static_cast<std::uint32_t>(1781+clients));
    const auto boundary = sequence;
    require(index.start_migration(target), "initial migration rejected");
    at(Phase::Snapshot).wait();
    trace.record_state("snapshot",index);
    const auto snapshot = index.migration_status();
    require(index.current_choice() == source && snapshot.state == Stage::Snapshotting &&
            snapshot.snapshot_sequence == boundary, "wrong snapshot authority or boundary");
    run_wave(index,trace,state,sequence,"snapshot-overwrites",puts(clients,900,"snapshot"));
    std::vector<Operation> deletes;
    for (std::size_t i = 0; i < clients; ++i)
        deletes.emplace_back(Kind::Delete,950+static_cast<int>(i),0);
    run_wave(index,trace,state,sequence,"snapshot-deletes",std::move(deletes));
    at(Phase::Snapshot).resume();
    at(Phase::Build).wait();
    trace.record_state("build",index);
    require(index.current_choice() == source && index.migration_status().snapshot_entries == boundary,
            "source authority or snapshot cardinality changed during build");
    run_wave(index,trace,state,sequence,"build-inserts",puts(clients,1100,"build"));
    run_wave(index,trace,state,sequence,"build-clients",workload(rng,clients,Mix::Mixed,true,0));
    std::vector<Operation> conflicting;
    for (std::size_t i = 0; i < clients; ++i)
        conflicting.emplace_back(i % 2 == 0 ? Kind::Put : Kind::Delete, 802, 802, "hot-" + std::to_string(i));
    run_wave(index, trace, state, sequence, "same-key-overwrites-deletes", std::move(conflicting));
    at(Phase::Build).resume();
    at(Phase::Detached).wait();
    trace.record_state("detached",index);
    require(index.current_choice() == source && index.migration_status().in_flight_replay_unapplied > 0,
            "expected detached unapplied mutations");
    run_wave(index,trace,state,sequence,"detached-writes",puts(clients,900,"detached"));
    run_wave(index,trace,state,sequence,"detached-clients",workload(rng,clients,Mix::Read,true,2));
    require(index.migration_status().pending_mutations >= clients, "detached replay did not retain new pending mutations");
    at(Phase::Detached).resume();
    at(Phase::Ready).wait();
    trace.record_state("first-ready",index);
    auto ready = index.migration_status();
    require(index.current_choice() == source && !ready.cutover_committed && ready.sequence_lag == 0 &&
            ready.candidate_sequence == sequence && !ready.pending_mutations, "first Ready lacks sequence parity");
    run_wave(index,trace,state,sequence,"ready-writes",puts(clients,900,"ready"));
    require(index.migration_status().sequence_lag == clients, "Ready mutations did not invalidate candidate parity");
    at(Phase::Ready).resume();
    at(Phase::ReadyAgain).wait();
    trace.record_state("ready-after-catch-up", index);
    const auto caught_up = index.migration_status();
    require(index.current_choice() == source && !caught_up.cutover_committed && caught_up.sequence_lag == 0 &&
            caught_up.candidate_sequence == sequence && !caught_up.pending_mutations &&
            caught_up.replay_rounds > ready.replay_rounds, "candidate did not catch up after first Ready");
    if (cancel_first) {
        require(index.cancel_migration(), "cancellation did not win pre-publication gate");
        armed.store(false);
        at(Phase::ReadyAgain).resume();
        require(index.wait_for_migration(5s), "cancel did not finish");
        trace.record_state("cancelled",index);
        const auto cancelled = index.migration_status();
        clean(cancelled);
        require(cancelled.state == Stage::Cancelled && !cancelled.cutover_committed &&
                index.current_choice() == source && read_map(index) == state, "cancel lost source state");
        require(index.start_migration(target), "immediate restart failed");
        complete(index,trace,target,state,sequence);
        const auto restarted = index.migration_status();
        require(restarted.snapshot_sequence == sequence && !restarted.captured_mutations &&
                !restarted.replayed_mutations && restarted.reason.empty(), "restart inherited stale migration state");
        return;
    }
    std::vector<OnlineAdaptiveIndex::ReadLease> leases;
    for (std::size_t i = 0; i < clients; ++i) leases.push_back(index.acquire_read());
    block_writer.store(true);
    auto delayed_ops = puts(1, 900, "post-publication");
    trace.plan("in-flight-across-publication", delayed_ops);
    ClientWave delayed(index, std::move(delayed_ops));
    ReleasePauses release_delayed_on_failure(pauses);
    at(Phase::Admission).wait();
    const auto cutover = sequence;
    at(Phase::ReadyAgain).resume();
    at(Phase::Draining).wait();
    trace.record_state("publication",index);
    require(index.current_choice() == target && index.migration_status().retired_generation_present &&
            !index.cancel_migration(), "publication did not win cancellation race");
    require(index.mutation_sequence() == cutover && read_map(index) == state,
            "candidate contents at publication differ from source before cutover");
    at(Phase::Admission).resume();
    const auto old_rows = contents(state,899,920);
    verify_wave(index,trace,state,sequence,"in-flight-across-publication",delayed.finish());
    const auto live_rows = contents(state,899,920);
    std::vector<Rows> old_replies(clients), new_replies(clients);
    std::vector<std::exception_ptr> errors(clients);
    std::vector<std::thread> readers;
    StartBarrier readers_start(clients);
    readers.reserve(clients);
    try {
        for (std::size_t i = 0; i < clients; ++i) readers.emplace_back([&, i] {
            try {
                readers_start.arrive();
                old_replies[i] = leases[i].range(899,920);
                new_replies[i] = index.range(899,920);
            } catch (...) { errors[i] = std::current_exception(); }
        });
    } catch (...) {
        for (auto& reader : readers) reader.join();
        throw;
    }
    for (auto& thread : readers) thread.join();
    trace.operations += 2 * clients;
    for (std::size_t i = 0; i < clients; ++i) {
        trace.lease_rows(i, "retired", old_replies[i]);
        trace.lease_rows(i, "live", new_replies[i]);
        if (errors[i]) std::rethrow_exception(errors[i]);
        require(old_replies[i] == old_rows && new_replies[i] == live_rows, "stale or unsafe generation read");
    }
    at(Phase::Draining).resume();
    while (leases.size() > 1) leases.pop_back();
    // Give the worker a chance to finish if it mistakenly ignored the final lease.
    require(!index.wait_for_migration(100ms) && index.migration_status().retired_generation_present,
            "old generation reclaimed before last lease drained");
    leases.clear();
    complete(index,trace,target,state,cutover);
}

void stress(Family source, Family target, std::size_t clients, Mix mix, bool hot, unsigned seed, Trace& trace) {
    OnlineAdaptiveIndex index(source);
    Map state = initialize(index,trace);
    std::uint64_t sequence = state.size();
    std::mt19937 rng(seed);
    require(index.start_migration(target), "stress migration rejected");
    for (unsigned wave = 0; wave < 16; ++wave)
        run_wave(index,trace,state,sequence,std::to_string(wave),workload(rng,clients,mix,hot,wave));
    complete(index,trace,target,state);
}

void extended(Family source, Family target, std::size_t clients, unsigned seed, Trace& trace) {
    std::array<Pause, phase_count> pauses;
    auto& build = pauses[0];
    auto& replay = pauses[1];
    std::atomic<unsigned> attempt{0};
    OnlineMigrationOptions options;
    options.selective_detached_replay = true;
    options.scheduler.emplace();
    options.migration_timeout = 20s;
    options.on_stage = [&](Stage stage) {
        if (stage == Stage::Building && attempt.load() == 1) build.stop();
    };
    options.on_replay_progress = [&](std::uint64_t, std::size_t) {
        if (attempt.load() == 1) replay.stop();
    };
    OnlineAdaptiveIndex index(source, options);
    ReleasePauses release_on_failure(pauses);
    Map state = initialize(index, trace);
    std::uint64_t sequence = index.mutation_sequence();
    std::mt19937 rng(seed);
    attempt.store(1);
    require(index.start_migration(target), "extended initial migration rejected");
    build.wait();
    for (unsigned wave = 0; wave < 8; ++wave) {
        std::vector<Operation> overwrites(clients, {Kind::Put, 800, 800, "common"});
        run_wave(index, trace, state, sequence, "repeat-" + std::to_string(wave), std::move(overwrites));
    }
    for (unsigned wave = 0; wave < 32; ++wave) {
        run_wave(index, trace, state, sequence, "build-" + std::to_string(wave),
                 workload(rng, clients, Mix::Mixed, true, wave));
        index.observe_foreground_service(1ms);
    }
    require(index.current_choice() == source, "source changed during construction");
    build.resume();
    replay.wait();
    require(index.cancel_migration(), "extended partial replay cancellation rejected");
    replay.resume();
    require(index.wait_for_migration(5s), "extended cancellation did not terminate");
    trace.record_state("partial-replay-cancel", index);
    const auto stopped = index.migration_status();
    clean(stopped);
    require(stopped.state == Stage::Cancelled && !stopped.cutover_committed && stopped.replayed_mutations > 0 &&
            stopped.physical_replay_operations < stopped.replayed_mutations &&
            index.current_choice() == source && read_map(index) == state, "partial compressed replay changed source");
    for (const auto family : {target, source}) {
        attempt.fetch_add(1);
        require(index.start_migration(family), "extended restart rejected");
        for (unsigned wave = 32; wave < 80; ++wave)
            run_wave(index, trace, state, sequence, "restart-" + std::to_string(attempt.load()) + "-" + std::to_string(wave),
                     workload(rng, clients, Mix::Mixed, true, wave));
        complete(index, trace, family, state);
    }
}

using Edge = std::pair<Family,Family>;
const std::array<Edge,2> native_edges{{{Family::BPlusTree,Family::PGM},{Family::PGM,Family::BPlusTree}}};
#ifdef ADAPTIVECORE_ENABLE_OFFICIAL_PGM
const std::array<Edge,4> official_edges{{{Family::BPlusTree,Family::OfficialDynamicPGM},
    {Family::OfficialDynamicPGM,Family::BPlusTree},{Family::PGM,Family::OfficialDynamicPGM},
    {Family::OfficialDynamicPGM,Family::PGM}}};
#endif
} // namespace

int main(int argc, char** argv) {
    try {
        require(argc >= 2 && argc <= 4,
                "usage: MultiClientMigrationTests --controlled|--stress|--extended [history-file [schedule-number]]");
        const std::string mode = argv[1];
        require(mode == "--controlled" || mode == "--stress" || mode == "--extended", "unknown campaign");
        std::size_t selected = 0;
        if (argc == 4) {
            const std::string selection = argv[3];
            std::size_t parsed = 0;
            selected = std::stoul(selection, &parsed);
            require(selected > 0 && parsed == selection.size(), "invalid schedule number");
        }
        const char* history = argc >= 3 ? argv[2] : mode == "--controlled"
            ? "multi_client_controlled_history.txt" : mode == "--stress"
            ? "multi_client_stress_history.txt" : "multi_client_extended_history.txt";
        std::ofstream out(history);
        require(static_cast<bool>(out), "cannot create history file");
        std::size_t schedule_id = 0, schedule_count = 0, operation_count = 0, wave_count = 0;
        const auto started = Clock::now();
        const auto run = [&](Family from, Family to, std::size_t clients, Mix mix, bool hot, unsigned seed, bool cancel) {
            ++schedule_id;
            if (selected && selected != schedule_id) return;
            out << "schedule " << schedule_id << ' ' << family(from) << ' ' << family(to) << ' ' << clients
                << ' ' << mix_name(mix) << " hot=" << hot << " seed=" << seed << " cancel=" << cancel << '\n' << std::flush;
            Trace trace(out);
            try {
                if (mode == "--controlled") controlled(from,to,clients,cancel,trace);
                else if (mode == "--extended") extended(from,to,clients,seed,trace);
                else stress(from,to,clients,mix,hot,seed,trace);
            } catch (const std::exception& error) {
                out << "schedule-fail " << schedule_id << ' ' << std::quoted(error.what()) << '\n' << std::flush;
                std::cerr << "Schedule " << schedule_id << " failed. History saved to " << history << '\n';
                throw;
            }
            operation_count += trace.operations;
            wave_count += trace.waves;
            ++schedule_count;
            out << "schedule-pass " << schedule_id << '\n' << std::flush;
        };
        const auto campaign = [&](auto edges, bool supplemental) {
            for (const auto& [source,target] : edges) {
                for (std::size_t clients : {1U,2U,4U,8U}) {
                    if (mode == "--controlled") {
                        for (bool cancel : {false,true}) run(source,target,clients,Mix::Mixed,true,
                                                            static_cast<unsigned>(1781+clients),cancel);
                    } else if (mode == "--extended") {
                        run(source,target,clients,Mix::Mixed,true,20311U,true);
                    } else if (!supplemental || clients >= 2) {
                        for (Mix mix : {Mix::Read,Mix::Write,Mix::Mixed})
                            for (bool hot : {false,true})
                                for (unsigned seed : {20261U,20262U}) {
                                    if (supplemental && (mix != Mix::Mixed || seed != 20261U)) continue;
                                    run(source,target,clients,mix,hot,seed,false);
                                }
                    }
                }
            }
        };
        campaign(native_edges,false);
#ifdef ADAPTIVECORE_ENABLE_OFFICIAL_PGM
        const auto native_schedules = schedule_count;
        const auto native_operations = operation_count;
        campaign(official_edges,true);
        std::cout << "official schedules=" << schedule_count-native_schedules
                  << " operations=" << operation_count-native_operations << '\n';
#endif
        require(schedule_count > 0, "schedule number is out of range");
        require(static_cast<bool>(out), "could not write complete validation history");
        const auto peak = sample_process_resources().peak_working_set_bytes;
        std::cout << "completed schedules=" << schedule_count << " waves=" << wave_count
                  << " operations=" << operation_count
                  << " wall_ms=" << std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-started).count()
                  << " peak_working_set_bytes=" << (peak ? std::to_string(*peak) : "unavailable") << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Multi-client validation failed: " << error.what() << '\n';
        return 1;
    }
}
