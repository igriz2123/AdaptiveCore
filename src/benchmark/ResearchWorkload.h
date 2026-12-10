#pragma once
#include "WorkloadTrace.h"
#include <array>

// All fractions are integer basis points. The six operation weights sum to 10000.
// Successful mutations = absent-key insert + existing-key overwrite + live delete.
struct ResearchWorkloadSpec {
    std::size_t initial_population = 1024, total_operations = 8000, clients = 1;
    double offered_ops_per_second = 10000;
    unsigned point_read_bps = 2000, range_bps = 0;
    unsigned new_insert_bps = 1000, overwrite_bps = 6000, delete_bps = 1000, failed_delete_bps = 0;
    unsigned point_hit_bps = 9500, range_selectivity_bps = 100;
    std::size_t value_bytes = 32;
    std::uint32_t seed = 2026;
    bool reuse_deleted_keys = true;
    bool hot_keys = false;
    std::size_t switch_key_selection_at = 0; // One-based first operation with the other distribution.
    std::vector<int> dataset_keys;
    std::size_t prefix_operations = 0;
    std::array<unsigned,6> prefix_bps{2000,0,1000,6000,1000,0};
    std::vector<std::pair<std::size_t, std::array<unsigned, 6>>> phases;
};
struct ResearchWorkload {
    ResearchWorkloadSpec spec;
    WorkloadTrace trace;
    std::array<std::size_t,6> operation_counts{};
    std::size_t point_hits = 0, point_misses = 0, peak_population = 0;
};
void validate_research_workload(const ResearchWorkloadSpec&);
std::vector<int> load_research_keys(const std::string& path, std::size_t expected_count);
ResearchWorkload generate_research_workload(const ResearchWorkloadSpec&);
void write_research_workload_metadata(const std::string& directory, const ResearchWorkload&);
