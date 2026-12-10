#pragma once

#include "WorkloadAnalyzer.h"
#include <array>
#include <optional>

struct WorkloadDriftOptions {
    std::size_t minimum_operations = 64, warmup_windows = 3, confirmation_windows = 2;
    double enter_distance = .20, exit_distance = .12, smoothing = .5;
};

struct WorkloadDriftSignal {
    double distance = 0, mix_distance = 0, skew_distance = 0;
    bool ready = false, pending = false, confirmed = false;
    std::size_t regime = 0;
    std::optional<double> repeated_key_fraction;
};

// Compare an exponentially smoothed window with the last confirmed regime.
// Freeze the reference between confirmations so gradual shifts can accumulate.
class WorkloadDriftDetector {
public:
    explicit WorkloadDriftDetector(WorkloadDriftOptions options = {});
    WorkloadDriftSignal observe(const WorkloadSnapshot& workload);

private:
    WorkloadDriftOptions options_;
    using Mix = std::array<double, 4>;
    Mix reference_{}, recent_{};
    std::optional<double> reference_skew_, recent_skew_;
    std::size_t warmup_ = 0, excursion_ = 0, regime_ = 0;
};
