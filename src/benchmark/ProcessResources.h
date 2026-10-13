#pragma once
#include <cstdint>
#include <optional>
#include <string>

struct ProcessResourceSample {
    std::optional<std::uint64_t> working_set_bytes, peak_working_set_bytes;
    std::optional<double> cpu_user_ms, cpu_system_ms;
    std::string status;
    std::optional<std::uint64_t> private_commit_bytes;
};
// force_unsupported exercises the unavailable contract without inventing values.
ProcessResourceSample sample_process_resources(bool force_unsupported = false);

struct RunResources {
    std::optional<double> cpu_user_ms, cpu_system_ms, cpu_total_ms;
    std::optional<std::uint64_t> working_set_start_bytes, working_set_end_bytes, peak_working_set_bytes;
    std::string status = "disabled";
    std::optional<std::uint64_t> private_commit_start_bytes, private_commit_end_bytes;
};
RunResources resource_difference(const ProcessResourceSample& start, const ProcessResourceSample& end);
