#include "TestCheck.h"
#include "../src/adaptive/OnlineMigrationController.h"
#include "../src/migration/MigrationBackend.h"

#include <atomic>
#include <condition_variable>
#include <stdexcept>
#include <thread>

using namespace std::chrono_literals;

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

OnlineControllerOptions immediate() {
    OnlineControllerOptions options;
    options.window_size = 4;
    options.persistence_windows = 1;
    options.cooldown_windows = 0;
    return options;
}
void observe_window(OnlineMigrationController& controller, OperationType operation) {
    for (int count = 0; count < 4; ++count) controller.observe(operation);
}
OperationType prefers(IndexChoice family) {
    return family == IndexChoice::PGM ? OperationType::PointLookup : OperationType::Insert;
}
IndexChoice opposite(IndexChoice family) {
    return family == IndexChoice::PGM ? IndexChoice::BPlusTree : IndexChoice::PGM;
}
void populate(OnlineAdaptiveIndex& index, int count = 8) {
    for (int key = 0; key < count; ++key) index.insert(key, "seed");
}
void complete(OnlineAdaptiveIndex& index, IndexChoice expected) {
    CHECK(index.wait_for_migration(5s));
    CHECK(index.migration_status().state == MigrationState::Completed);
    CHECK(index.current_choice() == expected);
}

MigrationCostOptions synthetic_costs() {
    MigrationCostOptions cost;
    cost.minimum_window_operations = 4;
    cost.horizon_operations = 100;
    cost.minimum_net_ns = 500;
    cost.request_rate = 100;
    for (unsigned heavy : {0U, 1U, 2U}) {
        cost.service.push_back({IndexChoice::BPlusTree, heavy, {1000, 200, 100, 100}, {}, {64,64,64,64}, 8});
        cost.service.push_back({IndexChoice::PGM, heavy, {100, 2000, 1600, 1600}, {}, {64,64,64,64}, 8});
    }
    cost.transitions = {{IndexChoice::BPlusTree, IndexChoice::PGM, 10, 20, 10, 40, 100, 8},
                        {IndexChoice::PGM, IndexChoice::BPlusTree, 10, 0, 10, 40, 100, 8}};
    return cost;
}

void test_cost_model() {
    WorkloadAnalyzer analyzer(4);
    for (int i=0; i<4; ++i) analyzer.record(OperationType::PointLookup);
    auto source = IndexChoice::BPlusTree, target = IndexChoice::PGM;
    auto o = synthetic_costs();
    const auto w = analyzer.snapshot();
    const auto score = score_migration(o, source, target, w, 8, false);
    CHECK(score.eligible && score.guaranteed_savings_ns == 90000 && score.migration_ns == 280);
    CHECK(score.net_ns == 89720 && score.temporary_bytes == 800);
    CHECK(score_migration(o, source, target, w, 8, true).migration_ns == 560);
    CHECK(!score_migration(o, source, target, w, 999, false).eligible);
    o.minimum_net_ns = 89720;
    CHECK(!score_migration(o, source, target, w, 8, false).eligible);
    o.minimum_net_ns = 500;
    o.temporary_budget_bytes = 799;
    CHECK(score_migration(o, source, target, w, 8, false).reason == "resource forecast exceeds budget");
    o = synthetic_costs();
    o.service.back().samples[0] = 0;
    CHECK(!score_migration(o, source, target, w, 8, false).target_ns.has_value());
    o = synthetic_costs();
    o.transitions[0].overhead_ns = -1;
    CHECK(!score_migration(o, source, target, w, 8, false).eligible);
}

