#pragma once

#include "../index/Index.h"

#include <memory>
#include <string>
#include <optional>

class StorageEngine {
public:
    StorageEngine();
    // Takes exclusive ownership; a null implementation is rejected.
    explicit StorageEngine(std::unique_ptr<Index> index);

    void put(int key, const std::string& value);

    std::optional<std::string> get(int key) const;

    bool remove(int key);

private:
    std::unique_ptr<Index> index_;
};
