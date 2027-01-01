#include "TestCheck.h"
#include "../src/migration/OnlineAdaptiveIndex.h"
#include "../src/migration/MigrationBackend.h"
#include "../src/index/PGMIndex.h"

#include <condition_variable>
#include <future>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <thread>

using namespace std::chrono_literals;

// Handshakes, not sleeps, establish which mutations occur at each boundary.
struct Pause {
    std::mutex mutex;
    std::condition_variable changed;
    bool reached = false;
    bool released = false;
    void stop() {
        std::unique_lock<std::mutex> lock(mutex);
        reached = true;
        changed.notify_all();
        CHECK(changed.wait_for(lock, 5s, [this] { return released; }));
    }
    void wait() {
        std::unique_lock<std::mutex> lock(mutex);
        CHECK(changed.wait_for(lock, 5s, [this] { return reached; }));
    }
    void resume() {
        std::lock_guard<std::mutex> lock(mutex);
        released = true;
        changed.notify_all();
    }
};
std::vector<Index::Entry> contents(const std::map<int, std::string>& reference) {
    return {reference.begin(), reference.end()};
}
void check_contents(OnlineAdaptiveIndex& index, const std::map<int, std::string>& reference) {
    CHECK(index.size() == reference.size());
    CHECK(index.range(std::numeric_limits<int>::min(), std::numeric_limits<int>::max()) == contents(reference));
    for (const auto& [key, value] : reference) CHECK(index.find(key).value() == value);
}
void test_bidirectional_replay() {
    for (auto source : {IndexChoice::BPlusTree, IndexChoice::PGM}) {
        const auto target = source == IndexChoice::PGM ? IndexChoice::BPlusTree : IndexChoice::PGM;
        Pause building;
        OnlineMigrationOptions options;
        options.replay_batch_size = 2;
        options.on_stage = [&](MigrationState state) { if (state == MigrationState::Building) building.stop(); };
        OnlineAdaptiveIndex index(source, options);
        std::map<int, std::string> reference;
        for (int key = -20; key <= 20; ++key) { index.insert(key, "old"); reference[key] = "old"; }
        CHECK(index.start_migration(target));
        building.wait();
        CHECK(index.current_choice() == source);
        CHECK(!index.start_migration(target));
        index.insert(5, "one"); reference[5] = "one";
        index.insert(5, "two"); reference[5] = "two";
        CHECK(index.erase(6)); reference.erase(6);
        CHECK(index.erase(5)); reference.erase(5);
        index.insert(5, "three"); reference[5] = "three";
        index.insert(100, "new"); reference[100] = "new";
        const auto before = index.mutation_sequence();
        CHECK(!index.erase(999));
        CHECK(index.mutation_sequence() == before);
        check_contents(index, reference); // Foreground service works during build.
        building.resume();
        CHECK(index.wait_for_migration(5s));
        const auto status = index.migration_status();
        CHECK(status.state == MigrationState::Completed);
        CHECK(status.cutover_committed && status.old_index_reclaimed);
        CHECK(status.captured_mutations == 6);
        CHECK(status.replayed_mutations == 6);
        CHECK(status.replay_rounds == 3);
        CHECK(status.pending_mutations == 0);
        CHECK(status.cutover_sequence == index.mutation_sequence());
        CHECK(index.current_choice() == target);
        check_contents(index, reference);
        CHECK(index.start_migration(source));
        CHECK(index.wait_for_migration(5s));
        CHECK(index.current_choice() == source);
        check_contents(index, reference);
    }
}
void test_snapshot_preserves_unscanned_values() {
    Pause snapshot;
    OnlineMigrationOptions options;
    options.snapshot_batch_size = 1;
    bool paused = false;
    options.on_snapshot_batch = [&](std::size_t count) {
        if (!paused && count == 1) { paused = true; snapshot.stop(); }
    };
    OnlineAdaptiveIndex index(IndexChoice::BPlusTree, options);
    std::map<int, std::string> reference{{1,"one"},{10,"ten"},{20,"twenty"}};
    for (const auto& entry : reference) index.insert(entry.first, entry.second);
    CHECK(index.start_migration(IndexChoice::PGM));
    snapshot.wait();
    CHECK(index.erase(10)); reference.erase(10); // Deleted before its snapshot turn.
    index.insert(20, "new20"); reference[20] = "new20";
    index.insert(15, "fifteen"); reference[15] = "fifteen";
    index.insert(-1, "behind-cursor"); reference[-1] = "behind-cursor";
    CHECK(index.erase(1)); reference.erase(1); // Already snapshotted.
    snapshot.resume();
    CHECK(index.wait_for_migration(5s));
    CHECK(index.migration_status().state == MigrationState::Completed);
    CHECK(index.migration_status().snapshot_entries == 3);
    CHECK(index.migration_status().captured_mutations == 5);
    check_contents(index, reference);
}
void test_ready_boundary_writes() {
    Pause ready;
    OnlineMigrationOptions options;
    bool paused = false;
    options.on_stage = [&](MigrationState state) {
        if (!paused && state == MigrationState::ReadyToCutover) { paused = true; ready.stop(); }
    };
    OnlineAdaptiveIndex index(IndexChoice::BPlusTree, options);
    index.insert(1,"old");
    CHECK(index.start_migration(IndexChoice::PGM));
    ready.wait();
    index.insert(1,"last");
    index.insert(2,"two");
    ready.resume();
    CHECK(index.wait_for_migration(5s));
    CHECK(index.migration_status().replayed_mutations == 2);
    CHECK(index.find(1).value() == "last");
    CHECK(index.find(2).value() == "two");
}
void test_cancellation_at_each_stage() {
    for (auto stage : {MigrationState::Snapshotting, MigrationState::Building,
                       MigrationState::CatchingUp, MigrationState::ReadyToCutover}) {
        Pause pause;
        OnlineMigrationOptions options;
        options.on_stage = [&](MigrationState state) { if (state == stage) pause.stop(); };
        OnlineAdaptiveIndex index(IndexChoice::BPlusTree, options);
        index.insert(1,"old");
        CHECK(index.start_migration(IndexChoice::PGM));
        pause.wait();
        CHECK(index.cancel_migration());
        index.insert(1,"after-cancel");
        index.insert(2,"two");
        pause.resume();
        CHECK(index.wait_for_migration(5s));
        CHECK(index.migration_status().state == MigrationState::Cancelled);
        CHECK(!index.migration_status().cutover_committed);
        CHECK(index.migration_status().pending_mutations == 0);
        CHECK(index.current_choice() == IndexChoice::BPlusTree);
        CHECK(index.find(1).value() == "after-cancel");
        CHECK(index.find(2).value() == "two");
        CHECK(!index.cancel_migration());
    }
}
void test_backlog_and_worker_failure() {
    Pause build;
    OnlineMigrationOptions options;
    options.maximum_pending_mutations = 2;
    options.on_stage = [&](MigrationState state) { if (state == MigrationState::Building) build.stop(); };
    OnlineAdaptiveIndex index(IndexChoice::BPlusTree, options);
    CHECK(index.start_migration(IndexChoice::PGM));
    build.wait();
    for (int key = 0; key < 5; ++key) index.insert(key,"v");
    CHECK(index.migration_status().pending_mutations == 2);
    build.resume();
    CHECK(index.wait_for_migration(5s));
    CHECK(index.migration_status().state == MigrationState::Cancelled);
    CHECK(index.migration_status().reason == "delta backlog limit");
    CHECK(index.size() == 5);
    CHECK(index.current_choice() == IndexChoice::BPlusTree);
    const auto boundary = index.mutation_sequence();
    const auto cancelled = index.migration_status();
    CHECK(!cancelled.cutover_committed && !cancelled.retired_generation_present);
    CHECK(!cancelled.pending_mutations && !cancelled.in_flight_replay_entries &&
          !cancelled.log_current_entries && !cancelled.preserved_value_entries);
    CHECK(index.start_migration(IndexChoice::PGM));
    CHECK(index.wait_for_migration(5s));
    const auto restarted = index.migration_status();
    CHECK(restarted.state == MigrationState::Completed && restarted.old_index_reclaimed);
    CHECK(restarted.snapshot_sequence == boundary && restarted.cutover_sequence == boundary);
    CHECK(!restarted.captured_mutations && !restarted.replayed_mutations);
    check_contents(index, {{0,"v"},{1,"v"},{2,"v"},{3,"v"},{4,"v"}});

    OnlineMigrationOptions failing;
    failing.on_stage = [](MigrationState state) {
        if (state == MigrationState::Building) throw std::runtime_error("injected build failure");
    };
    OnlineAdaptiveIndex failure(IndexChoice::BPlusTree, failing);
    failure.insert(1,"safe");
    CHECK(failure.start_migration(IndexChoice::PGM));
    CHECK(failure.wait_for_migration(5s));
    CHECK(failure.migration_status().state == MigrationState::Failed);
    CHECK(failure.find(1).value() == "safe");
    failure.insert(2,"usable");
    CHECK(failure.size() == 2);

    OnlineMigrationOptions observer_failure;
    observer_failure.on_stage = [](MigrationState stage) {
        if (stage == MigrationState::DrainingOldReaders)
            throw std::runtime_error("injected observer failure");
    };
    OnlineAdaptiveIndex committed(IndexChoice::BPlusTree, observer_failure);
    committed.insert(1,"committed");
    CHECK(committed.start_migration(IndexChoice::PGM));
    CHECK(committed.wait_for_migration(5s));
    CHECK(committed.migration_status().state == MigrationState::Completed);
    CHECK(committed.migration_status().old_index_reclaimed);
    CHECK(committed.migration_status().reason.find("observer failure") != std::string::npos);
    CHECK(committed.find(1).value() == "committed");
}
void test_old_reader_lifetime() {
    Pause drain;
    OnlineMigrationOptions options;
    options.on_stage = [&](MigrationState state) { if (state == MigrationState::DrainingOldReaders) drain.stop(); };
    OnlineAdaptiveIndex index(IndexChoice::BPlusTree, options);
    index.insert(1,"old");
    std::optional<OnlineAdaptiveIndex::ReadLease> reader(index.acquire_read());
    CHECK(index.start_migration(IndexChoice::PGM));
    drain.wait();
    CHECK(index.current_choice() == IndexChoice::PGM);
    CHECK(!index.cancel_migration());
    CHECK(!index.wait_for_migration(0ms));
    index.insert(1,"new");
    CHECK(index.find(1).value() == "new");
    CHECK(reader->find(1).value() == "old");
    drain.resume();
    reader.reset();
    CHECK(index.wait_for_migration(5s));
    CHECK(index.migration_status().old_index_reclaimed);

    std::optional<OnlineAdaptiveIndex::ReadLease> surviving;
    {
        auto owner = std::make_unique<OnlineAdaptiveIndex>();
        owner->insert(9,"survives-owner");
        surviving.emplace(owner->acquire_read());
        CHECK(owner->start_migration(IndexChoice::PGM));
        // Destruction joins the worker without waiting forever for this lease.
    }
    CHECK(surviving->find(9).value() == "survives-owner");
}
void test_cancellable_pgm_construction() {
    std::vector<Index::Entry> entries;
    for (int key = -100; key < 100; ++key) entries.emplace_back(key,"v");
    PGMIndex ordinary(1), candidate(1);
    CHECK(!candidate.bulk_load_sorted({}, [] { return true; }));
    ordinary.bulk_load(entries);
    CHECK(candidate.bulk_load_sorted(entries, [] { return false; }));
    CHECK(candidate.range(-100,100) == ordinary.range(-100,100));
    CHECK(candidate.segment_count() == ordinary.segment_count());
    unsigned calls = 0;
    CHECK(!candidate.bulk_load_sorted(entries, [&] { return ++calls > 3; }));
    CHECK(candidate.bulk_load_sorted(entries, [] { return false; }));
    candidate.insert(999,"new");
    CHECK(!candidate.prepare_for_reads([] { return true; }));
    CHECK(candidate.prepare_for_reads([] { return false; }));
    CHECK(candidate.find(999).value() == "new");
    bool rejected = false;
    try { candidate.bulk_load_sorted({{2,"v"},{1,"v"}}, [] { return false; }); }
    catch (const std::invalid_argument&) { rejected = true; }
    CHECK(rejected);
}
void test_concurrent_clients() {
    Pause build;
    OnlineMigrationOptions options;
    options.maximum_pending_mutations = 8192;
    options.on_stage = [&](MigrationState state) { if (state == MigrationState::Building) build.stop(); };
    OnlineAdaptiveIndex index(IndexChoice::BPlusTree, options);
    for (int key = 0; key < 100; ++key) index.insert(key,"initial");
    CHECK(index.start_migration(IndexChoice::PGM));
    build.wait();
    std::vector<std::thread> clients;
    for (int client = 0; client < 4; ++client) {
        clients.emplace_back([&,client] {
            for (int key = 100 + client * 100; key < 200 + client * 100; ++key) {
                index.insert(key,"one");
                CHECK(index.find(key).value() == "one");
                index.insert(key,"two");
                CHECK(index.erase(key));
                CHECK(!index.find(key).has_value());
                index.insert(key,"final");
            }
        });
    }
    for (auto& client : clients) client.join();
    build.resume();
    CHECK(index.wait_for_migration(5s));
    CHECK(index.migration_status().state == MigrationState::Completed);
    CHECK(index.migration_status().captured_mutations == 1600);
    CHECK(index.migration_status().replayed_mutations == 1600);
    CHECK(index.size() == 500);
    for (int key = 100; key < 500; ++key) CHECK(index.find(key).value() == "final");
}

