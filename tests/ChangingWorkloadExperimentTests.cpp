#include "../src/adaptive/AdaptiveIndex.h"
#include "../src/benchmark/ChangingWorkloadExperiment.h"

#include <algorithm>
#include "TestCheck.h"
#include <cmath>
#include <fstream>
#include <string>
#include <vector>

// Current fields are unquoted. Preserve empty fields, including the last one.
std::vector<std::string> split_csv_row(const std::string& row) {
    std::vector<std::string> fields;
    std::size_t begin = 0;
    while (true) {
        const auto end = row.find(',', begin);
        fields.push_back(row.substr(begin, end == std::string::npos
                                               ? end : end - begin));
        if (end == std::string::npos) return fields;
        begin = end + 1;
    }
}

void test_phase_boundaries() {
    ChangingWorkloadConfig config;
    config.phase_lengths = {{2, 3, 4, 5, 6}};
    const auto phases = ChangingWorkloadExperiment::make_phases(config);
    CHECK(phases.size() == 5);
    CHECK(phases[0].begin_operation == 0);
    CHECK(phases[0].end_operation == 2);
    CHECK(phases[1].begin_operation == 2);
    CHECK(phases[1].end_operation == 5);
    CHECK(phases[4].begin_operation == 14);
    CHECK(phases[4].end_operation == 20);
}

void test_request_generation_is_deterministic() {
    ChangingWorkloadConfig config;
    config.phase_lengths = {{3, 3, 3, 3, 3}};
    config.seed = 1234;
    const auto first = ChangingWorkloadExperiment::generate_requests(config);
    const auto second = ChangingWorkloadExperiment::generate_requests(config);
    CHECK(first.size() == 15);
    CHECK(first.size() == second.size());
    for (std::size_t index = 0; index < first.size(); ++index) {
        CHECK(first[index].operation == second[index].operation);
        CHECK(first[index].key == second[index].key);
        CHECK(first[index].upper_key == second[index].upper_key);
        CHECK(first[index].value == second[index].value);
    }
}

void test_fixed_indexes_remain_fixed() {
    ChangingWorkloadConfig config;
    config.phase_lengths = {{8, 8, 8, 8, 8}};
    const auto records = ChangingWorkloadExperiment::run(config);
    for (const auto& record : records) {
        if (record.record_type == "Summary" &&
            (record.system == "BPlusTree" || record.system == "PGMIndex")) {
            CHECK(record.switch_count == 0);
        }
    }
}

void test_experiment_measurements_are_deterministic() {
    ChangingWorkloadConfig config;
    config.phase_lengths = {{8, 8, 8, 8, 8}};
    const auto first = ChangingWorkloadExperiment::run(config);
    const auto second = ChangingWorkloadExperiment::run(config);
    CHECK(first.size() == second.size());
    for (std::size_t index = 0; index < first.size(); ++index) {
        CHECK(first[index].record_type == second[index].record_type);
        CHECK(first[index].phase == second[index].phase);
        CHECK(first[index].system == second[index].system);
        CHECK(first[index].operation_count == second[index].operation_count);
        CHECK(first[index].insert_ratio == second[index].insert_ratio);
        CHECK(first[index].point_lookup_ratio == second[index].point_lookup_ratio);
        CHECK(first[index].range_query_ratio == second[index].range_query_ratio);
        CHECK(first[index].delete_ratio == second[index].delete_ratio);
        CHECK(first[index].observed_key_count == second[index].observed_key_count);
        CHECK(first[index].distinct_key_count == second[index].distinct_key_count);
        CHECK(first[index].key_span == second[index].key_span);
        CHECK(first[index].key_concentration == second[index].key_concentration);
    }
}

void test_adaptive_switch_events() {
    AdaptiveIndex index(4, 0);
    for (int key = 0; key < 4; ++key) {
        index.find(key);
    }
    for (int key = 0; key < 4; ++key) {
        index.range(0, 3);
    }

    const auto events = index.switch_events();
    CHECK(index.switch_count() == 2);
    CHECK(events[0].operation_number == 4);
    CHECK(events[0].window_number == 1);
    CHECK(events[0].old_choice == IndexChoice::Hash);
    CHECK(events[0].new_choice == IndexChoice::PGM);
    CHECK(events[1].operation_number == 8);
    CHECK(events[1].window_number == 2);
    CHECK(events[1].old_choice == IndexChoice::PGM);
    CHECK(events[1].new_choice == IndexChoice::BPlusTree);
    CHECK(events[0].duration.count() >= 0);
    CHECK(events[1].duration.count() >= 0);
}

