#include "MigrationBackend.h"

#include "../index/BPlusTree.h"
#include "../index/PGMIndex.h"

#include <stdexcept>

namespace {
class BPlusTreeBackend final : public MigrationBackend {
public:
    IndexChoice choice() const override { return IndexChoice::BPlusTree; }
    std::unique_ptr<Index> create_empty(const MigrationBackendConfig& config) const override {
        return std::make_unique<BPlusTree>(config.bplus_tree_order);
    }
    bool load_sorted_snapshot(Index& index, const std::vector<Index::Entry>& snapshot,
                              const StopRequested& stop_requested,
                              const BuildProgress& progress) const override {
        for (const auto& [key, value] : snapshot) {
            if (stop_requested()) return false;
            index.insert(key, value);
            if (progress) progress(index.size());
        }
        return true;
    }
    bool prepare_for_reads(Index&, const StopRequested&) const override {
        return true; // Preserve the old no-op: no new stop checkpoint or model work.
    }
    MigrationBackendModelStats model_stats(const Index&) const override { return {}; }
};

class PGMInspiredBackend final : public MigrationBackend {
public:
    IndexChoice choice() const override { return IndexChoice::PGM; }
    std::unique_ptr<Index> create_empty(const MigrationBackendConfig& config) const override {
        return std::make_unique<PGMIndex>(config.pgm_error_bound);
    }
    bool load_sorted_snapshot(Index& index, const std::vector<Index::Entry>& snapshot,
                              const StopRequested& stop_requested,
                              const BuildProgress& progress) const override {
        return static_cast<PGMIndex&>(index).bulk_load_sorted(snapshot, [&] {
            // Retain upstream-in-this-project checkpoint order: report first,
            // then inspect stop/deadline, including model-construction callbacks.
            if (progress) progress(index.size());
            return stop_requested();
        });
    }
    bool prepare_for_reads(Index& index, const StopRequested& stop_requested) const override {
        return static_cast<PGMIndex&>(index).prepare_for_reads(stop_requested);
    }
    MigrationBackendModelStats model_stats(const Index& index) const override {
        const auto& pgm = static_cast<const PGMIndex&>(index);
        return {pgm.model_memory_bytes(), pgm.model_rebuild_count_for_testing()};
    }
};
} // namespace

const MigrationBackend& migration_backend_for(IndexChoice choice) {
    switch (choice) {
    case IndexChoice::BPlusTree: {
        static const BPlusTreeBackend backend;
        return backend;
    }
    case IndexChoice::PGM: {
        static const PGMInspiredBackend backend;
        return backend;
    }
    default:
        throw std::invalid_argument("Online migration supports BPlusTree and PGM only");
    }
}