enum class HistoryKind { Put, Get, Delete, Range };
struct HistoryOperation {
    HistoryKind kind;
    std::string value;
    std::optional<std::string> observed{};
    bool erased = false;
    std::vector<Index::Entry> entries{};
    unsigned invoked = 0;
    unsigned returned = 0;
};
// Enumerate legal sequential histories, respecting completed-before-invoked edges.
bool legal_history(const std::vector<HistoryOperation>& history, unsigned used,
                   std::optional<std::string> value) {
    if (used == (1U << history.size()) - 1U) return true;
    for (std::size_t i = 0; i < history.size(); ++i) {
        if (used & (1U << i)) continue;
        const auto& operation = history[i];
        bool predecessor_missing = false;
        for (std::size_t j = 0; j < history.size(); ++j)
            if (!(used & (1U << j)) && history[j].returned < operation.invoked)
                predecessor_missing = true;
        if (predecessor_missing) continue;
        auto after = value;
        if (operation.kind == HistoryKind::Put) after = operation.value;
        if (operation.kind == HistoryKind::Get && operation.observed != value) continue;
        if (operation.kind == HistoryKind::Delete) {
            if (operation.erased != value.has_value()) continue;
            after.reset();
        }
        if (operation.kind == HistoryKind::Range) {
            const std::vector<Index::Entry> expected = value
                ? std::vector<Index::Entry>{{1,*value}} : std::vector<Index::Entry>{};
            if (operation.entries != expected) continue;
        }
        if (legal_history(history, used | (1U << i), after)) return true;
    }
    return false;
}
void test_histories_overlapping_cutover() {
    for (auto source : {IndexChoice::BPlusTree, IndexChoice::PGM}) {
        for (int trial = 0; trial < 8; ++trial) {
            Pause ready;
            bool first_ready = true;
            OnlineMigrationOptions options;
            options.on_stage = [&](MigrationState state) {
                if (first_ready && state == MigrationState::ReadyToCutover) {
                    first_ready = false; ready.stop();
                }
            };
            OnlineAdaptiveIndex index(source, options);
            index.insert(1,"initial");
            CHECK(index.start_migration(source == IndexChoice::PGM
                ? IndexChoice::BPlusTree : IndexChoice::PGM));
            ready.wait();
            std::vector<HistoryOperation> history{
                {HistoryKind::Put,"a"}, {HistoryKind::Get,""}, {HistoryKind::Delete,""},
                {HistoryKind::Put,"b"}, {HistoryKind::Range,""}, {HistoryKind::Get,""}};
            std::atomic<unsigned> clock{1};
            std::promise<void> first_write[2];
            std::promise<void> go;
            auto continue_clients = go.get_future().share();
            const auto client = [&](unsigned id) {
                for (unsigned offset = 0; offset < 3; ++offset) {
                    auto& operation = history[id * 3 + offset];
                    operation.invoked = clock.fetch_add(1);
                    if (operation.kind == HistoryKind::Put) index.insert(1,operation.value);
                    if (operation.kind == HistoryKind::Get) operation.observed = index.find(1);
                    if (operation.kind == HistoryKind::Delete) operation.erased = index.erase(1);
                    if (operation.kind == HistoryKind::Range) operation.entries = index.range(1,1);
                    operation.returned = clock.fetch_add(1);
                    if (offset == 0) {
                        first_write[id].set_value();
                        continue_clients.wait();
                    }
                }
            };
            std::thread a(client,0), b(client,1);
            CHECK(first_write[0].get_future().wait_for(5s) == std::future_status::ready);
            CHECK(first_write[1].get_future().wait_for(5s) == std::future_status::ready);
            ready.resume();
            go.set_value();
            a.join(); b.join();
            CHECK(index.wait_for_migration(5s));
            CHECK(index.migration_status().state == MigrationState::Completed);
            CHECK(legal_history(history, 0, std::string("initial")));
        }
    }
}
void test_deadline_and_invalid_options() {
    Pause pause;
    OnlineMigrationOptions options;
    options.migration_timeout = 1ms;
    options.on_stage = [&](MigrationState stage) { if (stage == MigrationState::Snapshotting) pause.stop(); };
    OnlineAdaptiveIndex index(IndexChoice::BPlusTree, options);
    index.insert(1,"safe");
    const auto started = std::chrono::steady_clock::now();
    CHECK(index.start_migration(IndexChoice::PGM));
    pause.wait();
    // A time-limit test deliberately holds the stage beyond its actual deadline.
    while (std::chrono::steady_clock::now() < started + 5ms) std::this_thread::yield();
    pause.resume();
    CHECK(index.wait_for_migration(5s));
    CHECK(index.migration_status().state == MigrationState::Cancelled);
    CHECK(index.migration_status().reason == "migration deadline");
    CHECK(index.find(1).value() == "safe");
    bool rejected = false;
    try { OnlineAdaptiveIndex invalid(IndexChoice::Hash); }
    catch (const std::invalid_argument&) { rejected = true; }
    CHECK(rejected);
    rejected = false;
    try { index.start_migration(IndexChoice::Hash); }
    catch (const std::invalid_argument&) { rejected = true; }
    CHECK(rejected);
    CHECK(!index.start_migration(IndexChoice::BPlusTree));
    options.snapshot_batch_size = 0;
    rejected = false;
    try { OnlineAdaptiveIndex invalid(IndexChoice::BPlusTree,options); }
    catch (const std::invalid_argument&) { rejected = true; }
    CHECK(rejected);
}
void test_mutations_during_candidate_construction() {
    for (auto source : {IndexChoice::BPlusTree, IndexChoice::PGM}) {
        const auto target = source == IndexChoice::PGM ? IndexChoice::BPlusTree : IndexChoice::PGM;
        Pause construction;
        bool paused = false;
        std::size_t copied = 0;
        OnlineMigrationOptions options;
        options.on_build_progress = [&](std::size_t count) {
            if (!paused && count > 0 && count < 600) {
                paused = true;
                copied = count;
                construction.stop();
            }
        };
        OnlineAdaptiveIndex index(source, options);
        std::map<int, std::string> reference;
        for (int key = 0; key < 600; ++key) {
            index.insert(key, "old"); reference[key] = "old";
        }
        const auto boundary = index.mutation_sequence();
        CHECK(index.start_migration(target));
        construction.wait();
        CHECK(copied > 0 && copied < reference.size());
        CHECK(index.migration_status().state == MigrationState::Building);
        CHECK(index.current_choice() == source);
        index.insert(0, "first"); reference[0] = "first";
        index.insert(0, "last"); reference[0] = "last";
        CHECK(index.erase(599)); reference.erase(599);
        index.insert(599, "reinserted"); reference[599] = "reinserted";
        index.insert(900, "new"); reference[900] = "new";
        check_contents(index, reference);
        construction.resume();
        CHECK(index.wait_for_migration(5s));
        const auto status = index.migration_status();
        CHECK(status.state == MigrationState::Completed);
        CHECK(status.snapshot_sequence == boundary);
        CHECK(status.captured_mutations == 5 && status.replayed_mutations == 5);
        CHECK(status.candidate_sequence == boundary + 5);
        CHECK(status.cutover_sequence == index.mutation_sequence());
        CHECK(status.old_index_reclaimed);
        CHECK(index.current_choice() == target);
        check_contents(index, reference);
    }
}

