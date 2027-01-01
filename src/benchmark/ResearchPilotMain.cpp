#include "ResearchWorkload.h"
#include "ResearchReversal.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>

namespace {
void detect_trace(const WorkloadTrace& trace, WorkloadDriftOptions options, std::size_t window) {
    WorkloadDriftDetector detector(options);
    WorkloadAnalyzer analyzer(window), counts(window);
    OnlineFamilyRecommendation baseline = OnlineFamilyRecommendation::Hold;
    OnlineFamilyRecommendation previous = baseline;
    std::size_t persistence = 0;
    std::int64_t fixed_ns = 0, drift_ns = 0;
    const auto now = [] { return std::chrono::steady_clock::now(); };
    const auto ns = [](auto since) {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - since).count();
    };
    std::cout << "Operation,FixedAlarm,DriftAlarm,Ready,Distance,FixedNs,DriftNs\n" << std::boolalpha;
    for (const auto& op : trace.operations) {
        auto started = now();
        counts.record(op.request.operation);
        const bool complete = counts.window_complete();
        bool fixed_alarm = false;
        if (complete) {
            const auto preference = OnlineMigrationController::recommend(counts.snapshot());
            if (preference == OnlineFamilyRecommendation::Hold) persistence = 0;
            else persistence = preference == previous ? std::min<std::size_t>(2, persistence + 1) : 1;
            previous = preference;
            if (persistence == 2 && preference != baseline) {
                fixed_alarm = baseline != OnlineFamilyRecommendation::Hold;
                baseline = preference;
            }
            counts.reset_window();
        }
        fixed_ns += ns(started);
        started = now();
        analyzer.record(op.request.operation, op.request.key);
        WorkloadDriftSignal signal;
        if (complete) {
            signal = detector.observe(analyzer.snapshot());
            analyzer.reset_window();
        }
        drift_ns += ns(started);
        if (complete) {
            std::cout << op.id << ',' << fixed_alarm << ',' << signal.confirmed << ',' << signal.ready << ','
                      << signal.distance << ',' << fixed_ns << ',' << drift_ns << '\n';
            fixed_ns = drift_ns = 0;
        }
    }
}

MigrationAdmissionOptions load_admission(const std::string& path) {
    std::ifstream file(path);
    if (!file) throw std::invalid_argument("Cannot open admission calibration table");
    MigrationAdmissionOptions result;
    const auto backend = [](const std::string& label) {
        if (label == "bplus") return IndexChoice::BPlusTree;
        if (label == "pgm") return IndexChoice::PGM;
        if (label == "official") return IndexChoice::OfficialDynamicPGM;
        throw std::invalid_argument("Unknown admission backend");
    };
    for (std::string line; std::getline(file, line);) {
        std::istringstream row(line);
        std::string source, target;
        if (!(row >> source) || source.front() == '#') continue;
        AdmissionEstimate estimate{};
        if (!(row >> target >> estimate.entries >> estimate.snapshot_ns >> estimate.construction_ns >>
              estimate.preparation_ns >> estimate.temporary_bytes_per_entry))
            throw std::invalid_argument("Invalid admission calibration row");
        estimate.source = backend(source);
        estimate.target = backend(target);
        result.estimates.push_back(estimate);
        if (row >> source) throw std::invalid_argument("Unexpected admission calibration column");
    }
    return result;
}

MigrationStageProfiles load_stage_profiles(const std::string& path) {
    std::ifstream file(path);
    if (!file) throw std::invalid_argument("Cannot open stage calibration table");
    const auto backend = [](const std::string& label) {
        if (label == "bplus") return IndexChoice::BPlusTree;
        if (label == "pgm") return IndexChoice::PGM;
        if (label == "official") return IndexChoice::OfficialDynamicPGM;
        throw std::invalid_argument("Unknown stage backend");
    };
    MigrationStageProfiles result;
    for (std::string line; std::getline(file, line);) {
        std::istringstream row(line);
        std::string source, target, preparation, extra;
        if (!(row >> source) || source.front() == '#') continue;
        MigrationStageProfile s{};
        if (!(row >> target >> s.entries >> s.snapshot_ns >> s.build_ns >> s.replay_ns >> s.catchup_ns >>
              preparation >> s.publication_ns >> s.reader_drain_ns >> s.reclamation_ns >> s.total_ns) || row >> extra)
            throw std::invalid_argument("Invalid stage calibration row");
        s.source = backend(source);
        s.target = backend(target);
        if (preparation != "NA") {
            std::size_t consumed = 0;
            s.preparation_ns = std::stod(preparation, &consumed);
            if (consumed != preparation.size()) throw std::invalid_argument("Invalid preparation duration");
        }
        if (s.source == s.target || !estimate_migration_stages({s}, s.source, s.target, s.entries))
            throw std::invalid_argument("Invalid directional stage profile");
        result.push_back(s);
    }
    if (result.empty()) throw std::invalid_argument("Empty stage calibration table");
    return result;
}

