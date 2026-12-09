#include "TestCheck.h"
#include "../src/benchmark/MatchedWorkloadExperiment.h"
#include "../src/benchmark/BenchmarkReporter.h"

#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>

using namespace std::chrono_literals;

void correct(const MatchedRunResult& result, const WorkloadTrace& trace) {
    CHECK(result.trace_fingerprint == trace.fingerprint);
    CHECK(result.total_operations == trace.operations.size());
    CHECK(result.exact_reference_equal);
    CHECK(result.final_key_count == trace.final_reference.size());
    CHECK(result.logical_mismatch_count == 0 && result.result_mismatch_count == 0);
    CHECK(result.trace_execution_complete && !result.duplicate_execution && !result.parity_violation);
    CHECK(result.teardown_complete);
    CHECK(!result.lost_mutation_count); // Final equality cannot prove mutation provenance.
    if (result.config.configuration == MatchedConfiguration::OnlineAdaptive) {
        CHECK(result.active_mutation_sequence.has_value());
        CHECK(result.active_mutation_sequence == result.expected_mutation_sequence);
    } else {
        CHECK(!result.active_mutation_sequence && !result.expected_mutation_sequence);
    }
    CHECK(result.total_ns >= result.foreground_ns && result.foreground_ns > 0);
    CHECK(std::isfinite(result.foreground_operations_per_second));
    CHECK(result.foreground_operations_per_second > 0);
    CHECK(result.latency.samples == trace.operations.size());
    CHECK(result.latency.p50_nanoseconds >= 0);
    CHECK(result.latency.p50_nanoseconds <= result.latency.p95_nanoseconds);
    CHECK(result.latency.p95_nanoseconds <= result.latency.p99_nanoseconds);
    CHECK(result.latency.p99_nanoseconds <= result.latency.maximum_nanoseconds);
    CHECK(result.latency.average_nanoseconds >= 0);
    for (auto executed : result.execution_counts) CHECK(executed == 1);
    for (auto sample : result.latency_samples) CHECK(sample >= 0);
}
MatchedExperimentConfig config(MatchedConfiguration variant, std::size_t clients) {
    MatchedExperimentConfig result;
    result.run_id = std::string("test-") + matched_configuration_name(variant) + "-" + std::to_string(clients);
    result.configuration = variant;
    result.clients = clients;
    result.controller.window_size = 4;
    result.controller.persistence_windows = 1;
    result.controller.cooldown_windows = 0;
    result.controlled_start_after = 4;
    return result;
}
WorkloadTrace conflicting_trace() {
    const auto operation = [](OperationType type, int key, int upper = 0, std::string value = "") {
        return ChangingWorkloadRequest{type, key, upper, std::move(value)};
    };
    return prepare_workload_trace({{1,"a"},{2,"b"}}, {
        {1,1,operation(OperationType::PointLookup,1)}, {2,1,operation(OperationType::PointLookup,2)},
        {3,2,operation(OperationType::Insert,1,0,"first")}, {4,2,operation(OperationType::Insert,2,0,"second")},
        {5,2,operation(OperationType::RangeQuery,1,2)}, {6,2,operation(OperationType::Delete,1)},
        {7,2,operation(OperationType::Insert,1,0,"reinserted")}, {8,3,operation(OperationType::PointLookup,1)},
        {9,3,operation(OperationType::Delete,2)}, {10,3,operation(OperationType::RangeQuery,-10,10)},
        {11,3,operation(OperationType::Delete,999)}, {12,3,operation(OperationType::Insert,7,0,"new")}}, 2026);
}

void test_prepared_trace_and_all_four_configurations() {
    const auto trace = conflicting_trace();
    const auto duplicate = conflicting_trace();
    CHECK(trace.fingerprint == duplicate.fingerprint);
    CHECK(trace.expected[4].range_entries == (std::vector<Index::Entry>{{1,"first"},{2,"second"}}));
    CHECK(trace.expected[7].point_value.value() == "reinserted");
    CHECK(!trace.expected[10].deleted);
    for (std::size_t clients : {1U, 4U}) {
        for (auto variant : {MatchedConfiguration::FixedBPlusTree, MatchedConfiguration::FixedPGM,
                             MatchedConfiguration::AdaptiveIndex, MatchedConfiguration::OnlineAdaptive}) {
            auto options = config(variant, clients);
            const auto result = ChangingWorkloadExperiment::run_matched(trace, options);
            correct(result, trace);
            if (variant == MatchedConfiguration::AdaptiveIndex) CHECK(result.legacy_setup_operations > trace.initial_entries.size());
            if (variant == MatchedConfiguration::FixedBPlusTree || variant == MatchedConfiguration::FixedPGM)
                CHECK(result.migrations.empty());
        }
    }
}

