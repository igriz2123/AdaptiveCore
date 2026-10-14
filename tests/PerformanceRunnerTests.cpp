#include "TestCheck.h"
#include "../src/benchmark/PerformanceRunner.h"
#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <limits>
#include <thread>

using namespace std::chrono_literals;
struct Pause {
    std::mutex mutex; std::condition_variable changed; bool reached = false, released = false;
    void wait() { std::unique_lock<std::mutex> lock(mutex); CHECK(changed.wait_for(lock,5s,[&]{return reached;})); }
    void stop() { std::unique_lock<std::mutex> lock(mutex); reached=true;changed.notify_all();CHECK(changed.wait_for(lock,5s,[&]{return released;})); }
    void resume() { std::lock_guard<std::mutex> lock(mutex); released=true;changed.notify_all(); }
};
PerformanceOptions options() { PerformanceOptions o; o.run_id="test";o.resource_sampling=false;o.telemetry_window=1ms;return o; }
WorkloadTrace conflicts() {
    return prepare_workload_trace({{1,"old"},{2,"old"}}, {
        {1,1,{OperationType::Insert,1,1,"a"}}, {2,1,{OperationType::Delete,1,1,""}},
        {3,1,{OperationType::Insert,1,1,"b"}}, {4,1,{OperationType::Delete,99,99,""}},
        {5,1,{OperationType::PointLookup,1,1,""}}, {6,1,{OperationType::RangeQuery,0,5,""}},
        {7,1,{OperationType::Insert,2,2,"c"}}, {8,1,{OperationType::Insert,3,3,"new"}}}, 42);
}
void test_schedule_and_latency_identity() {
    { auto invalid=options();invalid.arrival=static_cast<ArrivalMode>(255);bool failed=false;
      try{run_performance(conflicts(),invalid);}catch(const std::invalid_argument&){failed=true;}CHECK(failed); }
    CHECK(scheduled_arrival_ns(0,20000)==0 && scheduled_arrival_ns(1,20000)==50000);
    for (std::size_t i=1;i<100;++i) CHECK(scheduled_arrival_ns(i,30000)>=scheduled_arrival_ns(i-1,30000));
    for (double rate : {0.0,-1.0,std::numeric_limits<double>::infinity()}) {
        bool failed=false;try{scheduled_arrival_ns(1,rate);}catch(const std::invalid_argument&){failed=true;}CHECK(failed);
    }
    for (auto clients : {1U,4U}) {
        auto o=options();o.arrival=ArrivalMode::Scheduled;o.offered_operations_per_second=20000;o.clients=clients;
        auto r=run_performance(conflicts(),o);CHECK(performance_result_valid(r));
        for (std::size_t i=0;i<r.samples.size();++i) {
            const auto& s=r.samples[i];CHECK(s.id==i+1 && s.client==i%clients && s.executions==1);
            CHECK(s.dispatch_ns>=s.scheduled_ns && s.start_ns>=s.dispatch_ns && s.completion_ns>=s.start_ns);
            CHECK(s.completion_ns-s.scheduled_ns==(s.start_ns-s.scheduled_ns)+(s.completion_ns-s.start_ns));
        }
    }
}
void test_final_validation_and_classification() {
    for (auto backend : {PerformanceBackend::BPlusTree,PerformanceBackend::PGM,PerformanceBackend::Historical,PerformanceBackend::Online})
        for (auto clients : {1U,4U}) {
            auto o=options();o.backend=backend;o.clients=clients;o.manual_start_id=1;
            auto r=run_performance(conflicts(),o);CHECK(performance_result_valid(r));
            if(backend==PerformanceBackend::Online)CHECK(r.final_active_mutation_sequence==r.expected_active_mutation_sequence);
            CHECK(r.new_key_inserts+r.overwrites==4 && r.successful_deletes+r.failed_deletes==2);
            if (clients==1) CHECK(r.sequential_oracle_equal && r.overwrites==2 && r.new_key_inserts==2 && r.successful_deletes==1 && r.failed_deletes==1 && r.reinserts==1);
        }
    auto o=options();o.arrival=ArrivalMode::Direct;o.telemetry=false;o.latency_sampling=false;
    const auto r=run_performance(conflicts(),o);CHECK(performance_result_valid(r)&&r.service_latency.samples==0&&r.windows.empty());
}
void test_common_window_rates_and_lag() {
    PerformanceResult r;r.options=options();r.foreground_ns=2000000;
    PerformanceOperation a;a.id=1;a.dispatch_ns=4;a.start_ns=10;a.completion_ns=20;a.mutation_ns=15;a.new_key_insert=true;
    PerformanceOperation b;b.id=2;b.scheduled_ns=1000000;b.dispatch_ns=1000010;b.start_ns=1100000;b.completion_ns=1200000;b.mutation_ns=1150000;b.failed_delete=true;
    r.samples={a,b};r.replay_events={{500000,1,8}};
    PerformanceStatusSample sample;sample.nominal_end_ns=1000000;sample.read_start_ns=1010000;sample.read_end_ns=1020000;
    sample.status.source_sequence=10;sample.status.candidate_sequence=7;sample.status.sequence_lag=3;sample.status.in_flight_replay_unapplied=3;
    r.observations={sample};const auto windows=build_performance_windows(r);
    CHECK(windows.size()==2&&windows[0].lambda==1000&&windows[0].mu==1000);
    CHECK(windows[0].scheduled==1&&windows[1].scheduled==1&&windows[1].failed_deletes==1&&windows[1].lambda==0);
    CHECK(!windows[0].observation&&windows[0].observation_count==0);
    CHECK(windows[1].observation->status.sequence_lag==3&&windows[1].observation_count==1);
    CHECK(windows[0].offered_backlog==0&&windows[1].active_requests==0);
}
void test_cancellation_ablation_wiring() {
    std::vector<TraceOperation> requests;
    for(std::size_t i=0;i<4;++i)requests.push_back({i+1,1,{OperationType::PointLookup,1,1,""}});
    for(std::size_t i=0;i<5;++i)requests.push_back({i+5,2,{OperationType::Insert,static_cast<int>(i+10),0,"new"}});
    const auto trace=prepare_workload_trace({{1,"initial"}},requests,42);
    for(auto mode:{PerformanceControl::Controller,PerformanceControl::ControllerNoCancellation}) {
        Pause building;std::atomic<unsigned> inserts{0},cancels{0};auto o=options();o.backend=PerformanceBackend::Online;o.control=mode;
        o.controller.window_size=4;o.controller.persistence_windows=1;o.controller.cooldown_windows=0;
        o.migration.on_stage=[&](MigrationState s){if(s==MigrationState::Building)building.stop();};
        o.migration.on_before_insert_gate=[&]{auto n=++inserts;if(n==2)building.wait();if(n==6)building.resume();};
        o.controller.on_before_action=[&](OnlineMigrationAction a){if(a==OnlineMigrationAction::RequestCancellation)++cancels;};
        const auto r=run_performance(trace,o);CHECK(performance_result_valid(r));
        CHECK(cancels==(mode==PerformanceControl::Controller?1U:0U));CHECK(r.migrations.size()==1);
        CHECK(r.migrations[0].status.state==(mode==PerformanceControl::Controller?MigrationState::Cancelled:MigrationState::Completed));
        if(mode==PerformanceControl::ControllerNoCancellation)CHECK(r.decisions.back().reason=="workload-reversal cancellation disabled by ablation");
    }
}
void test_failure_cleanup_and_safeguards() {
    const auto trace=conflicts();auto o=options();o.backend=PerformanceBackend::Online;o.manual_start_id=1;
    std::atomic<unsigned> inserts{0};o.migration.on_before_insert_gate=[&]{if(++inserts>trace.initial_entries.size())throw std::runtime_error("injected request failure");};
    bool failed=false;try{run_performance(trace,o);}catch(const std::runtime_error& e){failed=std::string(e.what())=="injected request failure";}CHECK(failed);
    o.migration.on_before_insert_gate={};CHECK(performance_result_valid(run_performance(trace,o)));
    Pause build;OnlineMigrationOptions migration;migration.maximum_pending_mutations=1;migration.on_stage=[&](MigrationState s){if(s==MigrationState::Building)build.stop();};
    OnlineAdaptiveIndex index(IndexChoice::BPlusTree,migration);index.insert(1,"old");CHECK(index.start_migration(IndexChoice::PGM));build.wait();
    OnlineControllerOptions control;control.workload_reversal_cancellation=false;OnlineMigrationController controller(index,control);
    index.insert(2,"a");index.insert(3,"b");build.resume();CHECK(index.wait_for_migration(5s));
    CHECK(index.migration_status().state==MigrationState::Cancelled&&index.migration_status().reason=="delta backlog limit");
}
void test_schema_and_overwrite() {
    auto o=options();o.arrival=ArrivalMode::Scheduled;o.offered_operations_per_second=20000;
    auto r=run_performance(conflicts(),o);const auto path="performance_schema_"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    write_performance_results(path,r);std::ifstream f(std::filesystem::path(path)/"performance_operations.csv");std::string header;std::getline(f,header);
    CHECK(header.find("ScheduledNs,DispatchNs,ActualStartNs,CompletionNs")!=std::string::npos&&header.find("QueueDelayNs")!=std::string::npos);
    bool failed=false;try{write_performance_results(path,r);}catch(const std::runtime_error&){failed=true;}CHECK(failed);
}
int main(){test_schedule_and_latency_identity();test_final_validation_and_classification();test_common_window_rates_and_lag();test_cancellation_ablation_wiring();test_failure_cleanup_and_safeguards();test_schema_and_overwrite();}
