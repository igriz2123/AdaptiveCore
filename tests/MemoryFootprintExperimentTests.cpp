#include "../src/benchmark/MemoryFootprintExperiment.h"

#include "TestCheck.h"
#include <fstream>
#include <string>

void test_memory_experiment_shape() {
    const auto records = MemoryFootprintExperiment::run();
    CHECK(records.size() == 32);

    for (const auto& record : records) {
        CHECK(record.dataset_size == 1000 || record.dataset_size == 5000 ||
               record.dataset_size == 10000 || record.dataset_size == 50000);
        CHECK(record.dataset == "Sequential" || record.dataset == "Random");
        CHECK(record.index == "HashIndex" || record.index == "BPlusTree" ||
               record.index == "PGMIndex" || record.index == "AdaptiveIndex");
        CHECK(record.operation_count == record.dataset_size);
        CHECK(record.total_nanoseconds >= 0);
        CHECK(record.average_nanoseconds >= 0);
        CHECK(record.logical_payload_bytes > 0);
        CHECK(record.index_object_bytes > 0);
        CHECK(record.tracked_allocation_bytes >= 0);
        CHECK(record.peak_tracked_allocation_bytes >=
               record.tracked_allocation_bytes);
        CHECK(record.total_footprint_bytes >= record.index_object_bytes);
    }
}

void test_memory_csv_header() {
    const auto records = MemoryFootprintExperiment::run();
    const std::string path = "memory_footprint_test.csv";
    MemoryFootprintExperiment::write_csv(path, records);

    std::ifstream input(path);
    std::string header;
    std::getline(input, header);
    CHECK(header.find("DatasetSize,Dataset,Index,Operation,OperationCount") ==
           0);
    CHECK(header.find("LogicalPayloadBytes") != std::string::npos);
    CHECK(header.find("TrackedAllocationBytes") != std::string::npos);
    CHECK(header.find("TotalFootprintBytes") != std::string::npos);
}

int main() {
    test_memory_experiment_shape();
    test_memory_csv_header();
    return 0;
}
