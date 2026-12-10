#pragma once

#include "../adaptive/IndexChoice.h"
#include "../index/Index.h"

#include <functional>
#include <memory>
#include <optional>

struct MigrationBackendConfig {
    std::size_t bplus_tree_order;
    std::size_t pgm_error_bound;
};

struct MigrationBackendModelStats {
    std::optional<std::size_t> model_bytes;
    std::optional<std::size_t> model_rebuild_count;
};

// Internal, stateless strategies. An Index passed to a strategy must have been
// created by that same strategy. Generations retain this pairing and ownership.
// All callbacks execute synchronously, outside protocol locks, on the worker.
class MigrationBackend {
public:
    using StopRequested = std::function<bool()>;
    using BuildProgress = std::function<void(std::size_t)>;
    virtual ~MigrationBackend() = default;
    virtual IndexChoice choice() const = 0;
    virtual std::unique_ptr<Index> create_empty(const MigrationBackendConfig& config) const = 0;
    // False means cooperative cancellation; the private candidate is discarded.
    virtual bool load_sorted_snapshot(Index& index, const std::vector<Index::Entry>& snapshot,
                                      const StopRequested& stop_requested,
                                      const BuildProgress& progress) const = 0;
    virtual bool prepare_for_reads(Index& index, const StopRequested& stop_requested) const = 0;
    virtual MigrationBackendModelStats model_stats(const Index& index) const = 0;
};

// Stable process-lifetime descriptors. OfficialDynamicPGM requires the optional
// adapter build. Unavailable, Hash and invalid identities are rejected explicitly.
bool migration_backend_available(IndexChoice choice) noexcept;
const MigrationBackend& migration_backend_for(IndexChoice choice);
