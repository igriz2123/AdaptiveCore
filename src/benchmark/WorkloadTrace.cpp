#include "WorkloadTrace.h"
#include "DatasetGenerator.h"

#include <limits>
#include <random>
#include <set>
#include <stdexcept>
#include <utility>

namespace {
void hash_number(std::uint64_t& hash, std::uint64_t value) {
    for (unsigned byte = 0; byte < 8; ++byte) {
        hash ^= (value >> (byte * 8)) & 255U;
        hash *= 1099511628211ULL;
    }
}
void hash_string(std::uint64_t& hash, const std::string& value) {
    hash_number(hash, value.size());
    for (unsigned char byte : value) { hash ^= byte; hash *= 1099511628211ULL; }
}
}

WorkloadTrace prepare_workload_trace(std::vector<Index::Entry> initial,
                                     std::vector<TraceOperation> operations,
                                     std::uint32_t seed) {
    if (initial.empty() || operations.empty()) throw std::invalid_argument("Trace and initial data must be nonempty");
    WorkloadTrace trace;
    trace.seed = seed;
    trace.initial_entries = std::move(initial);
    trace.operations = std::move(operations);
    trace.fingerprint = 14695981039346656037ULL;
    hash_number(trace.fingerprint, seed);
    hash_number(trace.fingerprint, trace.initial_entries.size());
    for (const auto& entry : trace.initial_entries) {
        if (!trace.final_reference.emplace(entry).second) throw std::invalid_argument("Duplicate initial key");
        hash_number(trace.fingerprint, static_cast<std::uint32_t>(entry.first));
        hash_string(trace.fingerprint, entry.second);
    }
    hash_number(trace.fingerprint, trace.operations.size());
    std::set<int> deleted_keys;
    for (std::size_t position = 0; position < trace.operations.size(); ++position) {
        const auto& operation = trace.operations[position];
        if (operation.id != position + 1 || operation.phase_id == 0 ||
            (!trace.phases.empty() && operation.phase_id < trace.phases.back().number))
            throw std::invalid_argument("Operation IDs must be contiguous and phases ordered");
        if (trace.phases.empty() || trace.phases.back().number != operation.phase_id)
            trace.phases.push_back({operation.phase_id, "Phase" + std::to_string(operation.phase_id), position, position});
        trace.phases.back().end_operation = position + 1;
        const auto& request = operation.request;
        TraceExpected expected;
        switch (request.operation) {
        case OperationType::Insert:
            if (trace.final_reference.count(request.key)) ++trace.existing_key_updates;
            else { ++trace.new_key_inserts; if (deleted_keys.erase(request.key)) ++trace.reinsert_after_delete; }
            trace.final_reference[request.key] = request.value; break;
        case OperationType::Delete:
            expected.deleted = trace.final_reference.erase(request.key) != 0;
            if (expected.deleted) { ++trace.successful_deletes; deleted_keys.insert(request.key); }
            break;
        case OperationType::PointLookup: {
            const auto found = trace.final_reference.find(request.key);
            if (found != trace.final_reference.end()) expected.point_value = found->second;
            break;
        }
        case OperationType::RangeQuery:
            if (request.key <= request.upper_key)
                for (auto it = trace.final_reference.lower_bound(request.key);
                     it != trace.final_reference.end() && it->first <= request.upper_key; ++it)
                    expected.range_entries.push_back(*it);
            break;
        default: throw std::invalid_argument("Unknown trace operation");
        }
        trace.expected.push_back(std::move(expected));
        hash_number(trace.fingerprint, operation.id);
        hash_number(trace.fingerprint, operation.phase_id);
        hash_number(trace.fingerprint, static_cast<unsigned>(request.operation));
        hash_number(trace.fingerprint, static_cast<std::uint32_t>(request.key));
        hash_number(trace.fingerprint, static_cast<std::uint32_t>(request.upper_key));
        hash_string(trace.fingerprint, request.value);
    }
    return trace;
}

WorkloadTrace generate_matched_trace(std::size_t initial_count,
                                     const std::array<std::size_t, 3>& phase_lengths,
                                     std::uint32_t seed) {
    if (initial_count == 0 || initial_count > static_cast<std::size_t>(std::numeric_limits<int>::max() / 4))
        throw std::invalid_argument("Initial count exceeds supported key range");
    std::vector<Index::Entry> initial;
    for (int key : DatasetGenerator::generate_sequential(initial_count))
        initial.emplace_back(key, "initial-" + std::to_string(key));
    std::mt19937 generator(seed);
    std::vector<TraceOperation> operations;
    for (std::size_t phase = 0; phase < phase_lengths.size(); ++phase) {
        if (phase_lengths[phase] == 0 || phase_lengths[phase] > operations.max_size() - operations.size())
            throw std::invalid_argument("Phase length must be positive and fit trace storage");
        for (std::size_t offset = 0; offset < phase_lengths[phase]; ++offset) {
            const auto type = phase == 1
                ? std::array<OperationType, 4>{OperationType::Insert, OperationType::Delete,
                                              OperationType::RangeQuery, OperationType::PointLookup}[offset % 4]
                : OperationType::PointLookup;
            const int key = static_cast<int>(generator() % (initial_count * 2));
            operations.push_back({operations.size() + 1, phase + 1,
                {type, key, key + 3, "update-" + std::to_string(operations.size() + 1)}});
        }
    }
    auto trace = prepare_workload_trace(std::move(initial), std::move(operations), seed);
    trace.generator = "PointUpdatePointV1";
    trace.phases[0].name = "PointHeavy";
    trace.phases[1].name = "UpdateRangeHeavy";
    trace.phases[2].name = "PointHeavyAgain";
    return trace;
}