MigrationCostOptions load_costs(const std::string& path) {
    std::ifstream file(path);
    if (!file) throw std::invalid_argument("Cannot open calibrated cost table");
    MigrationCostOptions result;
    const auto family = [](const std::string& label) {
        if (label == "bplus") return IndexChoice::BPlusTree;
        if (label == "pgm") return IndexChoice::PGM;
        if (label == "official") return IndexChoice::OfficialDynamicPGM;
        throw std::invalid_argument("Unknown family in cost table");
    };
    for (std::string line; std::getline(file, line);) {
        std::istringstream row(line);
        std::string record, label;
        if (!(row >> record) || record.front() == '#') continue;
        if (record == "service") {
            ServiceEstimate s{};
            if (!(row >> label >> s.workload_class >> s.entries) || s.workload_class > 2)
                throw std::invalid_argument("Invalid service row");
            s.family = family(label);
            for (std::size_t i = 0; i < s.ns.size(); ++i)
                if (!(row >> s.ns[i] >> s.uncertainty_ns[i] >> s.samples[i]))
                    throw std::invalid_argument("Incomplete operation estimate");
            result.service.push_back(s);
        } else if (record == "edge") {
            TransitionEstimate edge{};
            std::string to;
            if (!(row >> label >> to >> edge.entries >> edge.construction_ns_per_entry >>
                    edge.preparation_ns_per_entry >> edge.replay_ns_per_mutation >> edge.overhead_ns >>
                    edge.temporary_bytes_per_entry)) throw std::invalid_argument("Invalid edge row");
            edge.source = family(label);
            edge.target = family(to);
            result.transitions.push_back(edge);
        } else throw std::invalid_argument("Unknown calibrated cost row");
        if (row >> label) throw std::invalid_argument("Unexpected calibrated cost column");
    }
    return result;
}
}