void test_cost_lifecycle(IndexChoice target = IndexChoice::PGM) {
    Pause pause;
    OnlineMigrationOptions migration;
    bool pause_first = true;
    migration.on_stage = [&](MigrationState stage) {
        if (stage == MigrationState::Snapshotting && pause_first) { pause_first = false; pause.stop(); }
    };
    OnlineAdaptiveIndex index(IndexChoice::BPlusTree, migration);
    populate(index);
    auto o = immediate();
    o.persistence_windows = 2;
    o.cooldown_windows = 3;
    o.cost = synthetic_costs();
    if (target == IndexChoice::OfficialDynamicPGM) {
        o.cost->include_official = true;
        for (auto& row : o.cost->service)
            if (row.family == IndexChoice::PGM) row.family = target;
        for (auto& row : o.cost->transitions) {
            if (row.source == IndexChoice::PGM) row.source = target;
            if (row.target == IndexChoice::PGM) row.target = target;
        }
    }
    OnlineMigrationController controller(index, o);
    observe_window(controller, OperationType::PointLookup);
    CHECK(controller.decision_events().back().action == OnlineMigrationAction::NoAction);
    observe_window(controller, OperationType::PointLookup);
    CHECK(controller.decision_events().back().action == OnlineMigrationAction::StartMigration);
    CHECK(controller.decision_events().back().selected == target);
    pause.wait();
    index.insert(0, "updated");
    observe_window(controller, OperationType::Insert);
    const auto cancellation = controller.decision_events().back().action;
    pause.resume();
    CHECK(index.wait_for_migration(5s));
    CHECK(cancellation == OnlineMigrationAction::RequestCancellation);
    CHECK(index.current_choice() == IndexChoice::BPlusTree && index.find(0) == "updated");
    CHECK(index.migration_status().state == MigrationState::Cancelled &&
          index.migration_status().log_current_entries == 0);
    observe_window(controller, OperationType::PointLookup);
    observe_window(controller, OperationType::PointLookup);
    CHECK(controller.decision_events().back().action == OnlineMigrationAction::SuppressedByCooldown);
    observe_window(controller, OperationType::PointLookup);
    complete(index, target);
    CHECK(index.mutation_sequence() == 9 && index.range(0,7).size() == 8);
}

const IndexChoice families[] = {IndexChoice::BPlusTree, IndexChoice::PGM, IndexChoice::OfficialDynamicPGM};

OnlineControllerOptions three_costs(IndexChoice preferred) {
    auto options = immediate();
    options.cost = synthetic_costs();
    auto& cost = *options.cost;
    cost.include_official = true;
    cost.service.clear();
    cost.transitions.clear();
    for (const auto source : families) {
        const double point_ns = source == preferred ? 10 : 1000;
        cost.service.push_back({source, 2, {point_ns, 0, 0, 0}, {}, {64, 0, 0, 0}, 8});
        for (const auto target : families)
            if (source != target) cost.transitions.push_back({source, target, 10, 10, 10, 40, 100, 8});
    }
    return options;
}

void test_three_backend_paths() {
    for (const auto source : families) {
        if (!migration_backend_available(source)) continue;
        for (const auto target : families) {
            if (source == target || !migration_backend_available(target)) continue;
            Pause build, drain;
            OnlineMigrationOptions migration;
            migration.on_stage = [&](MigrationState stage) {
                if (stage == MigrationState::Building) build.stop();
                if (stage == MigrationState::DrainingOldReaders) drain.stop();
            };
            OnlineAdaptiveIndex index(source, migration);
            populate(index);
            OnlineMigrationController controller(index, three_costs(target));
            observe_window(controller, OperationType::PointLookup);
            const auto decision = controller.decision_events().back();
            CHECK(decision.active_family == source && decision.action == OnlineMigrationAction::StartMigration &&
                  decision.selected == target && decision.scores.size() == 2);
            build.wait();
            CHECK(index.current_choice() == source && index.find(4) == "seed");
            CHECK(index.insert_sequenced(4, "changed") == 9);
            CHECK(index.erase_sequenced(7) == 10);
            CHECK(index.insert_sequenced(20, "new") == 11);
            auto lease = std::make_optional(index.acquire_read());
            build.resume();
            drain.wait();
            const auto published = index.migration_status();
            CHECK(index.current_choice() == target && published.source == source && published.target == target);
            CHECK(published.cutover_committed && published.retired_generation_present &&
                  published.cutover_sequence == 11 && published.candidate_sequence == 11);
            CHECK(lease->find(4) == "changed" && !lease->find(7) && lease->find(20) == "new");
            CHECK(index.insert_sequenced(4, "post") == 12);
            CHECK(lease->find(4) == "changed");
            lease.reset();
            drain.resume();
            complete(index, target);
            const auto terminal = index.migration_status();
            CHECK(terminal.old_index_reclaimed && !terminal.retired_generation_present && terminal.log_current_entries == 0 &&
                  terminal.replayed_mutations == 3 && terminal.captured_mutations == 3);
            const std::vector<Index::Entry> expected{{0,"seed"}, {1,"seed"}, {2,"seed"}, {3,"seed"},
                                                     {4,"post"}, {5,"seed"}, {6,"seed"}, {20,"new"}};
            CHECK(index.range(-100, 100) == expected && index.mutation_sequence() == 12);
            for (const auto& [key, value] : expected) CHECK(index.find(key) == value);
            CHECK(!index.find(7));
        }
    }
}

