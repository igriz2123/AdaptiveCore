#include "ResearchMeasurement.h"
#include "../index/BPlusTree.h"
#include "../index/PGMIndex.h"
#include <limits>
#include <memory>
#include <mutex>
#include <stdexcept>

namespace {
using Clock = std::chrono::steady_clock;
std::int64_t ns(Clock::time_point begin) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - begin).count();
}
MatchedRunResult direct(const WorkloadTrace& trace, const MatchedExperimentConfig& config) {
    if (config.clients != 1 || (config.configuration != MatchedConfiguration::FixedBPlusTree &&
        config.configuration != MatchedConfiguration::FixedPGM))
        throw std::invalid_argument("Direct calibration supports one client and a fixed backend only");
    MatchedRunResult result;
    result.config = config; result.seed = trace.seed; result.trace_fingerprint = trace.fingerprint;
    result.trace_generator = trace.generator; result.initial_entries = trace.initial_entries.size();
    result.total_operations = trace.operations.size();
    result.actual_initial_family = config.configuration == MatchedConfiguration::FixedPGM ? IndexChoice::PGM : IndexChoice::BPlusTree;
    for (const auto& phase : trace.phases) result.phase_operation_counts.push_back(phase.end_operation - phase.begin_operation);
    result.latency_samples.resize(result.total_operations);
    result.execution_counts.resize(result.total_operations);
    const auto initialization = Clock::now();
    std::unique_ptr<Index> index;
    if (result.actual_initial_family == IndexChoice::PGM) index = std::make_unique<PGMIndex>(config.migration.pgm_error_bound);
    else index = std::make_unique<BPlusTree>(config.migration.bplus_tree_order);
    for (const auto& entry : trace.initial_entries) index->insert(entry.first, entry.second);
    if (result.actual_initial_family == IndexChoice::PGM) index->find(trace.initial_entries.front().first);
    result.initialization_ns = ns(initialization);
    const auto pgm_initial_count = result.actual_initial_family == IndexChoice::PGM
        ? static_cast<PGMIndex*>(index.get())->model_rebuild_count_for_testing() : 0;
    std::mutex mutex; // Same backend admission lock as the checked fixed facade.
    const auto started = Clock::now();
    for (std::size_t position = 0; position < trace.operations.size(); ++position) {
        const auto begin = Clock::now();
        {
            std::lock_guard<std::mutex> lock(mutex);
            const auto& request = trace.operations[position].request;
            switch (request.operation) {
            case OperationType::Insert: index->insert(request.key, request.value); break;
            case OperationType::Delete: index->erase(request.key); break;
            case OperationType::PointLookup: index->find(request.key); break;
            case OperationType::RangeQuery: index->range(request.key, request.upper_key); break;
            default: throw std::invalid_argument("Unknown trace operation");
            }
        }
        result.latency_samples[position] = ns(begin);
        ++result.execution_counts[position];
    }
    result.foreground_ns = ns(started);
    const auto validation = Clock::now();
    const auto final = index->range(std::numeric_limits<int>::min(), std::numeric_limits<int>::max());
    const std::vector<Index::Entry> expected(trace.final_reference.begin(), trace.final_reference.end());
    result.exact_reference_equal = final == expected;
    result.logical_mismatch_count = result.exact_reference_equal ? 0 : 1; // Failure indicator, not a lost-write count.
    result.final_key_count = final.size();
    result.final_validation_ns = ns(validation);
    if (result.actual_initial_family == IndexChoice::PGM)
        result.fixed_pgm_foreground_rebuild_count = static_cast<PGMIndex*>(index.get())->model_rebuild_count_for_testing() - pgm_initial_count;
    index.reset();
    result.total_ns = ns(started) - result.final_validation_ns;
    result.latency = BenchmarkRunner::summarize_latencies(result.latency_samples);
    if (result.foreground_ns) result.foreground_operations_per_second = result.total_operations * 1e9 / result.foreground_ns;
    result.teardown_complete = true;
    return result;
}
}
MatchedRunResult run_research_measurement(const WorkloadTrace& trace, const MatchedExperimentConfig& config) {
    if (config.measurement_tier != "direct" && config.measurement_tier != "checked" && config.measurement_tier != "instrumented")
        throw std::invalid_argument("Unknown measurement tier");
    const auto envelope = Clock::now();
    ProcessResourceSample start;
    if (config.measurement_tier == "instrumented") start = sample_process_resources();
    const auto begin = Clock::now();
    auto result = config.measurement_tier == "direct" ? direct(trace, config) : ChangingWorkloadExperiment::run_matched(trace, config);
    result.measured_call_ns = ns(begin);
    result.trace_new_key_inserts = trace.new_key_inserts; result.trace_existing_key_updates = trace.existing_key_updates;
    result.trace_successful_deletes = trace.successful_deletes; result.trace_reinserts = trace.reinsert_after_delete;
    if (config.measurement_tier == "instrumented") result.resources = resource_difference(start, sample_process_resources());
    result.measurement_envelope_ns = ns(envelope);
    return result;
}