int main(int argc,char* argv[]) {
    try {
        std::map<std::string,std::string> args;
        const std::set<std::string> allowed{"output","run-id","source-label","initial-size","operations","clients","rate","reads-bps","ranges-bps","inserts-bps","overwrites-bps","deletes-bps","failed-deletes-bps","hit-bps","selectivity-bps","value-bytes","seed","reuse-deleted","backend","initial","target","profile","sample-stride","arrival","start-id","window-ms","spin-us","maximum-pending","deadline-ms","settle-ms","repetition","execution-order","reversal","cancel","prefix-operations","prefix-reads-bps","prefix-ranges-bps","prefix-inserts-bps","prefix-overwrites-bps","prefix-deletes-bps","prefix-failed-deletes-bps","pressure-validation","backend-comparison","checked-replies","key-selection","trace-only","key-file","scalability","phases","control","cost-table","horizon-ops","temporary-budget","minimum-net-ns","controller-window","persistent-windows","cooldown-windows","switch-key-at","compact-operations","drift-enter-bps","drift-exit-bps","drift-confirm-windows","detect-only","compress-replay","replay-batch","adaptive-schedule","latency-target-us","burst-arrivals","admission-table","selective-replay","scheduling-observer","stage-cost-table","memory-observations","event-memory","event-memory-threshold","event-memory-table","event-memory-budget","controlled-log-bytes","cancel-after-snapshot"};
        for(int i=1;i<argc;++i) {
            std::string key=argv[i];
            if(key=="--help") {std::cout<<"ResearchPilot: --output FRESH_DIRECTORY --initial-size N --operations N --clients 1|4 --rate R --reads-bps N --ranges-bps N --inserts-bps N --overwrites-bps N --deletes-bps N --failed-deletes-bps N --value-bytes N --seed N --profile latency|convergence|full|bare --sample-stride N --initial bplus|pgm --reversal snapshot|build|early-replay|late-replay|ready --cancel true|false\n";return 0;}
            if(key.substr(0,2)!="--"||!allowed.count(key.substr(2))||i+1>=argc||!args.emplace(key.substr(2),argv[++i]).second)throw std::invalid_argument("Unknown/duplicate/missing research argument");
        }
        const auto get=[&](const std::string& k,const std::string& fallback){auto it=args.find(k);return it==args.end()?fallback:it->second;};
        const auto number=[&](const std::string& k,std::size_t fallback){const auto text=get(k,std::to_string(fallback));if(text.empty()||text.find_first_not_of("0123456789")!=std::string::npos)throw std::invalid_argument("Expected unsigned research number");auto n=std::stoull(text);if(n>1000000000ULL)throw std::invalid_argument("Research number too large");return static_cast<std::size_t>(n);};
        const auto boolean=[&](const std::string& k,bool fallback){auto text=get(k,fallback?"true":"false");if(text!="true"&&text!="false")throw std::invalid_argument("Expected research boolean");return text=="true";};
        ResearchWorkloadSpec s;
        s.initial_population=number("initial-size",1024);s.total_operations=number("operations",8000);s.clients=number("clients",1);
        std::size_t used=0;auto rate=get("rate","10000");s.offered_ops_per_second=std::stod(rate,&used);if(used!=rate.size())throw std::invalid_argument("Invalid rate");
        s.point_read_bps=number("reads-bps",2000);s.range_bps=number("ranges-bps",0);s.new_insert_bps=number("inserts-bps",1000);s.overwrite_bps=number("overwrites-bps",6000);s.delete_bps=number("deletes-bps",1000);s.failed_delete_bps=number("failed-deletes-bps",0);
        s.point_hit_bps=number("hit-bps",9500);s.range_selectivity_bps=number("selectivity-bps",100);s.value_bytes=number("value-bytes",32);s.seed=static_cast<std::uint32_t>(number("seed",2026));s.reuse_deleted_keys=boolean("reuse-deleted",true);
        s.prefix_operations=number("prefix-operations",0);
        const std::array<std::string,6> prefix_keys{"prefix-reads-bps","prefix-ranges-bps","prefix-inserts-bps","prefix-overwrites-bps","prefix-deletes-bps","prefix-failed-deletes-bps"};
        for(std::size_t k=0;k<6;++k)s.prefix_bps[k]=number(prefix_keys[k],s.prefix_bps[k]);
        std::istringstream phases(get("phases", ""));
        for (std::string segment; std::getline(phases, segment, ';');) {
            for (auto& ch : segment) if (ch == ':') ch = ' ';
            std::istringstream values(segment);
            std::size_t length;
            unsigned point, range, update;
            if (!(values >> length >> point >> range >> update) || (values >> segment))
                throw std::invalid_argument("Expected phase length:point-bps:range-bps:overwrite-bps");
            s.phases.push_back({length, {point, range, 0, update, 0, 0}});
        }
        const auto key_selection = get("key-selection", "uniform");
        if (key_selection != "uniform" && key_selection != "hot")
            throw std::invalid_argument("Invalid research key selection");
        s.hot_keys = key_selection == "hot";
        s.switch_key_selection_at = number("switch-key-at", 0);
        if (args.count("key-file")) s.dataset_keys = load_research_keys(get("key-file", ""), s.initial_population);
        const auto clients = s.clients;
        const bool scalability = boolean("scalability", false);
        if (scalability) {
            if (s.new_insert_bps || s.delete_bps || s.failed_delete_bps || s.prefix_operations || !s.dataset_keys.empty())
                throw std::invalid_argument("Scalability traces use a fixed synthetic key set and overwrite-only mutations");
            s.clients = 1; // Generate the same aggregate trace independently of worker count.
        }
        const auto workload=generate_research_workload(s);
        WorkloadDriftOptions detector;
        detector.enter_distance = number("drift-enter-bps", 2000) / 10000.;
        detector.exit_distance = number("drift-exit-bps", 1200) / 10000.;
        detector.confirmation_windows = number("drift-confirm-windows", 2);
        if (boolean("detect-only", false)) {
            const auto window = number("controller-window", 64);
            if (window < detector.minimum_operations || window > workload.trace.operations.size())
                throw std::invalid_argument("Detector requires a sufficient observation window");
            detect_trace(workload.trace, detector, window);
            return 0;
        }
        if (boolean("trace-only", false)) {
            std::cout << workload.trace.fingerprint << '\n';
            return 0;
        }
        const auto output=get("output","");if(output.empty()||std::filesystem::exists(output))throw std::runtime_error("Specify a fresh output directory");
        const auto family = [](const std::string& name) {
            if (name == "bplus") return IndexChoice::BPlusTree;
            if (name == "pgm") return IndexChoice::PGM;
            if (name == "official") return IndexChoice::OfficialDynamicPGM;
            throw std::invalid_argument("Invalid research index family");
        };
        const auto source = family(get("initial", "bplus"));
        const auto point=get("reversal","");
        if(!point.empty()) {
            if (source == IndexChoice::OfficialDynamicPGM) throw std::invalid_argument("Stage reversal uses native families");
            const auto r=run_research_reversal(workload,source,point,boolean("cancel",true));
            write_research_reversal(output,r);write_research_workload_metadata(output,workload);
            std::cout<<"PASS stage-controlled reversal; handshake timing is mechanism-only.\n";return 0;
        }
        PerformanceOptions o;o.run_id=get("run-id","research-pilot");o.source_label=get("source-label","unrecorded-working-tree");
        o.pressure_validation=boolean("pressure-validation",false);
        o.backend_comparison = boolean("backend-comparison", false);
        o.compact_operation_csv = boolean("compact-operations", false);
        o.migration.compress_detached_replay = boolean("compress-replay", false);
        o.migration.selective_detached_replay = boolean("selective-replay", false);
        if (o.migration.selective_detached_replay && o.migration.compress_detached_replay)
            throw std::invalid_argument("Choose one detached replay policy");
        o.migration.replay_batch_size = number("replay-batch", 64);
        o.burst_arrivals = boolean("burst-arrivals", false);
        o.scheduling_measurement = args.count("latency-target-us") != 0;
        o.scheduling_latency_target = std::chrono::microseconds(number("latency-target-us", 250));
        if (o.scheduling_latency_target.count() <= 0) throw std::invalid_argument("Positive latency target required");
        const auto scheduling_observer = get("scheduling-observer", "");
        const bool adaptive_schedule = boolean("adaptive-schedule", false);
        if (!scheduling_observer.empty() && (adaptive_schedule ||
            (scheduling_observer != "measure" && scheduling_observer != "fixed")))
            throw std::invalid_argument("Choose adaptive scheduling, measure, or fixed");
        if (adaptive_schedule || !scheduling_observer.empty()) {
            o.scheduling_measurement = true;
            o.migration.scheduler = MigrationSchedulingOptions{o.scheduling_latency_target};
            if (scheduling_observer == "measure") o.migration.scheduler->mode = MigrationSchedulingMode::MeasureOnly;
            if (scheduling_observer == "fixed") o.migration.scheduler->mode = MigrationSchedulingMode::FixedBudget;
        }
        o.memory_observations = boolean("memory-observations", false);
        o.migration.observe_memory_components = o.memory_observations;
        o.migration.event_memory_profile = boolean("event-memory", false);
        o.migration.event_memory_threshold = number("event-memory-threshold", 0);
        o.cancel_after_snapshot = boolean("cancel-after-snapshot", false);
        std::optional<MigrationMemoryBudget> event_budget;
        if (args.count("event-memory-table") || args.count("event-memory-budget")) {
            event_budget.emplace();
            event_budget->limit_bytes = number("event-memory-budget", 0);
            std::ifstream file(get("event-memory-table", ""));
            if (!file || !event_budget->limit_bytes)
                throw std::invalid_argument("Event memory admission requires a table and a positive budget");
            for (std::string text; std::getline(file, text);) {
                std::istringstream row(text);
                std::string src, dst, extra;
                MigrationMemoryEstimate estimate{};
                if (!(row >> src) || src.front() == '#') continue;
                if (!(row >> dst >> estimate.entries >> estimate.peak_bytes_per_entry) || row >> extra)
                    throw std::invalid_argument("Invalid event-memory table row");
                estimate.source = family(src);
                estimate.target = family(dst);
                event_budget->estimates.push_back(estimate);
            }
            if (event_budget->estimates.empty()) throw std::invalid_argument("Event memory table is empty");
        }
        o.scalability = scalability;
        o.checked_replies = boolean("checked-replies", false);
        o.followup_transitions = o.backend_comparison;
        o.initial=source;
        o.target=family(get("target", source == IndexChoice::BPlusTree ? "pgm" : "bplus"));
        const auto backend=get("backend","online");
        if(backend=="online")o.backend=PerformanceBackend::Online;else if(backend=="bplus")o.backend=PerformanceBackend::BPlusTree;else if(backend=="pgm")o.backend=PerformanceBackend::PGM;else if(backend=="official")o.backend=PerformanceBackend::OfficialDynamicPGM;else throw std::invalid_argument("Invalid research backend");
        const auto arrival=get("arrival","scheduled");if(arrival=="scheduled")o.arrival=ArrivalMode::Scheduled;else if(arrival=="unlimited")o.arrival=ArrivalMode::Unlimited;else if(arrival=="direct")o.arrival=ArrivalMode::Direct;else throw std::invalid_argument("Invalid arrival");
        const auto profile=get("profile","convergence");
        o.measurement_profile=profile;
        if(profile=="latency") {o.telemetry=false;o.resource_sampling=false;}
        else if(profile=="convergence") {o.latency_sample_stride=number("sample-stride",32);o.completion_only_timing=true;}
        else if(profile=="full") {o.latency_sample_stride=number("sample-stride",1);}
        else if(profile=="bare") {o.latency_sampling=false;o.telemetry=false;o.resource_sampling=false;}
        else throw std::invalid_argument("Invalid measurement profile");
        o.clients=clients;o.offered_operations_per_second=s.offered_ops_per_second;o.manual_start_id=number("start-id",65);
        o.telemetry_window=std::chrono::milliseconds(number("window-ms",1));o.spin_window=std::chrono::microseconds(number("spin-us",0));o.operation_csv=true;
        o.migration.maximum_pending_mutations=number("maximum-pending",4096);o.migration.migration_timeout=std::chrono::milliseconds(number("deadline-ms",30000));o.settle_timeout=std::chrono::milliseconds(number("settle-ms",5000));
        const auto control = get("control", "manual");
        if (control == "legacy" || control == "controller") o.control = PerformanceControl::Controller;
        else if (control == "cost" || control == "cost-three" || control == "drift" || control == "admission") {
            const bool drift = control == "drift";
            const bool admission = control == "admission";
            const bool three = control != "cost";
            o.control = admission ? PerformanceControl::FeasibilityAware : drift ? PerformanceControl::DriftAware : three ? PerformanceControl::CostAwareThree : PerformanceControl::CostAware;
            if (drift) o.controller.drift = detector;
            o.controller.cost = load_costs(get("cost-table", ""));
            auto& cost = *o.controller.cost;
            if (args.count("stage-cost-table")) cost.stage_profiles = load_stage_profiles(get("stage-cost-table", ""));
            cost.include_official = three;
            cost.request_rate = s.offered_ops_per_second;
            cost.horizon_operations = number("horizon-ops", 4096);
            cost.temporary_budget_bytes = number("temporary-budget", 32 * 1024 * 1024);
            if (admission) {
                o.controller.admission = load_admission(get("admission-table", ""));
                o.controller.admission->stage_profiles = cost.stage_profiles;
                o.controller.admission->pending_limit = o.migration.maximum_pending_mutations;
                o.controller.admission->memory_budget_bytes = cost.temporary_budget_bytes;
            }
            cost.minimum_net_ns = number("minimum-net-ns", 100000);
            cost.max_pending_mutations = o.migration.maximum_pending_mutations;
            cost.migration_budget_ns = std::min<double>(cost.migration_budget_ns,
                std::chrono::duration_cast<std::chrono::nanoseconds>(o.migration.migration_timeout).count());
        } else if (control != "manual") throw std::invalid_argument("Invalid controller mode");
        if (event_budget) {
            if (o.controller.admission) o.controller.admission->event_memory_budget = std::move(event_budget);
            else if (o.control == PerformanceControl::Manual && o.backend == PerformanceBackend::Online) {
                o.controlled_memory_budget = std::move(event_budget);
                if (args.count("controlled-log-bytes")) o.controlled_projected_log_bytes = number("controlled-log-bytes", 0);
            } else throw std::invalid_argument("Event memory budget requires an admission or controlled online arm");
        }
        o.controller.window_size = number("controller-window", 64);
        o.controller.persistence_windows = number("persistent-windows", 2);
        o.controller.cooldown_windows = number("cooldown-windows", 2);
        o.repetition=number("repetition",1);o.execution_order=number("execution-order",1);
        const auto result=run_performance(workload.trace,o);
        write_performance_results(output,result);write_research_workload_metadata(output,workload);
        if(!performance_result_valid(result)||result.new_key_inserts!=workload.operation_counts[2]||result.overwrites!=workload.operation_counts[3]||result.successful_deletes!=workload.operation_counts[4]||result.failed_deletes!=workload.operation_counts[5])throw std::runtime_error("Pilot validation/composition failed");
        std::cout<<"PASS research pilot; achieved="<<result.achieved_operations_per_second<<" ops/s; samples="<<result.service_latency.samples<<".\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