void test_three_backend_eligibility() {
    const auto official = IndexChoice::OfficialDynamicPGM;
    const auto pgm = IndexChoice::PGM;
    for (const auto educational_ns : {10., 1000.}) {
        auto options = three_costs(official);
        options.cost->service[1].ns[0] = educational_ns;
        OnlineAdaptiveIndex index;
        populate(index);
        OnlineMigrationController controller(index, options);
        observe_window(controller, OperationType::PointLookup);
        const auto event = controller.decision_events().back();
        CHECK(event.scores.size() == 2 && event.scores.back().target == official);
        if (educational_ns == 10.) { // Exact tie with official when it is available.
            CHECK(event.selected == pgm);
            complete(index, pgm);
        } else if (migration_backend_available(official)) {
            CHECK(event.selected == official);
            complete(index, official);
        } else {
            CHECK(!event.selected && !event.scores.back().eligible && !event.scores.back().net_ns &&
                  event.scores.back().reason == "backend unavailable in this build");
            CHECK(index.current_choice() == IndexChoice::BPlusTree);
        }
    }
}

WorkloadSnapshot detection_window(std::size_t writes, bool repeated = false) {
    WorkloadAnalyzer analyzer(64);
    for (std::size_t i = 0; i < 64; ++i)
        analyzer.record(i < writes ? OperationType::Insert : OperationType::PointLookup,
                        repeated ? 1 : static_cast<int>(i));
    return analyzer.snapshot();
}

void test_workload_drift() {
    WorkloadDriftDetector detector;
    CHECK(!detector.observe({}).ready);
    const auto stable = detection_window(0);
    CHECK(!detector.observe(stable).ready);
    CHECK(!detector.observe(stable).ready);
    CHECK(detector.observe(stable).ready);
    for (int i = 0; i < 8; ++i) CHECK(!detector.observe(detection_window(i * 2)).confirmed);
    const auto changed = detection_window(64);
    CHECK(detector.observe(changed).pending);
    CHECK(detector.observe(changed).confirmed);
    CHECK(!detector.observe(changed).confirmed);
    CHECK(detector.observe(stable).pending);
    CHECK(detector.observe(stable).regime == 2);
    const auto spike = detection_window(28);
    CHECK(detector.observe(spike).pending);
    CHECK(!detector.observe(stable).pending);
    for (unsigned n = 8; n < 32; n += 8) CHECK(!detector.observe(detection_window(n)).confirmed);
    CHECK(detector.observe(detection_window(32)).confirmed);
    const auto concentrated = detection_window(32, true);
    CHECK(detector.observe(concentrated).skew_distance > .4);
    CHECK(detector.observe(concentrated).confirmed);
}

void test_drift_controller() {
    OnlineAdaptiveIndex index;
    populate(index);
    auto options = three_costs(IndexChoice::OfficialDynamicPGM);
    options.window_size = 64;
    options.drift.emplace();
    options.cost->minimum_window_operations = 64;
    OnlineMigrationController controller(index, options);
    for (int i = 0; i < 128; ++i) controller.observe(OperationType::PointLookup, i % 8);
    auto decision = controller.decision_events().back();
    CHECK(!decision.drift->ready && decision.action == OnlineMigrationAction::NoAction);
    for (int i = 0; i < 64; ++i) controller.observe(OperationType::PointLookup, i % 8);
    decision = controller.decision_events().back();
    CHECK(decision.drift->ready);
    if (migration_backend_available(IndexChoice::OfficialDynamicPGM)) {
        CHECK(decision.selected == IndexChoice::OfficialDynamicPGM);
        complete(index, IndexChoice::OfficialDynamicPGM);
    } else CHECK(!decision.selected && !decision.scores.back().eligible);
}