void test_mutations_during_detached_replay() {
    for (auto source : {IndexChoice::BPlusTree, IndexChoice::PGM}) {
        const auto target = source == IndexChoice::PGM ? IndexChoice::BPlusTree : IndexChoice::PGM;
        Pause building, replay;
        bool paused = false;
        std::size_t remaining = 0;
        std::vector<std::uint64_t> applied;
        OnlineMigrationOptions options;
        options.replay_batch_size = 2;
        options.on_stage = [&](MigrationState state) {
            if (state == MigrationState::Building) building.stop();
        };
        options.on_replay_progress = [&](std::uint64_t sequence, std::size_t left) {
            applied.push_back(sequence);
            if (!paused) {
                paused = true;
                remaining = left;
                replay.stop();
            }
        };
        OnlineAdaptiveIndex index(source, options);
        std::map<int, std::string> reference;
        for (int key = 0; key < 16; ++key) {
            index.insert(key, "old"); reference[key] = "old";
        }
        const auto boundary = index.mutation_sequence();
        CHECK(index.start_migration(target));
        building.wait();
        index.insert(1, "first"); reference[1] = "first";
        CHECK(index.erase(2)); reference.erase(2);
        index.insert(2, "reinserted"); reference[2] = "reinserted";
        building.resume();
        replay.wait();
        CHECK(remaining == 1); // One applied; another still in the detached batch.
        CHECK(applied.front() == boundary + 1);
        CHECK(index.migration_status().state == MigrationState::CatchingUp);
        CHECK(index.migration_status().pending_mutations == 1);
        index.insert(1, "last"); reference[1] = "last";
        index.insert(100, "new"); reference[100] = "new";
        CHECK(index.migration_status().pending_mutations == 3);
        check_contents(index, reference);
        replay.resume();
        CHECK(index.wait_for_migration(5s));
        const auto status = index.migration_status();
        CHECK(status.state == MigrationState::Completed);
        CHECK(applied.size() == 5);
        for (std::size_t position = 0; position < applied.size(); ++position)
            CHECK(applied[position] == boundary + position + 1);
        CHECK(status.captured_mutations == 5 && status.replayed_mutations == 5);
        CHECK(status.replay_rounds == 3); // Initial three writes needed only two batches.
        CHECK(status.pending_mutations == 0);
        CHECK(status.cutover_sequence == boundary + 5);
        CHECK(status.candidate_sequence == index.mutation_sequence());
        CHECK(index.current_choice() == target);
        check_contents(index, reference);
    }
}

