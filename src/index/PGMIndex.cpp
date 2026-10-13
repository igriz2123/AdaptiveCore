#include "PGMIndex.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

PGMIndex::PGMIndex(std::size_t error_bound)
        : error_bound_(error_bound),
            model_rebuild_count_(0),
            model_dirty_(false) {}

void PGMIndex::insert(int key, const std::string& value) {
    const auto position = std::lower_bound(
        entries_.begin(), entries_.end(), key,
        [](const Entry& item, int searched_key) {
            return item.first < searched_key;
        });

    if (position != entries_.end() && position->first == key) {
        position->second = value;
    } else {
        entries_.insert(position, {key, value});
    }

    model_dirty_ = true;
}

std::optional<std::string> PGMIndex::find(int key) const {
    if (model_dirty_) {
        rebuild_model();
    }

    if (entries_.empty() || segments_.empty()) {
        return std::nullopt;
    }

    const auto segment_position = std::upper_bound(
        segments_.begin(), segments_.end(), key,
        [](int searched_key, const PiecewiseLinearSegment& segment) {
            return searched_key < segment.first_key;
        });
    const auto& segment = segment_position == segments_.begin()
                              ? segments_.front()
                              : *std::prev(segment_position);

    const double predicted_position =
        segment.slope * static_cast<double>(key) + segment.intercept;
    const double error = static_cast<double>(error_bound_);
    const double raw_lower_position = std::floor(predicted_position - error);
    const double raw_upper_position = std::ceil(predicted_position + error);
    const double last_position = static_cast<double>(entries_.size() - 1);

    const std::size_t lower_position =
        raw_lower_position <= 0.0
            ? 0
            : raw_lower_position >= last_position
                  ? entries_.size() - 1
                  : static_cast<std::size_t>(raw_lower_position);
    const std::size_t upper_position =
        raw_upper_position <= 0.0
            ? 0
            : raw_upper_position >= last_position
                  ? entries_.size() - 1
                  : static_cast<std::size_t>(raw_upper_position);

    if (lower_position > upper_position) {
        return std::nullopt;
    }

    const auto begin = entries_.begin() + lower_position;
    const auto end = entries_.begin() + upper_position + 1;
    const auto entry = std::lower_bound(
        begin, end, key,
        [](const Entry& item, int searched_key) {
            return item.first < searched_key;
        });

    if (entry == end || entry->first != key) {
        return std::nullopt;
    }

    return entry->second;
}

bool PGMIndex::erase(int key) {
    const auto position = std::lower_bound(
        entries_.begin(), entries_.end(), key,
        [](const Entry& item, int searched_key) {
            return item.first < searched_key;
        });

    if (position == entries_.end() || position->first != key) {
        return false;
    }

    entries_.erase(position);
    model_dirty_ = true;
    return true;
}

std::vector<Index::Entry> PGMIndex::range(int lower_key, int upper_key) const {
    std::vector<Entry> results;
    if (lower_key > upper_key) {
        return results;
    }

    const auto first_entry = std::lower_bound(
        entries_.begin(), entries_.end(), lower_key,
        [](const Entry& item, int searched_key) {
            return item.first < searched_key;
        });

    for (auto entry = first_entry; entry != entries_.end(); ++entry) {
        if (entry->first > upper_key) {
            break;
        }
        results.push_back(*entry);
    }

    return results;
}

std::size_t PGMIndex::size() const {
    return entries_.size();
}

std::size_t PGMIndex::error_bound() const {
    return error_bound_;
}

const std::vector<PGMIndex::PiecewiseLinearSegment>& PGMIndex::segments() const {
    return segments_;
}

std::size_t PGMIndex::segment_count() const {
    if (model_dirty_) {
        rebuild_model();
    }
    return segments_.size();
}

double PGMIndex::average_prediction_error() const {
    if (model_dirty_) {
        rebuild_model();
    }
    if (entries_.empty()) {
        return 0.0;
    }

    double total_error = 0.0;
    for (const auto& segment : segments_) {
        for (std::size_t position = segment.starting_position;
             position <= segment.ending_position; ++position) {
            const auto prediction =
                segment.slope * static_cast<double>(entries_[position].first) +
                segment.intercept;
            total_error +=
                std::abs(prediction - static_cast<double>(position));
        }
    }
    return total_error / static_cast<double>(entries_.size());
}

double PGMIndex::max_prediction_error() const {
    if (model_dirty_) {
        rebuild_model();
    }
    double maximum_error = 0.0;
    for (const auto& segment : segments_) {
        for (std::size_t position = segment.starting_position;
             position <= segment.ending_position; ++position) {
            const auto prediction =
                segment.slope * static_cast<double>(entries_[position].first) +
                segment.intercept;
            maximum_error = std::max(
                maximum_error,
                std::abs(prediction - static_cast<double>(position)));
        }
    }
    return maximum_error;
}