void test_stable_read_workload() {
    OnlineAdaptiveIndex index;
    populate(index);
    auto options = immediate();
    options.persistence_windows = 2;
    OnlineMigrationController controller(index, options);
    for (int count = 0; count < 3; ++count) controller.observe(OperationType::PointLookup);
    CHECK(controller.decision_events().empty());
    CHECK(controller.current_window().total_operations == 3);
    controller.observe(OperationType::PointLookup);
    CHECK(controller.decision_events().back().action == OnlineMigrationAction::NoAction);
    observe_window(controller, OperationType::PointLookup);
    const auto events = controller.decision_events();
    CHECK(events.size() == 2);
    CHECK(events[1].action == OnlineMigrationAction::StartMigration);
    CHECK(events[1].recommendation == OnlineFamilyRecommendation::PGM);
    CHECK(events[1].active_family == IndexChoice::BPlusTree);
    CHECK(events[1].migration_state == MigrationState::Idle);
    CHECK(!events[1].migration_target);
    CHECK(events[1].window_number == 2 && events[1].operation_number == 8);
    CHECK(events[1].workload.point_lookups == 4);
    CHECK(events[1].workload.point_lookup_ratio == 1.0);
    CHECK(controller.current_window().total_operations == 0);
    complete(index, IndexChoice::PGM);
    CHECK(index.find(0).value() == "seed");
}

void test_write_and_range_workloads() {
    for (auto operation : {OperationType::Insert, OperationType::RangeQuery}) {
        OnlineAdaptiveIndex index(IndexChoice::PGM);
        populate(index);
        OnlineMigrationController controller(index, immediate());
        for (int count = 0; count < 4; ++count) {
            if (operation == OperationType::Insert) index.insert(0, "updated");
            else CHECK(index.range(0, 7).size() == 8);
            controller.observe(operation);
        }
        const auto event = controller.decision_events().back();
        CHECK(event.recommendation == OnlineFamilyRecommendation::BPlusTree);
        CHECK(event.action == OnlineMigrationAction::StartMigration);
        CHECK(event.active_family == IndexChoice::PGM);
        complete(index, IndexChoice::BPlusTree);
        CHECK(index.find(0).value() == (operation == OperationType::Insert ? "updated" : "seed"));
    }
}

void test_reversal_and_duplicate_cancellation() {
    for (auto source : {IndexChoice::BPlusTree, IndexChoice::PGM}) {
        Pause build;
        bool paused = false;
        OnlineMigrationOptions migration;
        migration.on_build_progress = [&](std::size_t count) {
            if (!paused && count > 0 && count < 600) { paused = true; build.stop(); }
        };
        OnlineAdaptiveIndex index(source, migration);
        populate(index, 600);
        auto options = immediate();
        options.cooldown_windows = 20;
        std::atomic<unsigned> cancellations{0};
        options.on_before_action = [&](OnlineMigrationAction action) {
            if (action == OnlineMigrationAction::RequestCancellation) ++cancellations;
        };
        OnlineMigrationController controller(index, options);
        observe_window(controller, prefers(opposite(source)));
        build.wait();
        observe_window(controller, prefers(source));
        observe_window(controller, prefers(source));
        const auto events = controller.decision_events();
        CHECK(events.size() == 3);
        CHECK(events[1].action == OnlineMigrationAction::RequestCancellation);
        CHECK(events[1].active_family == source);
        CHECK(events[1].migration_state == MigrationState::Building);
        CHECK(events[1].migration_target.value() == opposite(source));
        CHECK(events[2].action == OnlineMigrationAction::SuppressedByLifecycle);
        CHECK(events[2].reason == "cancellation already requested");
        CHECK(cancellations.load() == 1);
        index.insert(1, "live-write");
        build.resume();
        CHECK(index.wait_for_migration(5s));
        CHECK(index.migration_status().state == MigrationState::Cancelled);
        CHECK(index.current_choice() == source);
        CHECK(index.find(1).value() == "live-write");
        CHECK(index.size() == 600);
    }
}

