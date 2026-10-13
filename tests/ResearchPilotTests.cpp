#include "TestCheck.h"
#include "../src/benchmark/ResearchWorkload.h"
#include "../src/benchmark/ResearchReversal.h"
#include <filesystem>
#include <algorithm>
#include <fstream>
#include <numeric>

ResearchWorkloadSpec small() {ResearchWorkloadSpec s;s.initial_population=128;s.total_operations=256;s.offered_ops_per_second=100000;return s;}
void generation() {
    auto s=small();auto a=generate_research_workload(s),b=generate_research_workload(s);
    CHECK(a.trace.fingerprint==b.trace.fingerprint&&a.operation_counts==b.operation_counts);
    ++s.seed;CHECK(a.trace.fingerprint!=generate_research_workload(s).trace.fingerprint);
    s=small();s.prefix_operations=128;s.prefix_bps={8000,0,0,2000,0,0};auto reversal=generate_research_workload(s);
    CHECK(reversal.trace.phases.size()==2&&reversal.trace.operations[127].phase_id==1&&reversal.trace.operations[128].phase_id==2);
    s=small();s.delete_bps=900;s.failed_delete_bps=100;auto failing=generate_research_workload(s);CHECK(failing.operation_counts[5]>0);
    CHECK(a.trace.new_key_inserts==a.operation_counts[2]&&a.trace.existing_key_updates==a.operation_counts[3]&&a.trace.successful_deletes==a.operation_counts[4]);
    for(const auto& e:a.trace.initial_entries)CHECK(e.second.size()==32);
    auto invalid=small();++invalid.overwrite_bps;bool rejected=false;try{generate_research_workload(invalid);}catch(const std::invalid_argument&){rejected=true;}CHECK(rejected);
    invalid=small();invalid.point_hit_bps=10001;rejected=false;try{generate_research_workload(invalid);}catch(const std::invalid_argument&){rejected=true;}CHECK(rejected);
    for(auto shape: {std::array<unsigned,3>{1000,6000,1000},std::array<unsigned,3>{5000,2000,1000},std::array<unsigned,3>{3500,1000,3500}}) {
        s=small();s.clients=4;s.new_insert_bps=shape[0];s.overwrite_bps=shape[1];s.delete_bps=shape[2];
        auto w=generate_research_workload(s);PerformanceOptions o;o.run_id="shape-test";o.clients=4;o.resource_sampling=false;
        auto r=run_performance(w.trace,o);CHECK(performance_result_valid(r));
        CHECK(r.new_key_inserts==w.operation_counts[2]&&r.overwrites==w.operation_counts[3]&&r.successful_deletes==w.operation_counts[4]&&r.failed_deletes==w.operation_counts[5]);
    }
}
void sampling_and_windows() {
    {auto trace=prepare_workload_trace({{1,"old"}},{{1,1,{OperationType::Insert,1,1,"update"}},{2,1,{OperationType::PointLookup,1,1,{}}},{3,1,{OperationType::Insert,2,2,"new"}}},2026);
     PerformanceOptions pgm;pgm.run_id="model-boundary";pgm.backend=PerformanceBackend::PGM;pgm.resource_sampling=false;
     auto check=run_performance(trace,pgm);CHECK(performance_result_valid(check));CHECK(check.fixed_pgm_foreground_rebuilds==1);}
    auto w=generate_research_workload(small());PerformanceOptions o;o.run_id="sampling";o.arrival=ArrivalMode::Scheduled;o.offered_operations_per_second=100000;o.resource_sampling=false;o.telemetry_window=std::chrono::milliseconds(1);
    o.latency_sample_stride=8;o.completion_only_timing=true;
    auto r=run_performance(w.trace,o);CHECK(performance_result_valid(r));std::size_t selected=0,complete=0,mutations=0;
    for(const auto& sample:r.samples) {const bool expected=performance_latency_sample_selected(sample.id,w.spec.seed,8);CHECK(sample.latency_sampled==expected);selected+=expected;
        if(expected)CHECK(sample.completion_ns>=sample.start_ns&&sample.start_ns>=sample.dispatch_ns);
        else CHECK(sample.start_ns==0);
    }
    CHECK(selected>0&&selected<256&&selected==r.service_latency.samples);
    for(const auto& window:r.windows) {complete+=window.completed;mutations+=window.successful_mutations;
        CHECK(window.admitted==0);CHECK(window.lambda==window.successful_mutations*1e9/(window.end_ns-window.start_ns));}
    CHECK(complete==256&&mutations==r.new_key_inserts+r.overwrites+r.successful_deletes);
    o.backend=PerformanceBackend::Online;o.manual_start_id=1;auto online=run_performance(w.trace,o);CHECK(performance_result_valid(online));
    std::size_t captured=0;for(const auto& window:online.windows) {captured+=window.captured_source_mutations;CHECK(window.source_lambda==window.captured_source_mutations*1e9/(window.end_ns-window.start_ns));}
    CHECK(online.migrations.size()==1&&captured==online.migrations[0].status.captured_mutations);
    const auto dir="research_metadata_"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    write_performance_results(dir,r);write_research_workload_metadata(dir,w);
    std::ifstream metadata(std::filesystem::path(dir)/"research_workload.csv");std::string header,row;std::getline(metadata,header);std::getline(metadata,row);
    CHECK(header.find("ValueBytes,KeyDistribution")!=std::string::npos&&row.find(std::to_string(w.trace.fingerprint))!=std::string::npos);
    CHECK(std::count(header.begin(),header.end(),',')==std::count(row.begin(),row.end(),','));
}
void reversals() {
    auto w=generate_research_workload(small());
    for(const auto& point:{"snapshot","build","early-replay","late-replay","ready"})
        for(auto source:{IndexChoice::BPlusTree,IndexChoice::PGM})for(bool enabled:{true,false}) {
            const auto r=run_research_reversal(w,source,point,enabled);
            CHECK(r.exact_final_state&&r.original_authoritative&&r.cleanup_complete&&r.restart_succeeded&&r.teardown_complete);
            CHECK(r.terminal.cutover_committed==!enabled);
            if(std::string(point)=="early-replay")CHECK(r.at_request.candidate_sequence-r.at_request.snapshot_sequence==8);
            if(std::string(point)=="late-replay")CHECK(r.at_request.candidate_sequence-r.at_request.snapshot_sequence==r.at_request.captured_mutations*3/4);
        }
}
int main(){generation();sampling_and_windows();reversals();}
