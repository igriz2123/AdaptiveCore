#include "WorkloadDrift.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

WorkloadDriftDetector::WorkloadDriftDetector(WorkloadDriftOptions options) : options_(options) {
    if (!options.minimum_operations || !options.warmup_windows || !options.confirmation_windows ||
        !(options.exit_distance >= 0 && options.exit_distance < options.enter_distance &&
          options.enter_distance <= 1 && options.smoothing > 0 && options.smoothing <= 1))
        throw std::invalid_argument("Invalid workload drift options");
}

WorkloadDriftSignal WorkloadDriftDetector::observe(const WorkloadSnapshot& w) {
    WorkloadDriftSignal signal{};
    signal.regime = regime_;
    if (w.total_operations < options_.minimum_operations) return signal;
    const Mix mix{w.point_lookup_ratio, w.range_query_ratio, w.insert_ratio, w.delete_ratio};
    if (w.observed_key_count == w.total_operations)
        signal.repeated_key_fraction = 1. - double(w.distinct_key_count) / w.observed_key_count;
    if (warmup_ < options_.warmup_windows) {
        ++warmup_;
        for (std::size_t i = 0; i < mix.size(); ++i)
            reference_[i] += (mix[i] - reference_[i]) / warmup_;
        recent_ = reference_;
        if (signal.repeated_key_fraction && (warmup_ == 1 || reference_skew_)) {
            const auto old = reference_skew_.value_or(0.);
            reference_skew_ = old + (*signal.repeated_key_fraction - old) / warmup_;
        } else reference_skew_.reset();
        recent_skew_ = reference_skew_;
        signal.ready = warmup_ == options_.warmup_windows;
        return signal;
    }
    signal.ready = true;
    for (std::size_t i = 0; i < mix.size(); ++i) {
        recent_[i] += options_.smoothing * (mix[i] - recent_[i]);
        signal.mix_distance += std::abs(recent_[i] - reference_[i]) / 2;
    }
    if (reference_skew_ && signal.repeated_key_fraction) {
        const auto old = recent_skew_.value_or(*reference_skew_);
        recent_skew_ = old + options_.smoothing * (*signal.repeated_key_fraction - old);
        signal.skew_distance = std::abs(*recent_skew_ - *reference_skew_);
    }
    signal.distance = std::max(signal.mix_distance, signal.skew_distance);
    if (signal.distance <= options_.exit_distance) excursion_ = 0;
    else if (signal.distance >= options_.enter_distance) ++excursion_;
    if (excursion_ >= options_.confirmation_windows) {
        signal.confirmed = true;
        signal.regime = ++regime_;
        // Set the new anchor to the latest observation so EWMA lag alone
        // cannot generate duplicate alarms after an abrupt shift.
        reference_ = recent_ = mix;
        reference_skew_ = recent_skew_ = signal.repeated_key_fraction;
        excursion_ = 0;
    }
    signal.pending = excursion_ != 0;
    return signal;
}