void test_equivalent_preference_does_not_restart() {
    Pause build;
    OnlineMigrationOptions migration;
    migration.on_stage = [&](MigrationState state) {
        if (state == MigrationState::Building) build.stop();
    };
    OnlineAdaptiveIndex index(IndexChoice::BPlusTree, migration);
    populate(index);
    auto options = immediate();
    std::atomic<unsigned> starts{0};
    options.on_before_action = [&](OnlineMigrationAction action) {
        if (action == OnlineMigrationAction::StartMigration) ++starts;
    };
    OnlineMigrationController controller(index, options);
    observe_window(controller, OperationType::PointLookup);
    build.wait();
    observe_window(controller, OperationType::PointLookup);
    observe_window(controller, OperationType::PointLookup);
    const auto events = controller.decision_events();
    CHECK(starts.load() == 1);
    CHECK(events[1].action == OnlineMigrationAction::SuppressedByLifecycle);
    CHECK(events[2].action == OnlineMigrationAction::SuppressedByLifecycle);
    CHECK(events[2].reason == "equivalent migration already active");
    build.resume();
    complete(index, IndexChoice::PGM);
}

void hold_window(OnlineMigrationController& controller) {
    controller.observe(OperationType::PointLookup);
    controller.observe(OperationType::PointLookup);
    controller.observe(OperationType::RangeQuery);
    controller.observe(OperationType::RangeQuery);
}
void test_hold_and_manual_api() {
    Pause build;
    bool paused = false;
    OnlineMigrationOptions migration;
    migration.on_stage = [&](MigrationState state) {
        if (!paused && state == MigrationState::Building) { paused = true; build.stop(); }
    };
    OnlineAdaptiveIndex index(IndexChoice::BPlusTree, migration);
    populate(index);
    OnlineMigrationController controller(index, immediate());
    hold_window(controller);
    auto event = controller.decision_events().back();
    CHECK(event.recommendation == OnlineFamilyRecommendation::Hold);
    CHECK(event.action == OnlineMigrationAction::NoAction);
    CHECK(event.workload.point_lookups == 2 && event.workload.range_queries == 2);
    CHECK(index.migration_status().state == MigrationState::Idle);
    CHECK(index.start_migration(IndexChoice::PGM)); // Controller is optional, manual API unchanged.
    build.wait();
    hold_window(controller);
    event = controller.decision_events().back();
    CHECK(event.action == OnlineMigrationAction::NoAction);
    CHECK(event.migration_target.value() == IndexChoice::PGM);
    CHECK(index.cancel_migration());
    build.resume();
    CHECK(index.wait_for_migration(5s));
    CHECK(index.migration_status().state == MigrationState::Cancelled);
    CHECK(index.start_migration(IndexChoice::PGM));
    complete(index, IndexChoice::PGM);
    CHECK(controller.decision_events().size() == 2);
}

void test_persistence_and_cooldown() {
    OnlineAdaptiveIndex index;
    populate(index);
    auto options = immediate();
    options.persistence_windows = 2;
    options.cooldown_windows = 4;
    OnlineMigrationController controller(index, options);
    observe_window(controller, OperationType::PointLookup); // Noisy single window.
    hold_window(controller); // Breaks consecutive preference.
    observe_window(controller, OperationType::PointLookup);
    CHECK(index.migration_status().state == MigrationState::Idle);
    observe_window(controller, OperationType::PointLookup); // Window four starts.
    complete(index, IndexChoice::PGM);
    observe_window(controller, OperationType::Insert); // Persistence not met.
    observe_window(controller, OperationType::Insert); // Persistence met, cooldown not met.
    observe_window(controller, OperationType::Insert);
    auto events = controller.decision_events();
    CHECK(events[0].action == OnlineMigrationAction::NoAction);
    CHECK(events[2].action == OnlineMigrationAction::NoAction);
    CHECK(events[3].action == OnlineMigrationAction::StartMigration);
    CHECK(events[4].reason == "preference persistence not met");
    CHECK(events[5].action == OnlineMigrationAction::SuppressedByCooldown);
    CHECK(events[6].action == OnlineMigrationAction::SuppressedByCooldown);
    observe_window(controller, OperationType::Insert); // Four-window separation.
    complete(index, IndexChoice::BPlusTree);
    events = controller.decision_events();
    CHECK(events.size() == 8);
    CHECK(events[7].action == OnlineMigrationAction::StartMigration);
    for (std::size_t position = 0; position < events.size(); ++position) {
        CHECK(events[position].window_number == position + 1);
        CHECK(events[position].operation_number == (position + 1) * 4);
    }
}

