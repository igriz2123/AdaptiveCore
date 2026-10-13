#include "ResearchReversal.h"
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <stdexcept>

namespace {
struct Gate {
    std::mutex mutex;std::condition_variable changed;bool arrived=false,released=false;
    void pause() {std::unique_lock<std::mutex> l(mutex);arrived=true;changed.notify_all();if(!changed.wait_for(l,std::chrono::seconds(10),[&]{return released;}))throw std::runtime_error("Reversal handshake timeout");}
    void wait() {std::unique_lock<std::mutex> l(mutex);if(!changed.wait_for(l,std::chrono::seconds(10),[&]{return arrived;}))throw std::runtime_error("Reversal point not reached");}
    void release() {std::lock_guard<std::mutex> l(mutex);released=true;changed.notify_all();}
};
}
ResearchReversalResult run_research_reversal(const ResearchWorkload& w,IndexChoice source,const std::string& point,bool enabled) {
    if(w.spec.clients!=1||w.trace.operations.size()<256||
        (point!="snapshot"&&point!="build"&&point!="early-replay"&&point!="late-replay"&&point!="ready"))
        throw std::invalid_argument("Reversal pilots require one client, at least 256 operations and a supported point");
    ResearchReversalResult r;r.point=point;r.cancellation_enabled=enabled;
    Gate building,decision;std::atomic<bool> armed{true};std::size_t applications=0;std::atomic<std::size_t> build_progress{0}, replay_trigger{8};
    const bool replay=point=="early-replay"||point=="late-replay";
    OnlineMigrationOptions options;
    options.on_stage=[&](MigrationState stage){if(!armed.load())return;
        if(stage==MigrationState::Building&&(replay||point=="ready"))building.pause();
        if(stage==MigrationState::ReadyToCutover&&point=="ready")decision.pause();};
    options.on_snapshot_batch=[&](std::size_t count){if(armed.load()&&point=="snapshot"&&count<w.spec.initial_population)decision.pause();};
    options.on_build_progress=[&](std::size_t count){build_progress.store(count);if(armed.load()&&point=="build"&&count>0)decision.pause();};
    options.on_replay_progress=[&](std::uint64_t,std::size_t){if(armed.load()&&replay&&++applications==replay_trigger.load())decision.pause();};
    const auto resources_started=sample_process_resources();
    auto index=std::make_unique<OnlineAdaptiveIndex>(source,options);
    for(const auto& e:w.trace.initial_entries)index->insert(e.first,e.second);
    if(source==IndexChoice::PGM)index->find(w.trace.initial_entries.front().first);
    std::vector<std::int64_t> latencies;
    std::size_t executed=0;
    const auto execute_to=[&](std::size_t end) {
        for(;executed<end;++executed) {
            const auto& q=w.trace.operations[executed].request;const auto begin=std::chrono::steady_clock::now();
            switch(q.operation){case OperationType::Insert:index->insert(q.key,q.value);break;case OperationType::Delete:index->erase(q.key);break;
                case OperationType::PointLookup:index->find(q.key);break;case OperationType::RangeQuery:index->range(q.key,q.upper_key);break;}
            latencies.push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-begin).count());
        }
    };
    try {
        const auto target=source==IndexChoice::PGM?IndexChoice::BPlusTree:IndexChoice::PGM;
        if(!index->start_migration(target))throw std::runtime_error("Pilot start rejected");
        if(replay||point=="ready") {
            building.wait();execute_to(128);const auto captured=index->migration_status().captured_mutations;
            if(replay&&captured<8)throw std::invalid_argument("Reversal prefix needs at least eight successful mutations");
            if(point=="late-replay")replay_trigger.store(captured*3/4);
            building.release();
        }
        decision.wait();
        if(!replay&&point!="ready")execute_to(128);
        r.at_request=index->migration_status();r.construction_progress_entries=build_progress.load();r.original_authoritative=index->current_choice()==source;
        const auto request=std::chrono::steady_clock::now();
        r.requested=enabled;if(enabled)r.accepted=index->cancel_migration();
        armed.store(false);decision.release();building.release();
        execute_to(w.trace.operations.size());
        if(!index->wait_for_migration(std::chrono::seconds(10)))throw std::runtime_error("Reversal did not settle");
        r.request_to_terminal=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-request);
        r.terminal=index->migration_status();
        const auto actual=index->range(std::numeric_limits<int>::min(),std::numeric_limits<int>::max());
        r.exact_final_state=actual==std::vector<Index::Entry>(w.trace.final_reference.begin(),w.trace.final_reference.end());
        r.cleanup_complete=r.terminal.log_current_entries==0&&r.terminal.preserved_value_entries==0&&!r.terminal.retired_generation_present;
        const auto again=index->current_choice()==source?target:source;
        r.restart_succeeded=index->start_migration(again)&&index->wait_for_migration(std::chrono::seconds(10));
        r.restart=index->migration_status();
        r.restart_succeeded=r.restart_succeeded&&r.restart.state==MigrationState::Completed&&index->range(std::numeric_limits<int>::min(),std::numeric_limits<int>::max())==actual;
        r.foreground_latency=BenchmarkRunner::summarize_latencies(latencies);
        r.post_decision_latency=BenchmarkRunner::summarize_latencies(std::vector<std::int64_t>(latencies.begin()+128,latencies.end()));
    } catch(...) {armed.store(false);decision.release();building.release();index->cancel_migration();index.reset();throw;}
    index.reset();r.teardown_complete=true;r.resources=resource_difference(resources_started,sample_process_resources());
    if(!r.exact_final_state||!r.cleanup_complete||!r.restart_succeeded||!r.original_authoritative||
        (enabled&&(!r.accepted||r.terminal.state!=MigrationState::Cancelled))||(!enabled&&r.terminal.state!=MigrationState::Completed))
        throw std::runtime_error("Reversal pilot validation failed");
    return r;
}
void write_research_reversal(const std::string& directory,const ResearchReversalResult& r) {
    std::filesystem::create_directory(directory);
    const auto path=std::filesystem::path(directory)/"reversal.csv";if(std::filesystem::exists(path))throw std::runtime_error("Existing reversal output");
    std::ofstream f(path);if(!f)throw std::runtime_error("Cannot write reversal output");
    f<<std::boolalpha<<std::setprecision(17);
    f<<"MechanismOnly,Point,CancellationEnabled,Requested,Accepted,PublicationCommittedAtDecision,OriginalAuthoritativeAtDecision,DecisionStage,DecisionCandidateEntries,DecisionAppliedSequence,DecisionSequenceLag,DecisionPending,DecisionDetachedUnapplied,DecisionRetainedLogEstimatedBytes,DecisionPreservedEstimatedBytes,TerminalState,CutoverCommitted,CancelledCleanupCoreNs,RequestToTerminalObservedUpperBoundNs,RequestToWorkerStopNs,SnapshotNs,BuildNs,ReplayNs,ModelPrepareNs,ReplayedMutations,ExactFinalState,CleanupComplete,RestartSucceeded,TeardownComplete,ForegroundSamples,ForegroundMeanNs,ForegroundP95Ns,ForegroundP99Ns,ProcessCpuMs,PeakWorkingSetBytes,PrivateCommitEndBytes,ConstructionProgressEntries,PostDecisionSamples,PostDecisionMeanNs,PostDecisionP95Ns,PostDecisionP99Ns\n";
    const auto& a=r.at_request;const auto& t=r.terminal;
    f<<true<<','<<r.point<<','<<r.cancellation_enabled<<','<<r.requested<<','<<r.accepted<<','<<a.cutover_committed<<','<<r.original_authoritative<<','<<migration_state_name(a.state)<<','<<a.candidate_entries<<','<<a.candidate_sequence<<','<<a.sequence_lag<<','<<a.pending_mutations<<','<<a.in_flight_replay_unapplied<<','<<a.log_current_estimated_bytes<<','<<a.preserved_value_estimated_bytes<<','<<migration_state_name(t.state)<<','<<t.cutover_committed<<',';
    if(r.requested) {f<<t.cancellation_latency.count();}
    f<<',';
    if(r.requested) {f<<r.request_to_terminal.count();}
    f<<",,"<<t.snapshot_time.count()<<','<<t.build_time.count()<<','<<t.replay_time.count()<<',';
    if(t.target==IndexChoice::PGM)f<<t.model_prepare_time.count();
    f<<','<<t.replayed_mutations<<','<<r.exact_final_state<<','<<r.cleanup_complete<<','<<r.restart_succeeded<<','<<r.teardown_complete<<','<<r.foreground_latency.samples<<','<<r.foreground_latency.average_nanoseconds<<','<<r.foreground_latency.p95_nanoseconds<<','<<r.foreground_latency.p99_nanoseconds<<',';
    if(r.resources.cpu_total_ms) {f<<*r.resources.cpu_total_ms;}
    f<<',';
    if(r.resources.peak_working_set_bytes) {f<<*r.resources.peak_working_set_bytes;}
    f<<',';
    if(r.resources.private_commit_end_bytes)f<<*r.resources.private_commit_end_bytes;
    f<<','<<r.construction_progress_entries<<','<<r.post_decision_latency.samples<<','<<r.post_decision_latency.average_nanoseconds<<','<<r.post_decision_latency.p95_nanoseconds<<','<<r.post_decision_latency.p99_nanoseconds<<'\n';f.flush();if(!f)throw std::runtime_error("Reversal output failure");
}