void test_partial_cancellation_and_restart() {
    for (auto source : {IndexChoice::BPlusTree, IndexChoice::PGM}) {
        for (bool cancel_in_replay : {false, true}) {
            const auto target = source == IndexChoice::PGM ? IndexChoice::BPlusTree : IndexChoice::PGM;
            Pause construction, replay;
            std::atomic<bool> armed{true};
            bool build_paused = false, replay_paused = false;
            std::size_t copied = 0;
            std::uint64_t applied_sequence = 0;
            OnlineMigrationOptions options;
            options.replay_batch_size = 2;
            options.on_build_progress = [&](std::size_t count) {
                if (armed.load() && !build_paused && count > 0 && count < 600) {
                    build_paused = true;
                    copied = count;
                    construction.stop();
                }
            };
            options.on_replay_progress = [&](std::uint64_t sequence, std::size_t left) {
                if (armed.load() && !replay_paused) {
                    CHECK(left == 1);
                    replay_paused = true;
                    applied_sequence = sequence;
                    replay.stop();
                }
            };
            OnlineAdaptiveIndex index(source, options);
            std::map<int, std::string> reference;
            for (int key = 0; key < 600; ++key) {
                index.insert(key, "old"); reference[key] = "old";
            }
            std::optional<OnlineAdaptiveIndex::ReadLease> original(index.acquire_read());
            const auto boundary = index.mutation_sequence();
            CHECK(index.start_migration(target));
            construction.wait();
            CHECK(copied > 0 && copied < 600);
            index.insert(1, "first"); reference[1] = "first";
            CHECK(index.erase(2)); reference.erase(2);
            index.insert(2, "reinserted"); reference[2] = "reinserted";
            if (cancel_in_replay) {
                construction.resume();
                replay.wait();
                CHECK(applied_sequence == boundary + 1);
            }
            CHECK(index.migration_status().state == (cancel_in_replay
                ? MigrationState::CatchingUp : MigrationState::Building));
            CHECK(index.cancel_migration());
            index.insert(1, "after-cancel"); reference[1] = "after-cancel";
            CHECK(index.erase(3)); reference.erase(3);
            index.insert(900, "after-cancel-new"); reference[900] = "after-cancel-new";
            armed.store(false);
            if (cancel_in_replay) replay.resume();
            else construction.resume();
            CHECK(index.wait_for_migration(5s));
            const auto cancelled = index.migration_status();
            CHECK(cancelled.state == MigrationState::Cancelled);
            CHECK(!cancelled.cutover_committed);
            CHECK(cancelled.pending_mutations == 0);
            CHECK(cancelled.captured_mutations == 3);
            CHECK(cancelled.replayed_mutations == (cancel_in_replay ? 1U : 0U));
            CHECK(cancelled.candidate_sequence == boundary + (cancel_in_replay ? 1U : 0U));
            CHECK(cancelled.candidate_entries > 0);
            if (!cancel_in_replay) CHECK(cancelled.candidate_entries < 600);
            CHECK(index.current_choice() == source);
            check_contents(index, reference);
            CHECK(original->range(0, 1000) == contents(reference));
            original.reset();

            // No intervening migration or writes: restart must use a fresh boundary/log.
            const auto restart_boundary = index.mutation_sequence();
            CHECK(restart_boundary == boundary + 6);
            CHECK(index.start_migration(target));
            CHECK(index.wait_for_migration(5s));
            const auto restarted = index.migration_status();
            CHECK(restarted.state == MigrationState::Completed);
            CHECK(restarted.snapshot_sequence == restart_boundary);
            CHECK(restarted.candidate_sequence == restart_boundary);
            CHECK(restarted.cutover_sequence == restart_boundary);
            CHECK(restarted.captured_mutations == 0 && restarted.replayed_mutations == 0);
            CHECK(restarted.pending_mutations == 0 && restarted.maximum_backlog == 0);
            CHECK(restarted.reason.empty());
            CHECK(restarted.cutover_committed && restarted.old_index_reclaimed);
            CHECK(index.current_choice() == target);
            check_contents(index, reference);
        }
    }
}