void test_controlled_directions_and_forced_rebuild() {
    const auto trace = generate_matched_trace(16, {16,16,16}, 7);
    for (auto source : {IndexChoice::BPlusTree, IndexChoice::PGM}) {
        for (std::size_t clients : {1U, 4U}) {
            for (auto variant : {MatchedConfiguration::OnlineAdaptive, MatchedConfiguration::ForcedSynchronous}) {
                auto options = config(variant, clients);
                options.initial_family = source;
                options.mode = MatchedMode::Controlled;
                const auto result = ChangingWorkloadExperiment::run_matched(trace, options);
                correct(result, trace);
                CHECK(result.forced_trigger_applied && result.start_requests == 1);
                CHECK(result.decisions.empty());
                CHECK(result.migrations.size() == 1);
                const auto& migration = result.migrations.front();
                CHECK(migration.state == MigrationState::Completed);
                CHECK(migration.source == source);
                CHECK(migration.target == (source == IndexChoice::PGM ? IndexChoice::BPlusTree : IndexChoice::PGM));
                CHECK(migration.start_operation_id == 4);
                CHECK(migration.cutover_operation_id.has_value());
                CHECK(migration.completion_operation_id.has_value());
                CHECK(migration.duration_ns >= 0 && migration.snapshot_ns.value() >= 0 && migration.build_ns.value() >= 0);
                if (variant == MatchedConfiguration::OnlineAdaptive) {
                    CHECK(!migration.boundary_ids_exact);
                    CHECK(migration.snapshot_sequence.has_value() && migration.cutover_sequence.has_value());
                    CHECK(migration.replayed_mutations.has_value() && migration.replay_batches.has_value());
                    CHECK(migration.maximum_backlog.has_value() && migration.drain_ns.has_value());
                } else {
                    CHECK(migration.boundary_ids_exact);
                    CHECK(!migration.replayed_mutations);
                    CHECK(result.latency.maximum_nanoseconds >= migration.duration_ns);
                }
            }
        }
    }
}

void test_workload_decision_history() {
    const auto trace = generate_matched_trace(16, {16,16,16}, 17);
    for (std::size_t clients : {1U, 4U}) {
        const auto result = ChangingWorkloadExperiment::run_matched(trace, config(MatchedConfiguration::OnlineAdaptive, clients));
        correct(result, trace);
        CHECK(result.decisions.size() == trace.operations.size() / 4);
        CHECK(result.decisions.front().action == OnlineMigrationAction::StartMigration);
        CHECK(result.decisions.front().recommendation == OnlineFamilyRecommendation::PGM);
        for (std::size_t window = 0; window < result.decisions.size(); ++window) {
            const auto& event = result.decisions[window];
            CHECK(event.window_number == window + 1 && event.operation_number == (window + 1) * 4);
            CHECK(event.workload.total_operations == 4);
            CHECK(!event.reason.empty());
        }
    }
}

void test_reversal_before_completion_and_teardown() {
    std::mutex mutex;
    std::condition_variable changed;
    bool released = false;
    std::atomic<bool> partial_build{false};
    const auto trace = generate_matched_trace(600, {8,8,8}, 5);
    auto options = config(MatchedConfiguration::OnlineAdaptive, 4);
    options.migration.on_build_progress = [&](std::size_t count) {
        if (count > 0 && count < 600 && !partial_build.exchange(true)) {
            std::unique_lock<std::mutex> lock(mutex);
            changed.notify_all();
            CHECK(changed.wait_for(lock, 5s, [&] { return released; }));
        }
    };
    // Ensure partial construction is reached before the reversal phase. This is
    // a test fixture handshake, not a production phase wait or policy adjustment.
    options.controller.on_before_action = [&](OnlineMigrationAction action) {
        if (action == OnlineMigrationAction::RequestCancellation) {
            // The worker may still be copying the snapshot: wait for actual build
            // progress outside index locks before allowing cancellation to proceed.
            std::unique_lock<std::mutex> lock(mutex);
            CHECK(changed.wait_for(lock, 5s, [&] { return partial_build.load(); }));
        }
    };
    options.on_foreground_complete = [&] {
        std::lock_guard<std::mutex> lock(mutex);
        released = true;
        changed.notify_all();
    };
    const auto result = ChangingWorkloadExperiment::run_matched(trace, options);
    correct(result, trace);
    CHECK(partial_build.load());
    CHECK(result.cancellation_requests == 1);
    CHECK(result.migrations.size() == 1);
    CHECK(result.migrations.front().state == MigrationState::Cancelled);
    CHECK(!result.migrations.front().cutover_operation_id);
    CHECK(result.migrations.front().completion_operation_id.has_value());
    CHECK(result.teardown_complete);
}

std::vector<std::string> parse_row(const std::string& row) {
    std::vector<std::string> cells;
    std::string value;
    bool quoted = false;
    for (std::size_t position = 0; position < row.size(); ++position) {
        const char character = row[position];
        if (character == '"') {
            if (quoted && position + 1 < row.size() && row[position + 1] == '"') { value += '"'; ++position; }
            else quoted = !quoted;
        } else if (character == ',' && !quoted) { cells.push_back(value); value.clear(); }
        else value += character;
    }
    CHECK(!quoted);
    cells.push_back(value);
    return cells;
}