void test_cancellation_loses_publication_race() {
    for (auto source : {IndexChoice::BPlusTree, IndexChoice::PGM}) {
        Pause ready, cancelling, drain;
        bool ready_once = false, drain_once = false;
        OnlineMigrationOptions migration;
        migration.on_stage = [&](MigrationState state) {
            if (!ready_once && state == MigrationState::ReadyToCutover) {
                ready_once = true; ready.stop();
            }
            if (!drain_once && state == MigrationState::DrainingOldReaders) {
                drain_once = true; drain.stop();
            }
        };
        OnlineAdaptiveIndex index(source, migration);
        populate(index);
        std::optional<OnlineAdaptiveIndex::ReadLease> old(index.acquire_read());
        auto options = immediate();
        options.on_before_action = [&](OnlineMigrationAction action) {
            if (action == OnlineMigrationAction::RequestCancellation) cancelling.stop();
        };
        OnlineMigrationController controller(index, options);
        observe_window(controller, prefers(opposite(source)));
        ready.wait();
        std::thread observer([&] { observe_window(controller, prefers(source)); });
        cancelling.wait(); // Controller observed pre-publication state; API call not yet made.
        ready.resume();
        drain.wait(); // Publication wins before cancel_migration acquires the gate.
        CHECK(index.current_choice() == opposite(source));
        CHECK(index.migration_status().cutover_committed);
        cancelling.resume();
        observer.join();
        const auto event = controller.decision_events().back();
        CHECK(event.action == OnlineMigrationAction::SuppressedByLifecycle);
        CHECK(event.reason == "cancellation lost lifecycle/publication race; no rollback");
        CHECK(index.current_choice() == opposite(source));
        index.insert(9, "committed-live-write");
        CHECK(!old->find(9));
        observe_window(controller, prefers(source)); // Still draining: no reverse start yet.
        CHECK(controller.decision_events().back().action == OnlineMigrationAction::SuppressedByLifecycle);
        CHECK(controller.decision_events().back().cutover_committed);
        old.reset();
        drain.resume();
        complete(index, opposite(source));
        observe_window(controller, prefers(source));
        CHECK(controller.decision_events().back().action == OnlineMigrationAction::StartMigration);
        complete(index, source);
        CHECK(index.find(9).value() == "committed-live-write");
    }
}

void test_repeated_real_workload_phases() {
    OnlineAdaptiveIndex index;
    populate(index, 4);
    OnlineMigrationController controller(index, immediate());
    for (int key = 0; key < 4; ++key) {
        CHECK(index.find(key).value() == "seed");
        controller.observe(OperationType::PointLookup);
    }
    complete(index, IndexChoice::PGM);
    for (int key = 0; key < 4; ++key) {
        index.insert(key, "updated");
        controller.observe(OperationType::Insert);
    }
    complete(index, IndexChoice::BPlusTree);
    const auto events = controller.decision_events();
    CHECK(events.size() == 2);
    CHECK(events[0].active_family == IndexChoice::BPlusTree);
    CHECK(events[0].recommendation == OnlineFamilyRecommendation::PGM);
    CHECK(events[1].active_family == IndexChoice::PGM);
    CHECK(events[1].recommendation == OnlineFamilyRecommendation::BPlusTree);
    for (std::size_t position = 0; position < events.size(); ++position) {
        CHECK(events[position].action == OnlineMigrationAction::StartMigration);
        CHECK(events[position].window_number == position + 1);
        CHECK(events[position].operation_number == (position + 1) * 4);
        CHECK(!events[position].migration_target);
        CHECK(!events[position].reason.empty());
    }
    CHECK(index.range(0, 3) == (std::vector<Index::Entry>{{0,"updated"},{1,"updated"},{2,"updated"},{3,"updated"}}));
}

