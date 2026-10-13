#include "ProcessResources.h"
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#endif

ProcessResourceSample sample_process_resources(bool force_unsupported) {
    ProcessResourceSample result;
    result.status = "unsupported-platform";
    if (force_unsupported) return result;
#ifdef _WIN32
    result.status = "windows-process-api";
    PROCESS_MEMORY_COUNTERS_EX memory{};
    memory.cb = sizeof(memory);
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory))) {
        result.working_set_bytes = memory.WorkingSetSize;
        result.peak_working_set_bytes = memory.PeakWorkingSetSize;
        result.private_commit_bytes = memory.PrivateUsage;
    } else result.status += ";memory-error=" + std::to_string(GetLastError());
    FILETIME created{}, exited{}, kernel{}, user{};
    if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) {
        const auto ms = [](FILETIME time) {
            const auto ticks = (static_cast<std::uint64_t>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
            return static_cast<double>(ticks) / 10000.0; // FILETIME: 100 ns ticks.
        };
        result.cpu_user_ms = ms(user);
        result.cpu_system_ms = ms(kernel);
    } else result.status += ";cpu-error=" + std::to_string(GetLastError());
#endif
    return result;
}

RunResources resource_difference(const ProcessResourceSample& start, const ProcessResourceSample& end) {
    RunResources result;
    result.status = start.status + "|" + end.status;
    result.working_set_start_bytes = start.working_set_bytes;
    result.working_set_end_bytes = end.working_set_bytes;
    result.peak_working_set_bytes = end.peak_working_set_bytes; // Lifetime peak, never subtract baselines.
    result.private_commit_start_bytes = start.private_commit_bytes;
    result.private_commit_end_bytes = end.private_commit_bytes;
    if (start.cpu_user_ms && end.cpu_user_ms && *end.cpu_user_ms >= *start.cpu_user_ms)
        result.cpu_user_ms = *end.cpu_user_ms - *start.cpu_user_ms;
    if (start.cpu_system_ms && end.cpu_system_ms && *end.cpu_system_ms >= *start.cpu_system_ms)
        result.cpu_system_ms = *end.cpu_system_ms - *start.cpu_system_ms;
    if (result.cpu_user_ms && result.cpu_system_ms) result.cpu_total_ms = *result.cpu_user_ms + *result.cpu_system_ms;
    return result;
}
