#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <numeric>

enum class MigrationMemoryComponent : std::size_t {
    Canonical, Active, Candidate, Snapshot, Pending, Detached, Compression, Preserved, Retired, CandidateModel, Count
};

enum class MigrationMemoryEvent : std::size_t {
    Start, Snapshot, Build, Mutation, Detach, Replay, Prepare, Publish, Drain, Reclaim, Cancel, Finish, Count
};

struct MigrationMemoryProfile {
    using Clock = std::chrono::steady_clock;
    using Bytes = std::array<std::size_t, static_cast<std::size_t>(MigrationMemoryComponent::Count)>;
    Bytes current{}, peaks{}, at_combined_peak{};
    std::array<std::size_t, static_cast<std::size_t>(MigrationMemoryEvent::Count)> events{};
    std::size_t simultaneous_peak = 0, incremental_peak = 0, threshold = 0, terminal_release = 0;
    std::chrono::nanoseconds above_threshold{0};
    Clock::time_point last{};

    std::size_t incremental() const {
        return std::accumulate(current.begin() + static_cast<std::size_t>(MigrationMemoryComponent::Candidate),
                               current.end(), std::size_t{0});
    }

    void observe(MigrationMemoryEvent event, const Bytes& bytes, Clock::time_point now) noexcept {
        const auto previous = incremental();
        if (threshold && previous > threshold && last != Clock::time_point{})
            above_threshold += std::chrono::duration_cast<std::chrono::nanoseconds>(now - last);
        last = now;
        current = bytes;
        ++events[static_cast<std::size_t>(event)];
        for (std::size_t n = 0; n < bytes.size(); ++n) peaks[n] = std::max(peaks[n], bytes[n]);
        const auto combined = std::accumulate(bytes.begin(), bytes.end(), std::size_t{0});
        if (combined > simultaneous_peak) {
            simultaneous_peak = combined;
            at_combined_peak = bytes;
        }
        incremental_peak = std::max(incremental_peak, incremental());
        if (event == MigrationMemoryEvent::Reclaim || event == MigrationMemoryEvent::Finish)
            terminal_release += previous > incremental() ? previous - incremental() : 0;
    }
};