void test_deterministic_cutover_write_order() {
    for (auto source : {IndexChoice::BPlusTree, IndexChoice::PGM}) {
        for (bool write_first : {true, false}) {
            const auto target = source == IndexChoice::PGM ? IndexChoice::BPlusTree : IndexChoice::PGM;
            Pause ready, publication, admission;
            std::atomic<bool> writer_armed{false};
            bool paused = false;
            OnlineMigrationOptions options;
            options.on_stage = [&](MigrationState state) {
                if (!paused && state == MigrationState::ReadyToCutover) {
                    paused = true;
                    ready.stop();
                }
                if (!write_first && state == MigrationState::DrainingOldReaders)
                    publication.stop();
            };
            options.on_before_insert_gate = [&] {
                if (writer_armed.load()) admission.stop();
            };
            OnlineAdaptiveIndex index(source, options);
            index.insert(1, "original");
            std::optional<OnlineAdaptiveIndex::ReadLease> old(index.acquire_read());
            const auto boundary = index.mutation_sequence();
            CHECK(index.start_migration(target));
            ready.wait();
            writer_armed.store(true);
            std::thread writer([&] { index.insert(2, "once"); });
            admission.wait(); // The actual insert call is now in flight before publication.
            CHECK(index.current_choice() == source);
            CHECK(!index.migration_status().cutover_committed);
            if (write_first) {
                admission.resume();
                writer.join(); // Writer owns/releases gate while publication is still paused.
            } else {
                ready.resume();
                publication.wait(); // Publication owns/releases gate while insert is still paused.
                CHECK(index.current_choice() == target);
                CHECK(index.migration_status().cutover_committed);
                admission.resume();
                writer.join();
            }
            CHECK(index.mutation_sequence() == boundary + 1);
            CHECK(index.find(2).value() == "once");
            CHECK(old->find(2).has_value() == write_first);
            old.reset();
            if (write_first) ready.resume();
            else publication.resume();
            CHECK(index.wait_for_migration(5s));
            const auto status = index.migration_status();
            CHECK(status.state == MigrationState::Completed);
            CHECK(status.cutover_sequence == boundary + (write_first ? 1U : 0U));
            CHECK(status.captured_mutations == (write_first ? 1U : 0U));
            CHECK(status.replayed_mutations == (write_first ? 1U : 0U));
            CHECK(status.pending_mutations == 0 && status.old_index_reclaimed);
            CHECK(index.current_choice() == target);
            check_contents(index, {{1, "original"}, {2, "once"}});
        }
    }
}