void test_policy_boundaries_and_options() {
    const auto policy = [](std::size_t points, std::size_t ranges, std::size_t writes) {
        WorkloadSnapshot snapshot;
        snapshot.point_lookups = points;
        snapshot.range_queries = ranges;
        snapshot.inserts = writes;
        snapshot.total_operations = points + ranges + writes;
        return OnlineMigrationController::recommend(snapshot);
    };
    CHECK(policy(0, 0, 0) == OnlineFamilyRecommendation::Hold);
    CHECK(policy(80, 18, 2) == OnlineFamilyRecommendation::PGM);
    CHECK(policy(80, 17, 3) == OnlineFamilyRecommendation::Hold);
    CHECK(policy(79, 21, 0) == OnlineFamilyRecommendation::Hold);
    CHECK(policy(90, 0, 10) == OnlineFamilyRecommendation::BPlusTree);
    CHECK(policy(91, 0, 9) == OnlineFamilyRecommendation::Hold);
    CHECK(policy(40, 60, 0) == OnlineFamilyRecommendation::BPlusTree);
    CHECK(policy(50, 50, 0) == OnlineFamilyRecommendation::Hold);
    OnlineAdaptiveIndex index;
    for (bool invalid_window : {true, false}) {
        auto options = immediate();
        if (invalid_window) options.window_size = 0;
        else options.persistence_windows = 0;
        bool rejected = false;
        try { OnlineMigrationController invalid(index, options); }
        catch (const std::invalid_argument&) { rejected = true; }
        CHECK(rejected);
    }
}

void test_concurrent_observations() {
    OnlineAdaptiveIndex index(IndexChoice::PGM);
    populate(index);
    auto options = immediate();
    options.window_size = 8;
    OnlineMigrationController controller(index, options);
    std::vector<std::thread> clients;
    for (int client = 0; client < 4; ++client) {
        clients.emplace_back([&] {
            for (int count = 0; count < 64; ++count) {
                CHECK(index.find(0).value() == "seed");
                controller.observe(OperationType::PointLookup);
                if (count % 8 == 0) {
                    CHECK(controller.current_window().total_operations < 8);
                    CHECK(controller.decision_events().size() <= 32);
                }
            }
        });
    }
    for (auto& client : clients) client.join();
    const auto events = controller.decision_events();
    CHECK(events.size() == 32);
    CHECK(controller.current_window().total_operations == 0);
    for (std::size_t position = 0; position < events.size(); ++position) {
        CHECK(events[position].window_number == position + 1);
        CHECK(events[position].operation_number == (position + 1) * 8);
        CHECK(events[position].workload.point_lookups == 8);
        CHECK(events[position].action == OnlineMigrationAction::NoAction);
    }
    CHECK(index.migration_status().state == MigrationState::Idle);
}

void test_feasibility_admission() {
    MigrationAdmissionOptions policy;
    policy.estimates.push_back({IndexChoice::BPlusTree, IndexChoice::PGM, 1000, 20e6, 80e6, 10e6, 1024});
    const auto assess = [&](std::optional<double> rate, std::optional<double> benefit) {
        return assess_admission(policy, IndexChoice::BPlusTree, IndexChoice::PGM, 1000, 0, rate,
                                benefit, 100, 2, 4096);
    };
    CHECK(assess({}, 200).outcome == AdmissionOutcome::InsufficientEvidence);
    CHECK(assess(1000, {}).outcome == AdmissionOutcome::InsufficientEvidence);
    CHECK(assess(1000, 0).outcome == AdmissionOutcome::InsufficientBenefit);
    CHECK(assess(40000, 200).outcome == AdmissionOutcome::BacklogRisk);
    CHECK(assess(1000, 200).projected_pending == 150);
    CHECK(assess(1000, 200).outcome == AdmissionOutcome::Admit);
    policy.memory_budget_bytes = 1000;
    CHECK(assess(1000, 200).outcome == AdmissionOutcome::MemoryRisk);
}