void test_csv_schemas_and_no_overwrite() {
    const auto trace = generate_matched_trace(8, {8,8,8}, 99);
    auto options = config(MatchedConfiguration::OnlineAdaptive, 1);
    options.run_id = "schema,\"run\"";
    const auto result = ChangingWorkloadExperiment::run_matched(trace, options);
    const auto directory = std::filesystem::path("matched_csv_test_" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    BenchmarkReporter::write_matched_csv(directory.string(), {result});
    const std::array<std::pair<const char*, const char*>, 4> files{{
        {"run_summary.csv","ExactReferenceEqual"}, {"latency_summary.csv","P99Ns"},
        {"migration_events.csv","ReplayedMutations"}, {"controller_decisions.csv","Recommendation"}}};
    for (const auto& file : files) {
        std::ifstream input(directory / file.first);
        std::string line;
        CHECK(static_cast<bool>(std::getline(input, line)));
        CHECK(line.find(file.second) != std::string::npos);
        CHECK(line.find("SnapshotBatchSize,ReplayBatchSize,MaximumPendingMutations,MigrationTimeoutMs") != std::string::npos);
        const auto header = parse_row(line);
        CHECK(header[0] == "SchemaVersion" && header[1] == "RunId");
        std::size_t rows = 0;
        while (std::getline(input, line)) {
            const auto fields = parse_row(line);
            CHECK(fields.size() == header.size());
            CHECK(fields[1] == options.run_id);
            CHECK(fields[2] == "OnlineAdaptiveCore");
            ++rows;
        }
        CHECK(rows > 0);
    }
    bool rejected = false;
    try { BenchmarkReporter::write_matched_csv(directory.string(), {result}); }
    catch (const std::runtime_error&) { rejected = true; }
    CHECK(rejected);
}

void test_latency_quantiles_and_input_validation() {
    const auto summary = BenchmarkRunner::summarize_latencies({50,10,40,20,30});
    CHECK(summary.samples == 5 && summary.average_nanoseconds == 30);
    CHECK(summary.p50_nanoseconds == 30 && summary.p95_nanoseconds == 50 && summary.p99_nanoseconds == 50);
    CHECK(BenchmarkRunner::summarize_latencies({}).samples == 0);
    bool rejected = false;
    try { BenchmarkRunner::summarize_latencies({-1}); } catch (const std::invalid_argument&) { rejected = true; }
    CHECK(rejected);
    CHECK(generate_matched_trace(8, {8,8,8}, 1).fingerprint == generate_matched_trace(8, {8,8,8}, 1).fingerprint);
    CHECK(generate_matched_trace(8, {8,8,8}, 1).fingerprint != generate_matched_trace(8, {8,8,8}, 2).fingerprint);
    const auto trace = conflicting_trace();
    auto options = config(MatchedConfiguration::OnlineAdaptive, 0);
    rejected = false;
    try { ChangingWorkloadExperiment::run_matched(trace, options); } catch (const std::invalid_argument&) { rejected = true; }
    CHECK(rejected);
    auto empty_initial = trace;
    empty_initial.initial_entries.clear();
    options.clients = 1;
    rejected = false;
    try { ChangingWorkloadExperiment::run_matched(empty_initial, options); } catch (const std::invalid_argument&) { rejected = true; }
    CHECK(rejected);
}

void test_foreground_failure_joins_clients_and_worker() {
    const auto trace = conflicting_trace();
    auto options = config(MatchedConfiguration::OnlineAdaptive, 4);
    options.mode = MatchedMode::Controlled;
    options.controlled_start_after = 0;
    std::atomic<unsigned> inserts{0}, cleanup_calls{0};
    options.migration.on_before_insert_gate = [&] {
        if (++inserts > trace.initial_entries.size()) throw std::runtime_error("injected foreground failure");
    };
    options.on_foreground_complete = [&] { ++cleanup_calls; };
    bool rejected = false;
    try { ChangingWorkloadExperiment::run_matched(trace, options); }
    catch (const std::runtime_error& error) { rejected = std::string(error.what()) == "injected foreground failure"; }
    CHECK(rejected && cleanup_calls.load() == 1);
    const auto recovered = ChangingWorkloadExperiment::run_matched(trace, config(MatchedConfiguration::OnlineAdaptive, 4));
    correct(recovered, trace);
}

int main() {
    test_prepared_trace_and_all_four_configurations();
    test_controlled_directions_and_forced_rebuild();
    test_workload_decision_history();
    test_reversal_before_completion_and_teardown();
    test_csv_schemas_and_no_overwrite();
    test_latency_quantiles_and_input_validation();
    test_foreground_failure_joins_clients_and_worker();
}