void test_compressed_replay() {
    const IndexChoice families[]{IndexChoice::BPlusTree, IndexChoice::PGM, IndexChoice::OfficialDynamicPGM};
    for (const auto source : families) for (const auto target : families) {
        if (source == target || !migration_backend_available(source) || !migration_backend_available(target)) continue;
        for (int outcome = 0; outcome < 3; ++outcome) {
            Pause building, applying;
            const auto pauses = [&](MigrationState stage) {
                if (stage == MigrationState::Building) building.stop();
            };
            int physical = 0;
            OnlineMigrationOptions options;
            options.compress_detached_replay = true;
            options.on_stage = pauses;
            options.on_before_compressed_apply = [&](int) {
                if (++physical != 2) return;
                applying.stop();
                if (outcome == 2) throw std::runtime_error("injected compressed replay failure");
            };
            OnlineAdaptiveIndex index(source, options);
            index.insert(1, "old");
            index.insert(3, "erase");
            index.insert(5, "remove and reinsert");
            const auto boundary = index.mutation_sequence();
            CHECK(index.start_migration(target));
            building.wait();
            index.insert(1, "a");
            index.insert(2, "temporary");
            index.insert(1, "b");
            CHECK(index.erase(2));
            CHECK(index.erase(3));
            CHECK(index.erase(5));
            index.insert(5, "reinserted");
            index.insert(4, "distinct");
            building.resume();
            applying.wait();
            const auto during = index.migration_status();
            CHECK(during.candidate_sequence == boundary && during.replayed_mutations == 0);
            CHECK(during.in_flight_replay_unapplied == 8 && index.current_choice() == source);
            std::thread writer([&] { index.insert(1, "newer"); index.insert(2, "newer-again"); });
            writer.join();
            CHECK(index.migration_status().pending_mutations == 2);
            if (outcome == 1) CHECK(index.cancel_migration());
            applying.resume();
            CHECK(index.wait_for_migration(5s));
            const auto first = index.migration_status();
            CHECK(first.log_current_entries == 0 && !first.retired_generation_present);
            if (outcome == 0) {
                CHECK(first.state == MigrationState::Completed && first.old_index_reclaimed);
                CHECK(first.replayed_mutations == 10 && first.physical_replay_operations == 7);
                CHECK(first.cutover_sequence == boundary + 10 && first.compressed_batches == 2);
            } else {
                CHECK(first.state == (outcome == 1 ? MigrationState::Cancelled : MigrationState::Failed));
                CHECK(index.current_choice() == source && !first.cutover_committed);
                CHECK(first.physical_replay_operations == 1 && first.candidate_sequence == boundary);
                CHECK(index.start_migration(target));
                CHECK(index.wait_for_migration(5s));
                CHECK(index.migration_status().state == MigrationState::Completed);
                CHECK(index.migration_status().physical_replay_operations == 0);
            }
            CHECK(index.current_choice() == target);
            check_contents(index, {{1,"newer"}, {2,"newer-again"}, {4,"distinct"}, {5,"reinserted"}});
        }
    }
}

