#include "TestCheck.h"
#include "../src/adaptive/OnlineMigrationController.h"
#include "../src/index/HashIndex.h"
#include "../src/storage/StorageEngine.h"

#include <array>
#include <chrono>
#include <condition_variable>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace std::chrono_literals;

namespace {
// The worker pauses outside index locks after a real snapshot batch. No sleeps
// or assumptions about relative foreground/worker speed establish overlap.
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

// A test-only implementation verifies transfer and virtual destruction without
// requiring StorageEngine to reveal its implementation or ownership internals.
class DestructionProbe final : public Index {
public:
    explicit DestructionProbe(int& destructions) : destructions_(destructions) {}
    ~DestructionProbe() override { ++destructions_; }
    void insert(int key, const std::string& value) override { data_.insert(key, value); }
    std::optional<std::string> find(int key) const override { return data_.find(key); }
    bool erase(int key) override { return data_.erase(key); }
    std::vector<Entry> range(int lower, int upper) const override {
        return data_.range(lower, upper);
    }
    std::size_t size() const override { return data_.size(); }
private:
    int& destructions_;
    HashIndex data_;
};

void check_point_contract(StorageEngine& storage) {
    CHECK(!storage.get(1));
    CHECK(!storage.remove(1));
    std::string original("a\0b", 3);
    storage.put(1, original);
    original[0] = 'z';
    CHECK(storage.get(1).value() == std::string("a\0b", 3));
    auto returned = storage.get(1).value();
    returned[0] = 'x';
    CHECK(storage.get(1).value() == std::string("a\0b", 3));
    storage.put(1, "");
    CHECK(storage.get(1).has_value());
    CHECK(storage.get(1).value().empty());
    CHECK(storage.remove(1));
    CHECK(!storage.remove(1));
    CHECK(!storage.get(1));
}

void test_default_injection_and_ownership() {
    StorageEngine default_storage;
    check_point_contract(default_storage);

    int destructions = 0;
    {
        auto supplied = std::make_unique<DestructionProbe>(destructions);
        supplied->insert(4, "pre-existing value");
        StorageEngine injected(std::move(supplied));
        CHECK(!supplied);
        CHECK(destructions == 0);
        CHECK(injected.get(4).value() == "pre-existing value");
        check_point_contract(injected);
        CHECK(injected.get(4).value() == "pre-existing value");
        CHECK(destructions == 0);
    }
    CHECK(destructions == 1);

    bool rejected = false;
    try { StorageEngine invalid(std::unique_ptr<Index>{}); }
    catch (const std::invalid_argument&) { rejected = true; }
    CHECK(rejected);
}

void put(StorageEngine& storage, std::map<int, std::string>& reference,
         int key, const std::string& value) {
    storage.put(key, value);
    reference[key] = value;
}

void remove(StorageEngine& storage, std::map<int, std::string>& reference, int key) {
    const bool expected = reference.erase(key) != 0;
    CHECK(storage.remove(key) == expected);
    CHECK(!storage.get(key));
}

void populate(StorageEngine& storage, std::map<int, std::string>& reference) {
    for (int key = 1; key <= 16; ++key)
        put(storage, reference, key, "value-" + std::to_string(key));
}

void check_contents(const StorageEngine& storage, const OnlineAdaptiveIndex& index,
                    const std::map<int, std::string>& reference) {
    // Every key used by these small scenarios lies within this universe. Reads
    // go through StorageEngine; cardinality/full-keyset checks rule out extras.
    std::map<int, std::string> observed;
    for (int key = -2; key <= 64; ++key) {
        const auto value = storage.get(key);
        if (value) observed.emplace(key, *value);
    }
    CHECK(observed == reference);
    CHECK(!storage.get(std::numeric_limits<int>::min()));
    CHECK(!storage.get(std::numeric_limits<int>::max()));
    CHECK(index.size() == reference.size());
    const std::vector<Index::Entry> expected(reference.begin(), reference.end());
    CHECK(index.range(std::numeric_limits<int>::min(),
                      std::numeric_limits<int>::max()) == expected);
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

void test_bidirectional_storage_migration() {
    std::array<Pause, 2> snapshots;
    std::size_t migration_number = 0; // Accessed only by successive worker threads.
    OnlineMigrationOptions options;
    options.snapshot_batch_size = 2;
    options.replay_batch_size = 2;
    options.on_snapshot_batch = [&](std::size_t count) {
        if (count == 2) {
            CHECK(migration_number < snapshots.size());
            snapshots[migration_number++].stop();
        }
    };
    auto supplied = std::make_unique<OnlineAdaptiveIndex>(IndexChoice::BPlusTree, options);
    auto& online = *supplied; // Non-owning; valid only while storage owns supplied.
    StorageEngine storage(std::move(supplied));
    std::map<int, std::string> reference;
    populate(storage, reference);
    check_contents(storage, online, reference);
    put(storage, reference, 3, "updated before migration");
    remove(storage, reference, 4);
    remove(storage, reference, 60);
    check_contents(storage, online, reference);

    for (std::size_t direction = 0; direction < snapshots.size(); ++direction) {
        const auto source = direction == 0 ? IndexChoice::BPlusTree : IndexChoice::PGM;
        const auto target = direction == 0 ? IndexChoice::PGM : IndexChoice::BPlusTree;
        CHECK(online.start_migration(target));
        snapshots[direction].wait();
        CHECK(online.migration_status().state == MigrationState::Snapshotting);
        CHECK(online.current_choice() == source);
        CHECK(!online.migration_status().cutover_committed);
        const auto sequence = online.mutation_sequence();

        put(storage, reference, 30 + static_cast<int>(direction), "new during migration");
        put(storage, reference, 3, "updated during " + std::to_string(direction));
        remove(storage, reference, 5 + static_cast<int>(direction));
        remove(storage, reference, 60);
        put(storage, reference, 8, "");
        remove(storage, reference, 9);
        put(storage, reference, 9, std::string("r\0v", 3));
        CHECK(online.mutation_sequence() == sequence + 6);
        check_contents(storage, online, reference);

        snapshots[direction].resume();
        complete(online, target);
        CHECK(online.migration_status().captured_mutations == 6);
        CHECK(online.migration_status().replayed_mutations == 6);
        check_contents(storage, online, reference);
    }
}

void test_storage_cancellation_and_restart() {
    Pause snapshot;
    bool first = true; // Worker-only; restart joins the previous worker.
    OnlineMigrationOptions options;
    options.snapshot_batch_size = 2;
    options.on_snapshot_batch = [&](std::size_t count) {
        if (first && count == 2) { first = false; snapshot.stop(); }
    };
    auto supplied = std::make_unique<OnlineAdaptiveIndex>(IndexChoice::BPlusTree, options);
    auto& online = *supplied;
    StorageEngine storage(std::move(supplied));
    std::map<int, std::string> reference;
    populate(storage, reference);
    CHECK(online.start_migration(IndexChoice::PGM));
    snapshot.wait();
    put(storage, reference, 3, "before cancellation");
    put(storage, reference, 40, "new before cancellation");
    remove(storage, reference, 4);
    CHECK(online.cancel_migration());
    CHECK(!online.migration_status().cutover_committed);
    CHECK(online.current_choice() == IndexChoice::BPlusTree);
    put(storage, reference, 3, "after cancellation request");
    remove(storage, reference, 40);
    remove(storage, reference, 60);
    check_contents(storage, online, reference);
    snapshot.resume();
    CHECK(online.wait_for_migration(5s));
    const auto status = online.migration_status();
    CHECK(status.state == MigrationState::Cancelled);
    CHECK(!status.cutover_committed);
    CHECK(status.pending_mutations == 0 && status.log_current_entries == 0);
    CHECK(status.preserved_value_entries == 0);
    CHECK(!status.retired_generation_present);
    CHECK(online.current_choice() == IndexChoice::BPlusTree);
    check_contents(storage, online, reference);
    CHECK(online.start_migration(IndexChoice::PGM));
    complete(online, IndexChoice::PGM);
    CHECK(online.migration_status().captured_mutations == 0);
    check_contents(storage, online, reference);
}

void test_application_observes_storage_operations() {
    auto supplied = std::make_unique<OnlineAdaptiveIndex>(IndexChoice::BPlusTree);
    auto& online = *supplied;
    StorageEngine storage(std::move(supplied));
    OnlineMigrationController controller(online); // Destroyed before storage.
    std::map<int, std::string> reference;
    populate(storage, reference); // Setup and verification are deliberately unobserved.

    for (int operation = 0; operation < 128; ++operation) {
        CHECK(storage.get(1 + operation % 16).has_value());
        controller.observe(OperationType::PointLookup);
    }
    CHECK(controller.decision_events().size() == 2);
    CHECK(controller.decision_events().back().action == OnlineMigrationAction::StartMigration);
    complete(online, IndexChoice::PGM);
    check_contents(storage, online, reference);

    for (int operation = 0; operation < 128; ++operation) {
        put(storage, reference, 7, "controller-write-" + std::to_string(operation));
        controller.observe(OperationType::Insert);
    }
    CHECK(controller.decision_events().size() == 4);
    CHECK(controller.decision_events().back().action == OnlineMigrationAction::StartMigration);
    complete(online, IndexChoice::BPlusTree);
    check_contents(storage, online, reference);
}
} // namespace

int main() {
    test_default_injection_and_ownership();
    test_bidirectional_storage_migration();
    test_storage_cancellation_and_restart();
    test_application_observes_storage_operations();
}
