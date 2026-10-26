#pragma once

#include "Index.h"

#include <memory>

// Optional, externally synchronized backend. Separate from the educational
// PGMIndex and not a target of OnlineAdaptiveIndex.
class OfficialDynamicPGMIndex final : public Index {
public:
    OfficialDynamicPGMIndex();
    ~OfficialDynamicPGMIndex() override;
    OfficialDynamicPGMIndex(const OfficialDynamicPGMIndex&) = delete;
    OfficialDynamicPGMIndex& operator=(const OfficialDynamicPGMIndex&) = delete;

    void insert(int key, const std::string& value) override;
    std::optional<std::string> find(int key) const override;
    bool erase(int key) override;
    std::vector<Entry> range(int lower_key, int upper_key) const override;
    std::size_t size() const override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
