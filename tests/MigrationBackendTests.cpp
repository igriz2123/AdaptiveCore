#include "TestCheck.h"
#include "../src/migration/MigrationBackend.h"
#include "../src/migration/OnlineAdaptiveIndex.h"
#include "../src/index/BPlusTree.h"
#include "../src/index/PGMIndex.h"

#include <chrono>
#include <condition_variable>
#include <limits>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

using namespace std::chrono_literals;

namespace {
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

using Reference = std::map<int, std::string>;
constexpr std::size_t population = 320;

void populate(OnlineAdaptiveIndex& index, Reference& reference) {
    for (int key = 0; key < static_cast<int>(population); ++key) {
        index.insert(key, "initial");
        reference[key] = "initial";
    }
}
void check_contents(const OnlineAdaptiveIndex& index, const Reference& reference) {
    const std::vector<Index::Entry> expected(reference.begin(), reference.end());
    CHECK(index.size() == reference.size());
    CHECK(index.range(std::numeric_limits<int>::min(), std::numeric_limits<int>::max()) == expected);
    for (const auto& [key, value] : reference) CHECK(index.find(key).value() == value);
    CHECK(!index.find(999));
}
void complete(OnlineAdaptiveIndex& index, IndexChoice target) {
    CHECK(index.wait_for_migration(5s));
    const auto status = index.migration_status();
    CHECK(status.state == MigrationState::Completed);
    CHECK(status.cutover_committed && status.old_index_reclaimed);
    CHECK(status.pending_mutations == 0 && status.log_current_entries == 0);
    CHECK(!status.retired_generation_present);
    CHECK(index.current_choice() == target);
}

void test_bidirectional_replay_and_readiness() {
    for (auto source : {IndexChoice::BPlusTree, IndexChoice::PGM}) {
        const auto target = source == IndexChoice::PGM ? IndexChoice::BPlusTree : IndexChoice::PGM;
        Pause build, parity, ready;
        bool build_paused = false;
        std::size_t constructed = 0;
        std::vector<std::uint64_t> applied;
        OnlineMigrationOptions options;
        options.replay_batch_size = 4;
        options.on_build_progress = [&](std::size_t count) {
            if (!build_paused && count > 0 && count < population) {
                build_paused = true;
                constructed = count;
                build.stop();
            }
        };
        options.on_replay_progress = [&](std::uint64_t sequence, std::size_t remaining) {
            applied.push_back(sequence);
            if (remaining == 0) parity.stop();
        };
        options.on_stage = [&](MigrationState state) {
            if (state == MigrationState::ReadyToCutover) ready.stop();
        };
        OnlineAdaptiveIndex index(source, options);
        Reference reference;
        populate(index, reference);
        const auto boundary = index.mutation_sequence();
        CHECK(index.start_migration(target));
        build.wait();
        CHECK(constructed == (target == IndexChoice::PGM ? 256U : 1U));
        CHECK(index.migration_status().state == MigrationState::Building);
        CHECK(index.current_choice() == source);
        index.insert(900, "new"); reference[900] = "new";
        index.insert(7, "updated"); reference[7] = "updated";
        CHECK(index.erase(8)); reference.erase(8);
        CHECK(!index.erase(999));
        index.insert(8, "reinserted"); reference[8] = "reinserted";
        CHECK(index.mutation_sequence() == boundary + 4);
        check_contents(index, reference);
        build.resume();

        // Last replay hook is before backend preparation, not merely before the
        // publication gate. A dirty PGM candidate has parity but is not Ready.
        parity.wait();
        const auto caught_up = index.migration_status();
        CHECK(caught_up.state == MigrationState::CatchingUp);
        CHECK(caught_up.sequence_lag == 0 && caught_up.pending_mutations == 0);
        CHECK(caught_up.candidate_sequence == boundary + 4);
        CHECK(!caught_up.cutover_committed && index.current_choice() == source);
        CHECK(!caught_up.candidate_pgm_model_rebuild_count);
        CHECK(caught_up.model_prepare_time.count() == 0);
        CHECK(applied.size() == 4);
        for (std::size_t i = 0; i < applied.size(); ++i) CHECK(applied[i] == boundary + i + 1);
        parity.resume();

        ready.wait();
        const auto prepared = index.migration_status();
        CHECK(prepared.state == MigrationState::ReadyToCutover);
        CHECK(prepared.sequence_lag == 0 && !prepared.cutover_committed);
        if (target == IndexChoice::PGM) {
            CHECK(prepared.candidate_pgm_model_rebuild_count.value() == 2);
            CHECK(prepared.candidate_pgm_model_bytes.value() > 0);
        } else {
            CHECK(!prepared.candidate_pgm_model_rebuild_count);
            CHECK(!prepared.candidate_pgm_model_bytes);
        }
        ready.resume();
        complete(index, target);
        const auto status = index.migration_status();
        CHECK(status.snapshot_sequence == boundary);
        CHECK(status.captured_mutations == 4 && status.replayed_mutations == 4);
        CHECK(status.replay_rounds == 1);
        CHECK(status.candidate_sequence == boundary + 4);
        CHECK(status.cutover_sequence == index.mutation_sequence());
        CHECK(status.candidate_entries == reference.size());
        check_contents(index, reference);
    }
}

void test_cancellation_and_restart_both_directions() {
    for (auto source : {IndexChoice::BPlusTree, IndexChoice::PGM}) {
        const auto target = source == IndexChoice::PGM ? IndexChoice::BPlusTree : IndexChoice::PGM;
        Pause build;
        bool paused = false;
        OnlineMigrationOptions options;
        options.on_build_progress = [&](std::size_t count) {
            if (!paused && count > 0 && count < population) { paused = true; build.stop(); }
        };
        OnlineAdaptiveIndex index(source, options);
        Reference reference;
        populate(index, reference);
        CHECK(index.start_migration(target));
        build.wait();
        CHECK(index.migration_status().state == MigrationState::Building);
        index.insert(7, "before-cancel"); reference[7] = "before-cancel";
        CHECK(index.erase(8)); reference.erase(8);
        CHECK(index.cancel_migration());
        CHECK(index.current_choice() == source);
        index.insert(900, "after-cancel"); reference[900] = "after-cancel";
        CHECK(!index.erase(999));
        check_contents(index, reference);
        build.resume();
        CHECK(index.wait_for_migration(5s));
        const auto cancelled = index.migration_status();
        CHECK(cancelled.state == MigrationState::Cancelled && !cancelled.cutover_committed);
        CHECK(cancelled.candidate_entries > 0 && cancelled.candidate_entries < population);
        CHECK(cancelled.pending_mutations == 0 && cancelled.log_current_entries == 0);
        CHECK(cancelled.preserved_value_entries == 0 && !cancelled.retired_generation_present);
        CHECK(index.current_choice() == source);
        check_contents(index, reference);
        CHECK(index.start_migration(target));
        complete(index, target);
        CHECK(index.migration_status().captured_mutations == 0);
        check_contents(index, reference);
    }
}

void test_factory_configuration_and_rejection() {
    const MigrationBackendConfig config{3, 5};
    const auto& tree_strategy = migration_backend_for(IndexChoice::BPlusTree);
    const auto& pgm_strategy = migration_backend_for(IndexChoice::PGM);
    CHECK(tree_strategy.choice() == IndexChoice::BPlusTree);
    CHECK(pgm_strategy.choice() == IndexChoice::PGM);
    auto tree = tree_strategy.create_empty(config);
    auto pgm = pgm_strategy.create_empty(config);
    const auto* concrete_tree = dynamic_cast<const BPlusTree*>(tree.get());
    const auto* concrete_pgm = dynamic_cast<const PGMIndex*>(pgm.get());
    CHECK(concrete_tree && concrete_tree->max_keys_per_node() == 3);
    CHECK(concrete_pgm && concrete_pgm->error_bound() == 5);
    for (auto unsupported : {IndexChoice::Hash, static_cast<IndexChoice>(999)}) {
        CHECK(!migration_backend_available(unsupported));
        bool rejected = false;
        try { (void)migration_backend_for(unsupported); }
        catch (const std::invalid_argument& error) {
            rejected = std::string(error.what()) == "Unsupported online migration backend identity";
        }
        CHECK(rejected);
        OnlineAdaptiveIndex index;
        rejected = false;
        try { (void)index.start_migration(unsupported); }
        catch (const std::invalid_argument&) { rejected = true; }
        CHECK(rejected);
        CHECK(index.migration_status().state == MigrationState::Idle);
    }
}
} // namespace

int main() {
    test_bidirectional_replay_and_readiness();
    test_cancellation_and_restart_both_directions();
    test_factory_configuration_and_rejection();
}
