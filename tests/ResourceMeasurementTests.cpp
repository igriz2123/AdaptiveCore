#include "TestCheck.h"
#include "../src/benchmark/ResearchMeasurement.h"
#include "../src/benchmark/BenchmarkReporter.h"
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <thread>

using namespace std::chrono_literals;
struct Pause {
    std::mutex mutex;
    std::condition_variable changed;
    bool reached = false, released = false;
    void stop() {
        std::unique_lock<std::mutex> lock(mutex);
        reached = true; changed.notify_all();
        CHECK(changed.wait_for(lock, 5s, [&] { return released; }));
    }
    void wait() {
        std::unique_lock<std::mutex> lock(mutex);
        CHECK(changed.wait_for(lock, 5s, [&] { return reached; }));
    }
    void resume() { std::lock_guard<std::mutex> lock(mutex); released = true; changed.notify_all(); }
};
void resources() {
    const auto unavailable = sample_process_resources(true);
    CHECK(unavailable.status == "unsupported-platform");
    CHECK(!unavailable.cpu_user_ms && !unavailable.cpu_system_ms && !unavailable.working_set_bytes && !unavailable.peak_working_set_bytes && !unavailable.private_commit_bytes);
    const auto a = sample_process_resources(), b = sample_process_resources();
#ifdef _WIN32
    CHECK(a.cpu_user_ms && a.cpu_system_ms && a.working_set_bytes && a.peak_working_set_bytes && a.private_commit_bytes);
    CHECK(*a.cpu_user_ms >= 0 && *a.cpu_system_ms >= 0 && *a.peak_working_set_bytes >= *a.working_set_bytes);
    CHECK(*b.peak_working_set_bytes >= *a.peak_working_set_bytes);
    const auto diff = resource_difference(a, b);
    CHECK(diff.cpu_total_ms && *diff.cpu_total_ms >= 0);
#else
    CHECK(!a.cpu_user_ms && !a.working_set_bytes);
#endif
    const auto invalid = resource_difference({{}, {}, 5.0, 5.0, "test"}, {{}, {}, 4.0, 4.0, "test"});
    CHECK(!invalid.cpu_total_ms && !invalid.cpu_user_ms && !invalid.cpu_system_ms);
}
void log_accounting() {
    {
        Pause snapshot;
        OnlineMigrationOptions options;
        options.snapshot_batch_size = 2;
        options.on_snapshot_batch = [&](std::size_t count) { if (count == 2) snapshot.stop(); };
        OnlineAdaptiveIndex index(IndexChoice::BPlusTree, options);
        for (int key = 0; key < 8; ++key) index.insert(key, std::string(100, 'x'));
        CHECK(index.start_migration(IndexChoice::PGM)); snapshot.wait();
        index.insert(7, "changed");
        const auto saved = index.migration_status();
        CHECK(saved.preserved_value_entries == 1 && saved.preserved_value_estimated_bytes >= 100);
        CHECK(index.cancel_migration()); snapshot.resume(); CHECK(index.wait_for_migration(5s));
        const auto cleaned = index.migration_status();
        CHECK(cleaned.preserved_value_entries == 0 && cleaned.preserved_value_estimated_bytes == 0);
        CHECK(cleaned.preserved_value_peak_entries == 1 && cleaned.preserved_value_peak_estimated_bytes == saved.preserved_value_estimated_bytes);
    }
    for (bool cancel : {false, true}) {
        Pause building, replay;
        OnlineMigrationOptions options;
        options.replay_batch_size = 2;
        options.on_stage = [&](MigrationState stage) { if (stage == MigrationState::Building) building.stop(); };
        bool first = true;
        options.on_replay_progress = [&](std::uint64_t, std::size_t) { if (first) { first = false; replay.stop(); } };
        OnlineAdaptiveIndex index(IndexChoice::BPlusTree, options);
        index.insert(1, "old"); index.insert(2, "old");
        CHECK(index.start_migration(IndexChoice::PGM)); building.wait();
        index.insert(1, std::string(200, 'x'));
        const auto one = index.migration_status();
        CHECK(one.log_current_entries == 1 && one.log_current_estimated_bytes >= 200);
        CHECK(index.erase(2));
        const auto two = index.migration_status();
        const auto record_bytes = two.log_current_estimated_bytes - one.log_current_estimated_bytes;
        CHECK(record_bytes > 0 && one.log_current_estimated_bytes == record_bytes + 200);
        CHECK(two.log_current_entries == 2 && two.log_peak_entries == 2);
        building.resume(); replay.wait();
        const auto detached = index.migration_status();
        CHECK(detached.pending_mutations == 0 && detached.log_current_entries == 2);
        CHECK(detached.sequence_lag == 1 && detached.source_sequence - detached.candidate_sequence == 1);
        CHECK(detached.in_flight_replay_entries == 2 && detached.in_flight_replay_unapplied == 1);
        CHECK(detached.log_current_estimated_bytes == two.log_current_estimated_bytes);
        index.insert(3, std::string(300, 'y'));
        const auto three = index.migration_status();
        CHECK(three.sequence_lag == 2 && three.maximum_observed_sequence_lag == 2);
        CHECK(three.pending_mutations == 1 && three.in_flight_replay_unapplied == 1);
        CHECK(three.log_current_entries == 3 && three.log_peak_entries == 3);
        CHECK(three.log_current_estimated_bytes == two.log_current_estimated_bytes + record_bytes + 300);
        if (cancel) CHECK(index.cancel_migration());
        replay.resume(); CHECK(index.wait_for_migration(5s));
        const auto final = index.migration_status();
        CHECK(final.log_current_entries == 0 && final.log_current_estimated_bytes == 0);
        CHECK(final.log_peak_entries == 3 && final.log_peak_estimated_bytes == three.log_peak_estimated_bytes);
        CHECK(final.state == (cancel ? MigrationState::Cancelled : MigrationState::Completed));
        CHECK(final.new_key_inserts == 1 && final.existing_key_updates == 1 && final.successful_deletes == 1);
        CHECK(final.capture_time.count() > 0 && final.catchup_wall_time && final.catchup_wall_time->count() > 0);
        CHECK(final.sequence_lag == (cancel ? 2U : 0U));
        CHECK(final.snapshot_entries == 2 && final.snapshot_estimated_logical_bytes >= 6);
        CHECK(index.find(1) == std::string(200, 'x') && index.find(3) == std::string(300, 'y'));
        if (cancel) {
            // Disable the handshake for the immediately following migration.
            building.released = true;
            CHECK(index.start_migration(IndexChoice::PGM)); CHECK(index.wait_for_migration(5s));
            CHECK(index.migration_status().log_peak_entries == 0);
        }
    }
}
void tiers_and_schema() {
    const auto classified = prepare_workload_trace({{1,"old"}}, {
        {1,1,{OperationType::Insert,1,1,"update"}}, {2,1,{OperationType::Delete,1,1,""}},
        {3,1,{OperationType::Insert,1,1,"reinsert"}}, {4,1,{OperationType::Insert,2,2,"new"}}}, 42);
    CHECK(classified.existing_key_updates == 1 && classified.new_key_inserts == 2 &&
          classified.successful_deletes == 1 && classified.reinsert_after_delete == 1);
    const auto trace = generate_matched_trace(8, {8,8,8}, 42);
    MatchedExperimentConfig config;
    config.run_id = "resource-test"; config.configuration = MatchedConfiguration::FixedBPlusTree;
    for (const auto* tier : {"direct", "checked", "instrumented"}) {
        config.measurement_tier = tier;
        const auto run = run_research_measurement(trace, config);
        CHECK(run.exact_reference_equal && run.latency.samples == trace.operations.size());
        CHECK(run.initialization_ns >= 0 && run.measured_call_ns >= run.foreground_ns);
        if (config.measurement_tier != "instrumented") CHECK(!run.resources.cpu_total_ms);
        const auto path = std::filesystem::path("resource_schema_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        BenchmarkReporter::write_matched_csv(path.string(), {run});
        std::ifstream file(path / "run_summary.csv");
        std::string header; std::getline(file, header);
        CHECK(header.find("ProcessCpuUserMs,ProcessCpuSystemMs,ProcessCpuTotalMs,WorkingSetStartBytes,WorkingSetEndBytes,PeakWorkingSetBytes") != std::string::npos);
        CHECK(header.find("InitializationNs,MeasuredCallNs,TracePrepareNs") != std::string::npos);
        bool rejected = false;
        try { BenchmarkReporter::write_matched_csv(path.string(), {run}); } catch (const std::runtime_error&) { rejected = true; }
        CHECK(rejected);
    }
    CHECK(BenchmarkRunner::summarize_latencies({0,0,1}).p50_nanoseconds == 0);
}
int main() { resources(); log_accounting(); tiers_and_schema(); }