std::size_t PGMIndex::model_memory_bytes() const {
    if (model_dirty_) {
        rebuild_model();
    }
    return segments_.size() * sizeof(PiecewiseLinearSegment);
}

void PGMIndex::bulk_load(const std::vector<Entry>& entries) {
    entries_ = entries;
    std::stable_sort(entries_.begin(), entries_.end(),
                     [](const Entry& left, const Entry& right) {
                         return left.first < right.first;
                     });

    std::vector<Entry> unique_entries;
    unique_entries.reserve(entries_.size());
    for (const auto& entry : entries_) {
        if (!unique_entries.empty() &&
            unique_entries.back().first == entry.first) {
            unique_entries.back().second = entry.second;
        } else {
            unique_entries.push_back(entry);
        }
    }
    entries_ = std::move(unique_entries);
    rebuild_model();
}

void PGMIndex::load_sorted_entries_for_testing(
    const std::vector<Entry>& entries) {
    entries_ = entries;
    std::sort(entries_.begin(), entries_.end(),
              [](const Entry& left, const Entry& right) {
                  return left.first < right.first;
              });

    const auto duplicate = std::unique(
        entries_.begin(), entries_.end(),
        [](const Entry& left, const Entry& right) {
            return left.first == right.first;
        });
    entries_.erase(duplicate, entries_.end());
    rebuild_model();
}

bool PGMIndex::bulk_load_sorted(
    const std::vector<Entry>& entries,
    const std::function<bool()>& stop_requested) {
    if (stop_requested && stop_requested()) return false;
    entries_.clear();
    segments_.clear();
    model_dirty_ = true;
    entries_.reserve(entries.size());
    for (std::size_t position = 0; position < entries.size(); ++position) {
        if (stop_requested && position % 256 == 0 && stop_requested()) return false;
        if (position > 0 && entries[position - 1].first >= entries[position].first)
            throw std::invalid_argument("Sorted PGM construction requires unique increasing keys");
        entries_.push_back(entries[position]);
    }
    return rebuild_model(stop_requested);
}

bool PGMIndex::prepare_for_reads(const std::function<bool()>& stop_requested) {
    if (stop_requested && stop_requested()) return false;
    return !model_dirty_ || rebuild_model(stop_requested);
}

bool PGMIndex::rebuild_model(const std::function<bool()>& stop_requested) const {
    ++model_rebuild_count_;
    model_dirty_ = true;
    segments_.clear();
    if (entries_.empty()) {
        model_dirty_ = false;
        return true;
    }

    const auto make_segment = [this](std::size_t start,
                                     std::size_t end) {
        const int first_key = entries_[start].first;
        const int last_key = entries_[end].first;
        const auto position_span = static_cast<double>(end - start);
        const auto key_span = static_cast<double>(last_key) - static_cast<double>(first_key);
        const double slope = start == end ? 0.0 : position_span / key_span;
        const double intercept = static_cast<double>(start) -
                                 slope * static_cast<double>(first_key);
        return PiecewiseLinearSegment{first_key, last_key, slope, intercept,
                                      start, end};
    };

    bool stopped = false;
    const auto fits = [this, &make_segment, &stop_requested, &stopped](std::size_t start,
                                            std::size_t end) {
        const auto segment = make_segment(start, end);
        const double allowed_error = static_cast<double>(error_bound_);
        for (std::size_t position = start; position <= end; ++position) {
            if (stop_requested && (position - start) % 256 == 0 && stop_requested()) {
                stopped = true;
                return false;
            }
            const double prediction =
                segment.slope * static_cast<double>(entries_[position].first) +
                segment.intercept;
            if (std::abs(prediction - static_cast<double>(position)) >
                allowed_error) {
                return false;
            }
        }
        return true;
    };

    std::size_t segment_start = 0;
    for (std::size_t segment_end = 1; segment_end < entries_.size();
         ++segment_end) {
        if (stop_requested && stop_requested()) return false;
        if (!fits(segment_start, segment_end)) {
            if (stopped) return false;
            segments_.push_back(make_segment(segment_start, segment_end - 1));
            segment_start = segment_end;
        }
    }
    segments_.push_back(make_segment(segment_start, entries_.size() - 1));
    model_dirty_ = false;
    return true;
}

std::size_t PGMIndex::model_rebuild_count_for_testing() const {
    return model_rebuild_count_;
}