void test_stage_cost_profiles() {
    const auto source = IndexChoice::BPlusTree;
    const auto target = IndexChoice::OfficialDynamicPGM;
    const MigrationStageProfile profile{source, target, 100, 10, 20, 8, 12, std::nullopt, 1, 2, 3, 48};
    const auto result = estimate_migration_stages({profile}, source, target, 200);
    CHECK(result && result->total_ns == 96 && result->catchup_ns == 24 && result->replay_ns == 16);
    CHECK(!result->preparation_ns && !estimate_migration_stages({profile}, target, source, 200));
    CHECK(!estimate_migration_stages({profile}, source, target, 201));
    auto invalid = profile;
    invalid.catchup_ns = -1;
    CHECK(!estimate_migration_stages({invalid}, source, target, 100));
    MigrationAdmissionOptions policy;
    policy.estimates.push_back({source, target, 100, 1, 1, 8, 0});
    policy.stage_profiles = {profile};
    const auto admission = assess_admission(policy, source, target, 100, 0, 1e9, 1000, 0, 3, 128);
    CHECK(!admission.preparation_ns && admission.projected_pending == 45);
}

void test_admission_requires_completed_observation() {
    OnlineAdaptiveIndex index;
    populate(index);
    auto options = immediate();
    options.cost = synthetic_costs();
    options.admission.emplace();
    options.admission->estimates.push_back({IndexChoice::BPlusTree, IndexChoice::PGM, 8, 10, 10, 10, 100});
    OnlineMigrationController controller(index, options);
    observe_window(controller, OperationType::PointLookup);
    auto event = controller.decision_events().back();
    CHECK(event.action == OnlineMigrationAction::NoAction);
    CHECK(event.admissions.size() == 1 && event.admissions.front().second.outcome == AdmissionOutcome::InsufficientEvidence);
    CHECK(index.current_choice() == IndexChoice::BPlusTree && index.mutation_sequence() == 8);
    for (int key = 0; key < 4; ++key) {
        CHECK(index.find(key) == "seed");
        controller.observe(OperationType::PointLookup, key, false);
    }
    event = controller.decision_events().back();
    CHECK(event.admissions.front().second.outcome == AdmissionOutcome::Admit);
    CHECK(event.action == OnlineMigrationAction::StartMigration);
    complete(index, IndexChoice::PGM);
    CHECK(index.range(0, 7).size() == 8 && index.mutation_sequence() == 8);
}

void test_event_memory_budget() {
    const auto source = IndexChoice::BPlusTree, target = IndexChoice::PGM;
    const MigrationMemoryBudget budget{{{source, target, 100, 8.}}, 1000};
    const auto assess = [&](std::optional<double> log, std::size_t retained) {
        return assess_memory_budget(budget, source, target, 100, log, retained);
    };
    CHECK(assess({}, 0).outcome == MemoryAdmissionOutcome::Hold);
    CHECK(assess(-1., 0).outcome == MemoryAdmissionOutcome::Hold);
    CHECK(assess(200., 0).outcome == MemoryAdmissionOutcome::Admit);
    CHECK(assess(200., 1).outcome == MemoryAdmissionOutcome::Defer);
    CHECK(assess(201., 0).outcome == MemoryAdmissionOutcome::Reject);
    CHECK(assess_memory_budget(budget, target, source, 100, 0., 0).outcome == MemoryAdmissionOutcome::Hold);
}

int main() {
    test_event_memory_budget();
    test_admission_requires_completed_observation();
    test_stage_cost_profiles();
    test_feasibility_admission();
    test_workload_drift();
    test_drift_controller();
    test_cost_model();
    test_cost_lifecycle();
    if (migration_backend_available(IndexChoice::OfficialDynamicPGM)) test_cost_lifecycle(IndexChoice::OfficialDynamicPGM);
    test_three_backend_paths();
    test_three_backend_eligibility();
    test_stable_read_workload();
    test_write_and_range_workloads();
    test_reversal_and_duplicate_cancellation();
    test_equivalent_preference_does_not_restart();
    test_hold_and_manual_api();
    test_persistence_and_cooldown();
    test_cancellation_loses_publication_race();
    test_repeated_real_workload_phases();
    test_policy_boundaries_and_options();
    test_concurrent_observations();
}
