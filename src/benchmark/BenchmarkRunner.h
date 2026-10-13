#pragma once

#include "../index/Index.h"

#include <chrono>
#include <cstdint>
#include <cstddef>
#include <functional>
#include <string>
#include <utility>
#include <vector>

struct BenchmarkResult {
    std::string operation_name;
    std::size_t operation_count;
    std::chrono::nanoseconds total_elapsed;
    std::chrono::nanoseconds average_elapsed_per_operation;
};

struct LatencySummary {
    std::size_t samples = 0;
    double average_nanoseconds = 0;
    std::int64_t p50_nanoseconds = 0;
    std::int64_t p95_nanoseconds = 0;
    std::int64_t p99_nanoseconds = 0;
    std::int64_t maximum_nanoseconds = 0;
};

class BenchmarkRunner {
public:
    static LatencySummary summarize_latencies(const std::vector<std::int64_t>& samples);
    using RangeQuery = std::pair<int, int>;

    BenchmarkResult run_insert(
        Index& index,
        const std::vector<Index::Entry>& entries) const;

    BenchmarkResult run_point_lookup(Index& index,
                                     const std::vector<int>& keys) const;

    BenchmarkResult run_range_query(
        Index& index,
        const std::vector<RangeQuery>& queries) const;

    BenchmarkResult run_delete(Index& index,
                               const std::vector<int>& keys) const;

    BenchmarkResult run_custom(const std::string& operation_name,
                               std::size_t operation_count,
                               const std::function<void()>& operation) const;
};