void test_adaptive_scheduling() {
    const IndexChoice families[]{IndexChoice::BPlusTree, IndexChoice::PGM, IndexChoice::OfficialDynamicPGM};
    for (const auto source : families) for (const auto target : families) {
        if (source == target || !migration_backend_available(source) || !migration_backend_available(target)) continue;
        for (const bool cancel : {false, true}) {
            Pause build, paced;
            bool saw_pace = false;
            bool saw_pressure = false;
            OnlineMigrationOptions options;
            options.scheduler.emplace();
            options.maximum_pending_mutations = 512;
            options.on_stage = [&](MigrationState stage) {
                if (stage == MigrationState::Building) build.stop();
            };
            options.on_schedule = [&](const MigrationSchedulingDecision& d) {
                if (d.reason == MigrationSchedulingReason::Backlog) {
                    CHECK(d.requested_pause.count() == 0);
                    saw_pressure = true;
                }
                if (d.reason == MigrationSchedulingReason::Latency && !saw_pace) {
                    CHECK(d.requested_pause.count() > 0);
                    saw_pace = true;
                    paced.stop();
                }
            };
            OnlineAdaptiveIndex index(source, options);
            for (int key = 0; key < 1024; ++key) index.insert(key, "seed");
            auto reader = std::make_optional(index.acquire_read());
            CHECK(index.start_migration(target));
            build.wait();
            for (int i = 0; i < 64; ++i) index.observe_foreground_service(1ms);
            build.resume();
            paced.wait();
            CHECK(index.current_choice() == source && !index.migration_status().cutover_committed);
            for (int i = 0; i < 160; ++i) index.insert(1, "new");
            if (cancel) CHECK(index.cancel_migration());
            reader.reset();
            paced.resume();
            CHECK(index.wait_for_migration(5s));
            const auto state = index.migration_status();
            CHECK(state.scheduler_paced_checkpoints >= 1 && index.find(1) == "new" && index.size() == 1024);
            if (cancel) {
                CHECK(state.state == MigrationState::Cancelled && index.current_choice() == source);
            } else {
                CHECK(saw_pressure && state.state == MigrationState::Completed && state.old_index_reclaimed);
                CHECK(state.cutover_sequence == state.source_sequence && state.candidate_sequence == state.source_sequence);
            }
        }
    }
}

void test_selective_replay() {
    for (const bool repeated : {false, true}) {
        Pause build;
        OnlineMigrationOptions options;
        options.selective_detached_replay = true;
        options.on_stage = [&](MigrationState stage) { if (stage == MigrationState::Building) build.stop(); };
        OnlineAdaptiveIndex index(IndexChoice::BPlusTree, options);
        index.insert(0, "snapshot");
        CHECK(index.start_migration(IndexChoice::PGM));
        build.wait();
        for (int i = 1; i <= 32; ++i) index.insert(repeated ? 0 : i, std::to_string(i));
        build.resume();
        CHECK(index.wait_for_migration(5s));
        const auto s = index.migration_status();
        CHECK(s.state == MigrationState::Completed && s.replayed_mutations == 32 && s.cutover_sequence == 33);
        CHECK(s.selective_compressed_batches == (repeated ? 1U : 0U));
        CHECK(s.physical_replay_operations == (repeated ? 1U : 32U));
        CHECK(index.find(repeated ? 0 : 32) == "32");
    }
}

