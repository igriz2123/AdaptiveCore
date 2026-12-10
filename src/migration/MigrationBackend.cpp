#include "MigrationBackend.h"

#include "../index/BPlusTree.h"
#include "../index/PGMIndex.h"
#ifdef ADAPTIVECORE_ENABLE_OFFICIAL_PGM
#include "../index/OfficialDynamicPGMIndex.h"
#endif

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

#ifdef ADAPTIVECORE_ENABLE_OFFICIAL_PGM
class OfficialDynamicPGMBackend final : public MigrationBackend {
public:
    IndexChoice choice() const override { return IndexChoice::OfficialDynamicPGM; }
    std::unique_ptr<Index> create_empty(const MigrationBackendConfig&) const override {
        return std::make_unique<OfficialDynamicPGMIndex>();
    }
    bool load_sorted_snapshot(Index& index, const std::vector<Index::Entry>& snapshot,
                              const StopRequested& stop_requested,
                              const BuildProgress& progress) const override {
        // The existing adapter exposes upserts, not a cooperative bulk loader.
        // The protocol supplies sorted unique keys to an empty candidate.
        std::size_t loaded = 0;
        for (const auto& [key, value] : snapshot) {
            if (stop_requested()) return false;
            index.insert(key, value); // One upstream call may merge/build models.
            if (progress) progress(++loaded);
        }
        return true;
    }
    bool prepare_for_reads(Index&, const StopRequested& stop_requested) const override {
        // DynamicPGM completes update/model work synchronously. There is no
        // additional model preparation API; retain the protocol readiness phase.
        return !stop_requested();
    }
    MigrationBackendModelStats model_stats(const Index&) const override {
        return {}; // No exposed official rebuild counter or matching model metric.
    }
};
#endif
} // namespace

bool migration_backend_available(IndexChoice choice) noexcept {
    switch (choice) {
    case IndexChoice::BPlusTree:
    case IndexChoice::PGM:
        return true;
#ifdef ADAPTIVECORE_ENABLE_OFFICIAL_PGM
    case IndexChoice::OfficialDynamicPGM:
        return true;
#endif
    default:
        return false;
    }
}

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
    case IndexChoice::OfficialDynamicPGM: {
#ifdef ADAPTIVECORE_ENABLE_OFFICIAL_PGM
        static const OfficialDynamicPGMBackend backend;
        return backend;
#else
        throw std::invalid_argument(
            "OfficialDynamicPGM backend unavailable; enable ADAPTIVECORE_ENABLE_OFFICIAL_PGM");
#endif
    }
    default:
        throw std::invalid_argument("Unsupported online migration backend identity");
    }
}
