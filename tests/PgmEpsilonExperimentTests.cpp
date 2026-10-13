#include "../src/benchmark/PgmEpsilonExperiment.h"
#include "../src/index/PGMIndex.h"

#include "TestCheck.h"
#include <cmath>
#include <fstream>
#include <string>

void test_pgm_diagnostic_metrics() {
    PGMIndex index(1);
    index.bulk_load({{0, "zero"}, {1, "one"}, {2, "two"}, {100, "hundred"}});

    CHECK(index.error_bound() == 1);
    CHECK(index.segment_count() == index.segments().size());
    CHECK(index.segment_count() == 2);
    CHECK(index.average_prediction_error() >= 0.0);
    CHECK(index.max_prediction_error() >= index.average_prediction_error());
    CHECK(index.model_memory_bytes() ==
           index.segment_count() * sizeof(PGMIndex::PiecewiseLinearSegment));
}

void test_epsilon_experiment_shape_and_determinism() {
    const auto first = PgmEpsilonExperiment::run();
    const auto second = PgmEpsilonExperiment::run();
    CHECK(first.size() == 84);
    CHECK(second.size() == first.size());

    for (std::size_t index = 0; index < first.size(); ++index) {
        CHECK(first[index].dataset_size == second[index].dataset_size);
        CHECK(first[index].dataset == second[index].dataset);
        CHECK(first[index].epsilon == second[index].epsilon);
        CHECK(first[index].operation == second[index].operation);
        CHECK(first[index].operation_count == second[index].operation_count);
        CHECK(first[index].segment_count == second[index].segment_count);
        CHECK(first[index].model_memory_bytes == second[index].model_memory_bytes);
        CHECK(first[index].average_prediction_error ==
               second[index].average_prediction_error);
        CHECK(first[index].max_prediction_error ==
               second[index].max_prediction_error);
        CHECK(first[index].bulk_load_nanoseconds >= 0);
        CHECK(first[index].total_nanoseconds >= 0);
        CHECK(std::isfinite(first[index].average_prediction_error));
        CHECK(std::isfinite(first[index].max_prediction_error));
    }

    for (std::size_t index = 0; index < first.size(); index += 2) {
        CHECK(first[index].operation == "BulkLoad");
        CHECK(first[index].operation_count == first[index].dataset_size);
        CHECK(first[index + 1].operation == "PointLookup");
        CHECK(first[index + 1].operation_count == first[index].dataset_size);
        CHECK(first[index].epsilon >= 1);
        CHECK(first[index].epsilon <= 64);
    }
}

void test_epsilon_csv_header() {
    const auto records = PgmEpsilonExperiment::run();
    const std::string path = "pgm_epsilon_test.csv";
    PgmEpsilonExperiment::write_csv(path, records);

    std::ifstream input(path);
    std::string header;
    std::getline(input, header);
    CHECK(header.find("DatasetSize,Dataset,Epsilon,Index,Operation") == 0);
    CHECK(header.find("SegmentCount") != std::string::npos);
    CHECK(header.find("AveragePredictionError") != std::string::npos);
    CHECK(header.find("ModelMemoryBytes") != std::string::npos);
}

int main() {
    test_pgm_diagnostic_metrics();
    test_epsilon_experiment_shape_and_determinism();
    test_epsilon_csv_header();
    return 0;
}
