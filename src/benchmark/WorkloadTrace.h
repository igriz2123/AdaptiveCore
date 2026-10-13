#pragma once

#include "ChangingWorkloadExperiment.h"

#include <map>

struct TraceOperation {
    std::size_t id; // One-based, contiguous, immutable replay identity.
    std::size_t phase_id;
    ChangingWorkloadRequest request;
};

struct TraceExpected {
    std::optional<std::string> point_value;
    bool deleted = false;
    std::vector<Index::Entry> range_entries;
};

struct WorkloadTrace {
    std::uint32_t seed = 0;
    std::string generator = "PreparedTrace";
    std::vector<Index::Entry> initial_entries;
    std::vector<TraceOperation> operations;
    std::vector<ChangingWorkloadPhase> phases;
    std::vector<TraceExpected> expected;
    std::map<int, std::string> final_reference;
    std::uint64_t fingerprint = 0;
    std::size_t new_key_inserts = 0, existing_key_updates = 0, successful_deletes = 0, reinsert_after_delete = 0;
};

// Preparation validates identity/phase order and builds all expectations before
// any configuration runs. Fingerprint is portable FNV-1a identity, not cryptography.
WorkloadTrace prepare_workload_trace(std::vector<Index::Entry> initial,
                                     std::vector<TraceOperation> operations,
                                     std::uint32_t seed);
WorkloadTrace generate_matched_trace(std::size_t initial_count,
                                     const std::array<std::size_t, 3>& phase_lengths,
                                     std::uint32_t seed);
