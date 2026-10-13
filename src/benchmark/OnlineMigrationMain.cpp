#include "../migration/OnlineAdaptiveIndex.h"

#include <iostream>
#include <map>
#include <stdexcept>
#include <thread>

using namespace std::chrono_literals;
const char* choice_name(IndexChoice choice) {
    return choice == IndexChoice::PGM ? "PGM" : "BPlusTree";
}
void print_status(const OnlineMigrationStatus& status) {
    std::cout << choice_name(status.source) << ',' << choice_name(status.target) << ','
        << migration_state_name(status.state) << ',' << status.snapshot_entries << ','
        << status.captured_mutations << ',' << status.replayed_mutations << ','
        << status.maximum_backlog << ',' << status.snapshot_time.count() << ','
        << status.build_time.count() << ',' << status.replay_time.count() << ','
        << status.model_prepare_time.count() << ',' << status.cutover_time.count() << ','
        << status.reader_drain_time.count() << ',' << status.reclamation_time.count() << ','
        << status.cancellation_latency.count() << ',' << status.total_time.count() << '\n';
}
int main() {
    try {
        std::atomic<bool> cancel_next_build{false};
        OnlineAdaptiveIndex* owner = nullptr;
        OnlineMigrationOptions options;
        options.on_stage = [&](MigrationState stage) {
            if (stage == MigrationState::Building && cancel_next_build.load()) owner->cancel_migration();
        };
        OnlineAdaptiveIndex index(IndexChoice::BPlusTree,options);
        owner = &index;
        std::map<int,std::string> reference;
        for (int key = 0; key < 500; ++key) { index.insert(key,"initial"); reference[key] = "initial"; }
        std::cout << "Source,Target,Outcome,SnapshotEntries,CapturedMutations,ReplayedMutations,MaxBacklog,"
                     "SnapshotNs,BuildNs,ReplayNs,ModelPrepareNs,CutoverNs,ReaderDrainNs,ReclamationNs,"
                     "CancellationLatencyNs,TotalNs\n";
        for (auto target : {IndexChoice::PGM,IndexChoice::BPlusTree}) {
            std::thread writer([&] {
                for (int operation = 0; operation < 300; ++operation)
                    index.insert(operation % 500,"update-" + std::to_string(operation));
            });
            std::thread reader([&] {
                for (int operation = 0; operation < 1000; ++operation) index.find(operation % 500);
            });
            const bool started = index.start_migration(target);
            writer.join(); reader.join();
            if (!started || !index.wait_for_migration(10s) ||
                index.migration_status().state != MigrationState::Completed)
                throw std::runtime_error("Demo migration did not complete");
            for (int operation = 0; operation < 300; ++operation)
                reference[operation % 500] = "update-" + std::to_string(operation);
            if (index.range(0,499) != std::vector<Index::Entry>(reference.begin(),reference.end()))
                throw std::runtime_error("Demo contents mismatch");
            print_status(index.migration_status());
        }
        cancel_next_build.store(true); // External workload reversal requests cancellation.
        if (!index.start_migration(IndexChoice::PGM) || !index.wait_for_migration(10s) ||
            index.migration_status().state != MigrationState::Cancelled ||
            index.current_choice() != IndexChoice::BPlusTree)
            throw std::runtime_error("Demo cancellation did not preserve the source");
        print_status(index.migration_status());
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
