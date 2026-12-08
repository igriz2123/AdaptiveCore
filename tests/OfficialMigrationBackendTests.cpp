#include "TestCheck.h"
#include "../src/migration/MigrationBackend.h"
#include "../src/migration/OnlineAdaptiveIndex.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <iostream>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace std::chrono_literals;

namespace {
constexpr int low = std::numeric_limits<int>::min();
constexpr int high = std::numeric_limits<int>::max();
using Reference = std::map<int, std::string>;

void test_identity_and_availability() {
    static_assert(static_cast<int>(IndexChoice::Hash) == 0);
    static_assert(static_cast<int>(IndexChoice::BPlusTree) == 1);
    static_assert(static_cast<int>(IndexChoice::PGM) == 2);
    CHECK(std::string(to_string(IndexChoice::Hash)) == "Hash");
    CHECK(std::string(to_string(IndexChoice::BPlusTree)) == "BPlusTree");
    CHECK(std::string(to_string(IndexChoice::PGM)) == "PGM");
    CHECK(std::string(to_string(IndexChoice::OfficialDynamicPGM)) == "OfficialDynamicPGM");
#ifdef ADAPTIVECORE_ENABLE_OFFICIAL_PGM
    const auto& backend = migration_backend_for(IndexChoice::OfficialDynamicPGM);
    CHECK(backend.choice() == IndexChoice::OfficialDynamicPGM);
    auto index = backend.create_empty({4, 32});
    CHECK(index->size() == 0 && !index->find(low));
    const std::vector<Index::Entry> snapshot{{low, "min"}, {0, ""}, {high, "max"}};
    std::size_t progress = 0;
    CHECK(backend.load_sorted_snapshot(*index, snapshot, [] { return false; },
        [&](std::size_t count) { CHECK(count == ++progress); }));
    CHECK(progress == 3 && index->range(low, high) == snapshot);
    CHECK(index->size() == 3);
    index->insert(0, "overwrite");
    CHECK(index->size() == 3);
    CHECK(index->erase(0) && index->size() == 2);
    CHECK(!index->erase(0) && index->size() == 2);
    index->insert(0, "reinsert");
    CHECK(index->size() == 3);
    CHECK(backend.prepare_for_reads(*index, [] { return false; }));
    CHECK(!backend.prepare_for_reads(*index, [] { return true; }));
    CHECK(!backend.model_stats(*index).model_bytes);
    CHECK(!backend.model_stats(*index).model_rebuild_count);
#else
    const auto expect_unavailable = [](const auto& action) {
        bool rejected = false;
        try { action(); }
        catch (const std::invalid_argument& error) {
            const std::string message(error.what());
            rejected = message.find("OfficialDynamicPGM backend unavailable") != std::string::npos &&
                       message.find("ADAPTIVECORE_ENABLE_OFFICIAL_PGM") != std::string::npos;
        }
        CHECK(rejected);
    };
    expect_unavailable([] { (void)migration_backend_for(IndexChoice::OfficialDynamicPGM); });
    expect_unavailable([] { OnlineAdaptiveIndex index(IndexChoice::OfficialDynamicPGM); });
    OnlineAdaptiveIndex existing;
    existing.insert(1, "source");
    const auto before = existing.mutation_sequence();
    expect_unavailable([&] { (void)existing.start_migration(IndexChoice::OfficialDynamicPGM); });
    CHECK(existing.migration_status().state == MigrationState::Idle);
    CHECK(existing.current_choice() == IndexChoice::BPlusTree);
    CHECK(existing.mutation_sequence() == before && existing.find(1).value() == "source");
#endif
}

#ifdef ADAPTIVECORE_ENABLE_OFFICIAL_PGM
struct Pause {
    std::mutex mutex;
    std::condition_variable changed;
    bool reached = false, released = false;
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

const std::vector<std::pair<IndexChoice, IndexChoice>> directions{
    {IndexChoice::BPlusTree, IndexChoice::PGM},
    {IndexChoice::PGM, IndexChoice::BPlusTree},
    {IndexChoice::BPlusTree, IndexChoice::OfficialDynamicPGM},
    {IndexChoice::OfficialDynamicPGM, IndexChoice::BPlusTree},
    {IndexChoice::PGM, IndexChoice::OfficialDynamicPGM},
    {IndexChoice::OfficialDynamicPGM, IndexChoice::PGM}
};

std::vector<Index::Entry> entries(const Reference& reference) {
    return {reference.begin(), reference.end()};
}
void put(OnlineAdaptiveIndex& index, Reference& reference, int key, const std::string& value) {
    index.insert(key, value);
    reference[key] = value;
}
void erase(OnlineAdaptiveIndex& index, Reference& reference, int key) {
    const bool expected = reference.erase(key) != 0;
    CHECK(index.erase(key) == expected);
    CHECK(!index.find(key));
}
void populate(OnlineAdaptiveIndex& index, Reference& reference) {
    // 642 entries cross the official adapter's existing 585-entry buffer limit.
    put(index, reference, low, "minimum");
    for (int key = 0; key < 640; ++key) put(index, reference, key, "value-" + std::to_string(key));
    put(index, reference, high, "maximum");
}
void check_contents(const OnlineAdaptiveIndex& index, const Reference& reference) {
    CHECK(index.size() == reference.size());
    CHECK(index.range(low, high) == entries(reference));
    CHECK(index.range(high, low).empty());
    for (const auto& [key, value] : reference) CHECK(index.find(key).value() == value);
    CHECK(!index.find(-999));
    std::vector<Index::Entry> slice;
    for (auto it = reference.lower_bound(7); it != reference.end() && it->first <= 12; ++it)
        slice.push_back(*it);
    CHECK(index.range(7, 12) == slice);
}
void complete(OnlineAdaptiveIndex& index, IndexChoice target) {
    CHECK(index.wait_for_migration(5s));
    const auto status = index.migration_status();
    CHECK(status.state == MigrationState::Completed);
    CHECK(status.cutover_committed && status.old_index_reclaimed);
    CHECK(!status.retired_generation_present);
    CHECK(status.pending_mutations == 0 && status.log_current_entries == 0);
    CHECK(status.in_flight_replay_entries == 0 && status.preserved_value_entries == 0);
    CHECK(index.current_choice() == target);
}

void test_all_six_replay_readiness_and_leases() {
    for (const auto [source, target] : directions) {
        Pause build, replay, ready, drain;
        bool build_paused = false, replay_paused = false, ready_paused = false;
        std::vector<std::uint64_t> applied;
        std::size_t build_progress = 0;
        OnlineMigrationOptions options;
        options.replay_batch_size = 2;
        options.on_build_progress = [&](std::size_t count) {
            if (!build_paused && count > 0 && count < 642) {
                build_paused = true;
                build_progress = count;
                build.stop();
            }
        };
        options.on_replay_progress = [&](std::uint64_t sequence, std::size_t left) {
            applied.push_back(sequence);
            if (!replay_paused) { replay_paused = true; CHECK(left == 1); replay.stop(); }
        };
        options.on_stage = [&](MigrationState state) {
            if (!ready_paused && state == MigrationState::ReadyToCutover) {
                ready_paused = true; ready.stop();
            }
            if (state == MigrationState::DrainingOldReaders) drain.stop();
        };
        OnlineAdaptiveIndex index(source, options);
        Reference reference;
        populate(index, reference);
        check_contents(index, reference);
        std::optional<OnlineAdaptiveIndex::ReadLease> old(index.acquire_read());
        const auto boundary = index.mutation_sequence();
        CHECK(index.start_migration(target));
        build.wait();
        CHECK(build_progress == (target == IndexChoice::PGM ? 256U : 1U));
        CHECK(index.migration_status().state == MigrationState::Building);
        CHECK(index.migration_status().snapshot_entries == 642);
        CHECK(index.current_choice() == source);
        put(index, reference, 9000, "new");
        put(index, reference, 7, "update-a");
        put(index, reference, 7, "update-b");
        erase(index, reference, 8);
        put(index, reference, 8, "reinsert");
        erase(index, reference, 9);
        erase(index, reference, -999);
        CHECK(index.mutation_sequence() == boundary + 6);
        check_contents(index, reference);
        build.resume();

        replay.wait();
        const auto detached = index.migration_status();
        CHECK(detached.state == MigrationState::CatchingUp && !detached.cutover_committed);
        CHECK(detached.candidate_sequence == boundary + 1);
        CHECK(detached.sequence_lag == 5 && detached.pending_mutations == 4);
        CHECK(detached.in_flight_replay_unapplied == 1);
        put(index, reference, 9001, "during detached replay");
        put(index, reference, 7, "update-c");
        erase(index, reference, 10);
        check_contents(index, reference);
        replay.resume();

        ready.wait();
        const auto prepared = index.migration_status();
        CHECK(prepared.state == MigrationState::ReadyToCutover);
        CHECK(prepared.sequence_lag == 0 && prepared.pending_mutations == 0);
        CHECK(prepared.candidate_sequence == boundary + 9);
        CHECK(prepared.replayed_mutations == 9 && prepared.replay_rounds == 5);
        CHECK(!prepared.cutover_committed && index.current_choice() == source);
        if (target == IndexChoice::PGM) {
            CHECK(prepared.candidate_pgm_model_rebuild_count.value() == 2);
            CHECK(prepared.candidate_pgm_model_bytes.value() > 0);
        } else {
            CHECK(!prepared.candidate_pgm_model_rebuild_count);
            CHECK(!prepared.candidate_pgm_model_bytes);
        }
        // Writes after the first Ready observation must cause another replay /
        // preparation round; the publication gate may not admit stale parity.
        put(index, reference, low, "latest-minimum");
        put(index, reference, high, std::string("max\0value", 9));
        const auto old_expected = entries(reference);
        ready.resume();

        drain.wait();
        const auto published = index.migration_status();
        CHECK(published.cutover_committed && published.retired_generation_present);
        CHECK(!published.old_index_reclaimed && index.current_choice() == target);
        CHECK(published.cutover_sequence == boundary + 11);
        CHECK(published.candidate_entries == reference.size());
        CHECK(!index.cancel_migration()); // Publication is irreversible.
        put(index, reference, 9002, "after publication");
        put(index, reference, 7, "new-generation-only");
        erase(index, reference, 9000);
        CHECK(old->range(low, high) == old_expected);
        CHECK(old->find(7).value() == "update-c");
        CHECK(!old->find(9002));
        check_contents(index, reference);
        old.reset();
        drain.resume();
        complete(index, target);
        const auto status = index.migration_status();
        CHECK(status.snapshot_sequence == boundary);
        CHECK(status.captured_mutations == 11 && status.replayed_mutations == 11);
        CHECK(status.candidate_sequence == boundary + 11 && status.cutover_sequence == boundary + 11);
        CHECK(index.mutation_sequence() == boundary + 14);
        CHECK(applied.size() == 11);
        for (std::size_t i = 0; i < applied.size(); ++i) CHECK(applied[i] == boundary + i + 1);
        if (target == IndexChoice::PGM) CHECK(status.candidate_pgm_model_rebuild_count.value() == 3);
        check_contents(index, reference);
        std::cout << "PASS direction " << to_string(source) << " -> " << to_string(target) << '\n';
    }
}

void test_cancellation_and_restart_all_six() {
    for (const auto [source, target] : directions) {
        for (const bool during_replay : {false, true}) {
            Pause build, replay;
            std::atomic<bool> armed{true};
            bool build_paused = false, replay_paused = false;
            OnlineMigrationOptions options;
            options.replay_batch_size = 2;
            options.on_build_progress = [&](std::size_t count) {
                if (armed.load() && !build_paused && count > 0 && count < 642) {
                    build_paused = true; build.stop();
                }
            };
            options.on_replay_progress = [&](std::uint64_t, std::size_t left) {
                if (armed.load() && !replay_paused) {
                    replay_paused = true; CHECK(left == 1); replay.stop();
                }
            };
            OnlineAdaptiveIndex index(source, options);
            Reference reference;
            populate(index, reference);
            CHECK(index.start_migration(target));
            build.wait();
            put(index, reference, 9000, "new before cancellation");
            put(index, reference, 7, "before cancellation");
            erase(index, reference, 8);
            put(index, reference, 8, "reinserted");
            if (during_replay) {
                build.resume();
                replay.wait();
                CHECK(index.migration_status().candidate_sequence > index.migration_status().snapshot_sequence);
                CHECK(index.migration_status().in_flight_replay_unapplied == 1);
            }
            CHECK(index.cancel_migration());
            CHECK(!index.migration_status().cutover_committed && index.current_choice() == source);
            put(index, reference, 9001, "after cancellation request");
            put(index, reference, 7, "after cancellation request");
            erase(index, reference, 10);
            erase(index, reference, -999);
            check_contents(index, reference);
            if (during_replay) replay.resume(); else build.resume();
            CHECK(index.wait_for_migration(5s));
            const auto cancelled = index.migration_status();
            CHECK(cancelled.state == MigrationState::Cancelled && !cancelled.cutover_committed);
            CHECK(cancelled.candidate_entries > 0);
            CHECK(cancelled.pending_mutations == 0 && cancelled.log_current_entries == 0);
            CHECK(cancelled.preserved_value_entries == 0 && cancelled.in_flight_replay_entries == 0);
            CHECK(!cancelled.retired_generation_present && index.current_choice() == source);
            check_contents(index, reference);
            armed.store(false);
            CHECK(index.start_migration(target));
            complete(index, target);
            CHECK(index.migration_status().captured_mutations == 0);
            CHECK(index.migration_status().replayed_mutations == 0);
            check_contents(index, reference);
        }
    }
}

void test_failed_candidates_preserve_source() {
    for (const auto [source, target] : directions) {
        if (source != IndexChoice::OfficialDynamicPGM && target != IndexChoice::OfficialDynamicPGM) continue;
        Pause build;
        std::atomic<bool> fail{true};
        OnlineMigrationOptions options;
        options.on_build_progress = [&](std::size_t count) {
            if (fail.load() && count > 0 && count < 642) {
                build.stop();
                throw std::runtime_error("injected official-edge construction failure");
            }
        };
        OnlineAdaptiveIndex index(source, options);
        Reference reference;
        populate(index, reference);
        CHECK(index.start_migration(target));
        build.wait();
        put(index, reference, 7, "survives failed candidate");
        erase(index, reference, 8);
        build.resume();
        CHECK(index.wait_for_migration(5s));
        const auto failed = index.migration_status();
        CHECK(failed.state == MigrationState::Failed && !failed.cutover_committed);
        CHECK(failed.reason == "injected official-edge construction failure");
        CHECK(failed.pending_mutations == 0 && failed.log_current_entries == 0);
        CHECK(index.current_choice() == source);
        check_contents(index, reference);
        fail.store(false);
        CHECK(index.start_migration(target));
        complete(index, target);
        check_contents(index, reference);
    }
}

void test_empty_and_small_all_six() {
    for (const auto [source, target] : directions) {
        for (bool initially_empty : {true, false}) {
            Pause ready;
            bool paused = false;
            OnlineMigrationOptions options;
            options.on_stage = [&](MigrationState state) {
                if (!paused && state == MigrationState::ReadyToCutover) { paused = true; ready.stop(); }
            };
            OnlineAdaptiveIndex index(source, options);
            Reference reference;
            if (!initially_empty) {
                put(index, reference, low, "min");
                put(index, reference, 0, "");
                put(index, reference, high, "max");
            }
            CHECK(index.start_migration(target));
            ready.wait();
            CHECK(index.migration_status().snapshot_entries == reference.size());
            CHECK(index.migration_status().sequence_lag == 0 && !index.migration_status().cutover_committed);
            check_contents(index, reference);
            put(index, reference, low, "a");
            put(index, reference, low, std::string("b\0c", 3));
            put(index, reference, high, "");
            erase(index, reference, 0);
            erase(index, reference, -999);
            ready.resume();
            complete(index, target);
            check_contents(index, reference);
        }
    }
}

void test_concurrent_clients_on_official_edges() {
    for (const auto [source, target] : directions) {
        if (source != IndexChoice::OfficialDynamicPGM && target != IndexChoice::OfficialDynamicPGM) continue;
        Pause build;
        bool paused = false;
        OnlineMigrationOptions options;
        options.on_build_progress = [&](std::size_t count) {
            if (!paused && count > 0 && count < 642) { paused = true; build.stop(); }
        };
        OnlineAdaptiveIndex index(source, options);
        Reference reference;
        populate(index, reference);
        CHECK(index.start_migration(target));
        build.wait();
        const auto client = [&](int id) {
            for (int offset = 0; offset < 16; ++offset) {
                const int key = id * 32 + offset;
                const int added = 10000 + key;
                const auto value = "client-" + std::to_string(id) + "-" + std::to_string(offset);
                index.insert(key, value);
                index.insert(added, value);
                CHECK(index.find(key).value() == value);
                CHECK(index.range(added, added) == std::vector<Index::Entry>({{added, value}}));
                CHECK(index.erase(200 + key));
                CHECK(!index.erase(-999));
            }
        };
        std::thread first(client, 0), second(client, 1);
        first.join(); second.join();
        for (int id = 0; id < 2; ++id) {
            for (int offset = 0; offset < 16; ++offset) {
                const int key = id * 32 + offset;
                const auto value = "client-" + std::to_string(id) + "-" + std::to_string(offset);
                reference[key] = value; reference[10000 + key] = value;
                reference.erase(200 + key);
            }
        }
        CHECK(!index.migration_status().cutover_committed);
        check_contents(index, reference);
        build.resume();
        complete(index, target);
        CHECK(index.migration_status().captured_mutations == 96);
        CHECK(index.migration_status().replayed_mutations == 96);
        check_contents(index, reference);
    }
}
#endif
} // namespace

int main() {
    test_identity_and_availability();
#ifdef ADAPTIVECORE_ENABLE_OFFICIAL_PGM
    test_all_six_replay_readiness_and_leases();
    test_cancellation_and_restart_all_six();
    test_failed_candidates_preserve_source();
    test_empty_and_small_all_six();
    test_concurrent_clients_on_official_edges();
#endif
}
