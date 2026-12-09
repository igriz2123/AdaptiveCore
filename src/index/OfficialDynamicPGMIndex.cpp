#include "OfficialDynamicPGMIndex.h"

#include <pgm/pgm_index_dynamic.hpp>

#include <cstdint>
#include <limits>
#include <utility>

// Upstream reserves the maximum backend key. Widen without changing order or
// values so both INT_MIN and INT_MAX remain ordinary AdaptiveCore keys.
static_assert(std::numeric_limits<int>::digits < std::numeric_limits<std::int64_t>::digits,
              "The official adapter needs a key type wider than int");

struct OfficialDynamicPGMIndex::Impl {
    using Backend = pgm::DynamicPGMIndex<std::int64_t, std::string>;
    // Official base/buffer defaults, with indexing from level 4 so small
    // compatibility tests exercise PGM construction after the first merge.
    // Typed arguments select the configuration, not iterator-pair constructor.
    Backend data{std::uint8_t{8}, std::uint8_t{0}, std::uint8_t{4}};
    // Publication reads Index::size() under the admission gate. Upstream size()
    // traverses all levels; keep only a scalar live count to avoid that scan.
    std::size_t live_entries = 0;
};

OfficialDynamicPGMIndex::OfficialDynamicPGMIndex() : impl_(std::make_unique<Impl>()) {}
OfficialDynamicPGMIndex::~OfficialDynamicPGMIndex() = default;

void OfficialDynamicPGMIndex::insert(int key, const std::string& value) {
    const auto widened = static_cast<std::int64_t>(key);
    const bool added = impl_->data.find(widened) == impl_->data.end();
    impl_->data.insert_or_assign(widened, value);
    if (added) ++impl_->live_entries;
}

std::optional<std::string> OfficialDynamicPGMIndex::find(int key) const {
    const auto found = impl_->data.find(static_cast<std::int64_t>(key));
    if (found == impl_->data.end()) return std::nullopt;
    return found->second;
}

bool OfficialDynamicPGMIndex::erase(int key) {
    const auto widened = static_cast<std::int64_t>(key);
    if (impl_->data.find(widened) == impl_->data.end()) return false;
    impl_->data.erase(widened);
    --impl_->live_entries;
    return true;
}

std::vector<Index::Entry> OfficialDynamicPGMIndex::range(int lower_key, int upper_key) const {
    if (lower_key > upper_key) return {};
    auto entries = impl_->data.range(static_cast<std::int64_t>(lower_key),
                                    static_cast<std::int64_t>(upper_key));
    std::vector<Entry> result;
    result.reserve(entries.size());
    for (auto& entry : entries)
        result.emplace_back(static_cast<int>(entry.first), std::move(entry.second));
    return result;
}

std::size_t OfficialDynamicPGMIndex::size() const {
    return impl_->live_entries;
}

std::size_t OfficialDynamicPGMIndex::model_bytes() const {
    return impl_->data.index_size_in_bytes();
}

std::size_t OfficialDynamicPGMIndex::structure_bytes() const {
    return impl_->data.size_in_bytes();
}