void test_scheduler_controls() {
    for (auto mode : {MigrationSchedulingMode::MeasureOnly, MigrationSchedulingMode::FixedBudget}) {
        OnlineMigrationOptions options;
        options.scheduler.emplace();
        options.scheduler->mode = mode;
        OnlineAdaptiveIndex index(IndexChoice::PGM, options);
        for (int key = 0; key < 1024; ++key) index.insert(key, "seed");
        CHECK(index.start_migration(IndexChoice::BPlusTree));
        CHECK(index.wait_for_migration(5s));
        const auto status = index.migration_status();
        CHECK(status.scheduler_checkpoints >= 8 && status.state == MigrationState::Completed);
        CHECK((status.scheduler_paced_checkpoints > 0) == (mode == MigrationSchedulingMode::FixedBudget));
        CHECK(status.cutover_sequence == 1024 && index.find(1023) == "seed");
    }
}

void test_memory_observations() {
    OnlineMigrationOptions options;
    options.observe_memory_components = true;
    OnlineAdaptiveIndex index(IndexChoice::BPlusTree, options);
    std::chrono::nanoseconds wait{0};
    ForegroundLockTimes split;
    ForegroundWaitMeasurement measurement(wait, &split);
    index.insert(1, "one");
    const auto first = index.migration_status().canonical_estimated_logical_bytes;
    CHECK(first && *first > 3);
    index.insert(1, "longer");
    CHECK(index.migration_status().canonical_estimated_logical_bytes == *first + 3);
    CHECK(index.erase(1) && index.migration_status().canonical_estimated_logical_bytes == 0);
    CHECK(wait == split.gate + split.generation);
}

void test_failed_delete_and_late_cancel_with_retired_lease() {
    Pause ready, draining;
    bool first_ready = true;
    OnlineMigrationOptions options;
    options.compress_detached_replay = true;
    options.on_stage = [&](MigrationState state) {
        if (state == MigrationState::ReadyToCutover && first_ready) {
            first_ready = false;
            ready.stop();
        }
        if (state == MigrationState::DrainingOldReaders) draining.stop();
    };
    OnlineAdaptiveIndex index(IndexChoice::BPlusTree, options);
    index.insert(1, "old");
    auto old = std::make_optional(index.acquire_read());
    CHECK(index.start_migration(IndexChoice::PGM));
    ready.wait();
    CHECK(!index.erase(2) && index.mutation_sequence() == 1);
    CHECK(index.erase(1));
    index.insert(1, "at-publication");
    ready.resume();
    draining.wait();
    const auto publication = index.migration_status();
    CHECK(publication.cutover_sequence == 3 && publication.replayed_mutations == 2);
    CHECK(publication.physical_replay_operations == 1 && !index.cancel_migration());
    CHECK(index.erase(1) && !index.find(1));
    CHECK(old->find(1) == "at-publication");
    draining.resume();
    CHECK(!index.wait_for_migration(0ms));
    old.reset();
    CHECK(index.wait_for_migration(5s));
    CHECK(index.migration_status().old_index_reclaimed && index.mutation_sequence() == 4);
}

void test_event_memory_profile() {
    Pause build;
    OnlineMigrationOptions options;
    options.event_memory_profile = true;
    options.event_memory_threshold = 1;
    options.compress_detached_replay = true;
    options.on_stage = [&](MigrationState stage) { if (stage == MigrationState::Building) build.stop(); };
    OnlineAdaptiveIndex index(IndexChoice::BPlusTree, options);
    index.insert(1, "initial");
    CHECK(index.start_migration(IndexChoice::PGM));
    build.wait();
    index.insert(1, "young");
    index.insert(1, "latest");
    build.resume();
    CHECK(index.wait_for_migration(5s));
    const auto status = index.migration_status();
    CHECK(status.state == MigrationState::Completed && index.find(1) == "latest" && status.event_memory);
    const auto& memory = *status.event_memory;
    const auto peak = [&](auto component) { return memory.peaks[static_cast<std::size_t>(component)]; };
    CHECK(peak(MigrationMemoryComponent::Snapshot) > 0 && peak(MigrationMemoryComponent::Candidate) > 0);
    CHECK(peak(MigrationMemoryComponent::Pending) == peak(MigrationMemoryComponent::Detached));
    CHECK(peak(MigrationMemoryComponent::Compression) > 0 && peak(MigrationMemoryComponent::Retired) > 0);
    CHECK(memory.incremental() == 0 && memory.terminal_release > 0);
    CHECK(memory.simultaneous_peak == std::accumulate(memory.at_combined_peak.begin(), memory.at_combined_peak.end(), std::size_t{0}));
}

int main() {
    test_event_memory_profile();
    test_failed_delete_and_late_cancel_with_retired_lease();
    test_memory_observations();
    test_scheduler_controls();
    test_selective_replay();
    test_adaptive_scheduling();
    test_compressed_replay();
    test_bidirectional_replay();
    test_snapshot_preserves_unscanned_values();
    test_ready_boundary_writes();
    test_cancellation_at_each_stage();
    test_backlog_and_worker_failure();
    test_old_reader_lifetime();
    test_cancellable_pgm_construction();
    test_concurrent_clients();
    test_histories_overlapping_cutover();
    test_deadline_and_invalid_options();
    test_mutations_during_candidate_construction();
    test_mutations_during_detached_replay();
    test_partial_cancellation_and_restart();
    test_deterministic_cutover_write_order();
}
