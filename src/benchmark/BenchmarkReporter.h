#pragma once

#include "BenchmarkRunner.h"

#include <cstddef>
#include <string>
#include <vector>

struct BenchmarkRecord {
    std::size_t dataset_size;
    std::string index_name;
    std::string dataset_name;
    BenchmarkResult result;
};

struct MatchedRunResult;

class BenchmarkReporter {
public:
    // Separate schemas, written after all foreground execution has finished.
    static void write_matched_csv(const std::string& output_directory,
                                  const std::vector<MatchedRunResult>& runs);
    static void write_csv(const std::string& output_path,
                          const std::vector<BenchmarkRecord>& records);
};