void test_csv_output() {
    ChangingWorkloadConfig config;
    config.phase_lengths = {{64, 64, 64, 64, 64}};
    config.operation_window = 16;
    config.minimum_windows_between_switches = 0;
    const auto records = ChangingWorkloadExperiment::run(config);
    const std::string path = "changing_workload_test.csv";
    ChangingWorkloadExperiment::write_csv(path, records);

    std::ifstream input(path);
    std::string header;
    const bool has_header = static_cast<bool>(std::getline(input, header));
    CHECK(has_header);
    const std::string expected_header =
        "RecordType,Phase,PhaseName,PhaseBeginOperation,PhaseEndOperation,System,ActiveIndex,OperationCount,"
        "TotalNanoseconds,AverageNanoseconds,SwitchCount,SwitchOperationNumber,SwitchFrom,SwitchTo,"
        "SwitchDurationNanoseconds,InsertRatio,PointLookupRatio,RangeQueryRatio,DeleteRatio,SwitchWindowNumber,"
        "ObservedKeyCount,DistinctKeyCount,MinimumKey,MaximumKey,KeySpan,KeyMean,KeyVariance,KeyMonotonicity,KeyConcentration,"
        "MeasuredOperation,PhaseChangeOperation,DetectionOperation,DetectionDelayOperations,PreSwitchAverageNanoseconds,"
        "PostSwitchAverageNanoseconds,LatencyChangePercent,SwitchOverheadPercent,TotalSwitches,FalseSwitchCount,"
        "FalseSwitchRate,OperationsPerSecond,AdaptiveVsBPlusPercent,AdaptiveVsPGMPercent,FalseSwitch";
    CHECK(header == expected_header);
    const auto columns = split_csv_row(header);
    CHECK(columns.size() == 44);
    std::string row;
    std::size_t summaries = 0;
    std::size_t updates = 0;
    std::size_t switches = 0;
    for (const auto& record : records) {
        const bool has_row = static_cast<bool>(std::getline(input, row));
        CHECK(has_row);
        const auto fields = split_csv_row(row);
        CHECK(fields.size() == columns.size());
        CHECK(fields[0] == record.record_type);
        CHECK(fields[1] == std::to_string(record.phase));
        CHECK(fields[2] == record.phase_name);
        CHECK(fields[3] == std::to_string(record.phase_begin_operation));
        CHECK(fields[4] == std::to_string(record.phase_end_operation));
        CHECK(fields[5] == record.system);
        CHECK(fields[6] == record.active_index);
        CHECK(fields[7] == std::to_string(record.operation_count));
        CHECK(fields[8] == std::to_string(record.total_nanoseconds));
        CHECK(fields[9] == std::to_string(record.average_nanoseconds));
        CHECK(fields[11] == std::to_string(record.switch_operation_number));
        CHECK(fields[12] == record.switch_from);
        CHECK(fields[13] == record.switch_to);
        CHECK(fields[29] == record.measured_operation);
        CHECK(fields[32] == (record.detection_delay_operations
                                ? std::to_string(*record.detection_delay_operations)
                                : ""));
        CHECK(fields[43] == (record.false_switch
                                ? (*record.false_switch ? "true" : "false")
                                : ""));
        if (record.record_type == "Summary") ++summaries;
        if (record.record_type == "UpdateThroughput") ++updates;
        if (record.record_type == "Switch") ++switches;
    }
    const bool extra_row = static_cast<bool>(std::getline(input, row));
    CHECK(!extra_row);
    CHECK(summaries == 15);
    CHECK(updates == 30);
    CHECK(switches > 0);
}

void test_adaptation_effectiveness_metrics() {
    ChangingWorkloadConfig config;
    config.phase_lengths = {{64, 64, 64, 64, 64}};
    config.operation_window = 16;
    config.minimum_windows_between_switches = 0;
    config.switch_evaluation_window = 8;
    const auto records = ChangingWorkloadExperiment::run(config);

    std::size_t summaries = 0;
    std::size_t update_records = 0;
    std::size_t switches = 0;
    for (const auto& record : records) {
        if (record.record_type == "Summary") {
            ++summaries;
            if (record.system == "AdaptiveIndex" && record.phase > 1) {
                CHECK(record.phase_change_operation.has_value());
                CHECK(record.detection_operation.has_value());
                CHECK(record.detection_delay_operations.has_value());
                CHECK(*record.detection_operation > *record.phase_change_operation);
                CHECK(*record.detection_delay_operations >= config.operation_window);
                CHECK(*record.detection_delay_operations >= 0);
                CHECK(record.total_switches.has_value());
                CHECK(record.false_switch_count.has_value());
                CHECK(record.false_switch_rate.has_value());
                CHECK(*record.false_switch_rate >= 0.0);
                CHECK(*record.false_switch_rate <= 1.0);
                CHECK(record.adaptive_vs_bplus_percent.has_value());
                CHECK(record.adaptive_vs_pgm_percent.has_value());
            }
        } else if (record.record_type == "UpdateThroughput") {
            ++update_records;
            CHECK(record.measured_operation == "Insert" ||
                   record.measured_operation == "Delete");
            if (record.operation_count == 0) {
                CHECK(!record.operations_per_second.has_value());
            } else {
                CHECK(record.operations_per_second.has_value());
                CHECK(*record.operations_per_second > 0.0);
                const auto expected = static_cast<double>(record.operation_count) *
                                      1'000'000'000.0 / record.total_nanoseconds;
                CHECK(std::abs(*record.operations_per_second - expected) < 1e-6);
            }
        } else if (record.record_type == "Switch") {
            ++switches;
            CHECK(!record.switch_from.empty());
            CHECK(!record.switch_to.empty());
            CHECK(record.pre_switch_average_nanoseconds.has_value());
            // A switch on the final request has no subsequent latency window.
            const auto total_operations = ChangingWorkloadExperiment::make_phases(config).back().end_operation;
            const bool has_following_requests = record.switch_operation_number < total_operations;
            CHECK(record.post_switch_average_nanoseconds.has_value() == has_following_requests);
            if (!has_following_requests) {
                CHECK(!record.latency_change_percent.has_value());
                CHECK(!record.switch_overhead_percent.has_value());
            }
            CHECK(record.false_switch.has_value());
        }
    }
    CHECK(summaries == 15);
    CHECK(update_records == 30);
    CHECK(switches > 0);
    CHECK(records.size() == summaries + update_records + switches);
}

int main() {
    test_phase_boundaries();
    test_request_generation_is_deterministic();
    test_fixed_indexes_remain_fixed();
    test_experiment_measurements_are_deterministic();
    test_adaptive_switch_events();
    test_csv_output();
    test_adaptation_effectiveness_metrics();
    return 0;
}
