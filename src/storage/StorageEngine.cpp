#include "StorageEngine.h"

#include "../index/HashIndex.h"

#include <stdexcept>
#include <utility>

StorageEngine::StorageEngine() : StorageEngine(std::make_unique<HashIndex>()) {}

StorageEngine::StorageEngine(std::unique_ptr<Index> index) : index_(std::move(index)) {
    if (!index_) throw std::invalid_argument("StorageEngine requires a non-null Index");
}

void StorageEngine::put(int key, const std::string& value) {
    index_->insert(key, value);
}

std::optional<std::string> StorageEngine::get(int key) const {
    return index_->find(key);
}

bool StorageEngine::remove(int key) {
    return index_->erase(key);
}
