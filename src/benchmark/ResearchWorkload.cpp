#include "ResearchWorkload.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <numeric>
#include <random>
#include <stdexcept>

std::vector<int> load_research_keys(const std::string& path, std::size_t expected_count) {
    std::ifstream file(path);
    if (!file) throw std::invalid_argument("Cannot open dataset key file");
    std::vector<int> keys;
    for (std::string line; std::getline(file, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        int key = 0;
        const auto end = line.data() + line.size();
        const auto parsed = std::from_chars(line.data(), end, key);
        if (parsed.ec != std::errc{} || parsed.ptr != end || (!keys.empty() && key <= keys.back()) ||
            keys.size() == expected_count)
            throw std::invalid_argument("Dataset keys must be sorted unique signed integers");
        keys.push_back(key);
    }
    if (file.bad() || keys.size() != expected_count)
        throw std::invalid_argument("Dataset key count differs from configured initial size");
    return keys;
}

void validate_research_workload(const ResearchWorkloadSpec& s) {
    const std::array<unsigned,6> weights{s.point_read_bps,s.range_bps,s.new_insert_bps,s.overwrite_bps,s.delete_bps,s.failed_delete_bps};
    if (!s.initial_population || s.initial_population > 1048576 || !s.total_operations || s.total_operations > 1000000 ||
        (s.clients != 1 && s.clients != 4) || s.initial_population < s.clients ||
        !std::isfinite(s.offered_ops_per_second) || s.offered_ops_per_second <= 0 ||
        !s.value_bytes || s.value_bytes > 4096 || s.point_hit_bps > 10000 || s.range_selectivity_bps > 10000 ||
        std::any_of(weights.begin(),weights.end(),[](auto n){return n>10000;}) ||
        std::accumulate(weights.begin(),weights.end(),0ULL) != 10000)
        throw std::invalid_argument("Invalid numeric research workload specification");
    if(s.prefix_operations>=s.total_operations || s.switch_key_selection_at > s.total_operations ||
        std::any_of(s.prefix_bps.begin(),s.prefix_bps.end(),[](auto n){return n>10000;}) ||
        std::accumulate(s.prefix_bps.begin(),s.prefix_bps.end(),0ULL)!=10000)
        throw std::invalid_argument("Invalid numeric prefix composition");
    if (s.delete_bps > s.new_insert_bps &&
        s.total_operations * static_cast<std::uint64_t>(s.delete_bps-s.new_insert_bps) / 10000 >= s.initial_population-s.clients)
        throw std::invalid_argument("Delete mix exhausts population: shorten trace or balance inserts");
    if (!s.dataset_keys.empty() && (s.dataset_keys.size() != s.initial_population || s.clients != 1 ||
            s.new_insert_bps || s.delete_bps || s.failed_delete_bps || s.prefix_operations ||
            !std::is_sorted(s.dataset_keys.begin(), s.dataset_keys.end()) ||
            std::adjacent_find(s.dataset_keys.begin(), s.dataset_keys.end()) != s.dataset_keys.end()))
        throw std::invalid_argument("Dataset studies require sorted unique keys and a single-client read/overwrite trace");
}
ResearchWorkload generate_research_workload(const ResearchWorkloadSpec& s) {
    validate_research_workload(s);
    ResearchWorkload w; w.spec=s; w.peak_population=s.initial_population;
    std::mt19937 rng(s.seed);
    auto value=[&] { std::string v(s.value_bytes,' '); for(char& c:v)c=static_cast<char>('a'+rng()%26);return v; };
    std::vector<Index::Entry> initial;
    std::vector<std::vector<int>> live(s.clients), deleted(s.clients);
    std::vector<int> next(s.clients);
    for(std::size_t i=0;i<s.initial_population;++i) {
        const int key = s.dataset_keys.empty() ? static_cast<int>(i) : s.dataset_keys[i];
        initial.emplace_back(key, value());
        live[i%s.clients].push_back(key);
    }
    for(std::size_t c=0;c<s.clients;++c) {
        next[c]=static_cast<int>(s.initial_population);
        while(static_cast<std::size_t>(next[c])%s.clients!=c)++next[c];
    }
    const std::array<unsigned,6> weights{s.point_read_bps,s.range_bps,s.new_insert_bps,s.overwrite_bps,s.delete_bps,s.failed_delete_bps};
    // Allocate exact total counts by largest remainder, then deterministically shuffle.
    std::vector<unsigned> kinds;
    const auto append_segment=[&](std::size_t length,const std::array<unsigned,6>& mix) {
        std::array<std::uint64_t,6> remainders{};std::array<std::size_t,6> counts{};std::size_t allocated=0;
        for(std::size_t k=0;k<6;++k) {auto n=length*static_cast<std::uint64_t>(mix[k]);counts[k]=n/10000;remainders[k]=n%10000;allocated+=counts[k];}
        while(allocated<length) {auto k=static_cast<std::size_t>(std::max_element(remainders.begin(),remainders.end())-remainders.begin());++counts[k];remainders[k]=0;++allocated;}
        const auto begin=kinds.size();for(unsigned k=0;k<6;++k) {kinds.insert(kinds.end(),counts[k],k);w.operation_counts[k]+=counts[k];}
        for(std::size_t i=length;i>1;--i)std::swap(kinds[begin+i-1],kinds[begin+rng()%i]);
    };
    std::vector<std::size_t> ends;
    if (!s.phases.empty()) {
        if (s.prefix_operations || s.clients != 1) throw std::invalid_argument("Invalid explicit phase configuration");
        for (const auto& [length, mix] : s.phases) {
            if (!length || length > s.total_operations - kinds.size() ||
                std::accumulate(mix.begin(), mix.end(), 0ULL) != 10000 ||
                mix[2] || mix[4] || mix[5])
                throw std::invalid_argument("Explicit phases require bounded read/overwrite workloads");
            append_segment(length, mix);
            ends.push_back(kinds.size());
        }
        if (kinds.size() != s.total_operations) throw std::invalid_argument("Phase lengths do not cover trace");
    } else {
        if(s.prefix_operations)append_segment(s.prefix_operations,s.prefix_bps);
        append_segment(s.total_operations-s.prefix_operations,weights);
    }
    std::size_t population=s.initial_population;
    std::vector<TraceOperation> requests;requests.reserve(s.total_operations);
    for(std::size_t i=0;i<s.total_operations;++i) {
        const auto c=i%s.clients;auto& keys=live[c];auto& dead=deleted[c];
        const auto pick = [&] {
            const bool switched = s.switch_key_selection_at && i + 1 >= s.switch_key_selection_at;
            if (s.hot_keys != switched && rng() % 10 < 9)
                return rng() % std::max<std::size_t>(1, keys.size() / 10);
            return rng() % keys.size();
        };
        ChangingWorkloadRequest request{OperationType::PointLookup,0,0,{}};
        if(keys.empty() && kinds[i]!=2 && kinds[i]!=5)throw std::invalid_argument("Client key pool exhausted by this deterministic mix; increase initial population");
        switch(kinds[i]) {
        case 0: {
            const bool hit=rng()%10000<s.point_hit_bps;
            if (hit) request.key = keys[pick()];
            else if (s.dataset_keys.empty()) request.key = -static_cast<int>(i + 1);
            else if (keys.front() > std::numeric_limits<int>::min()) request.key = keys.front() - 1;
            else {
                auto gap = std::adjacent_find(keys.begin(), keys.end(), [](int a, int b) { return a + 1 != b; });
                request.key = gap == keys.end() ? keys.back() + 1 : *gap + 1;
            }
            w.point_hits+=hit;w.point_misses+=!hit;break;
        }
        case 1: {
            request.operation=OperationType::RangeQuery;
            const auto first = pick();
            const auto width = (s.initial_population*s.range_selectivity_bps+9999)/10000;
            request.key = keys[first];
            request.upper_key = s.dataset_keys.empty() ? request.key + static_cast<int>(width)
                : keys[std::min(first + width, keys.size() - 1)];
            break;
        }
        case 2: {
            request.operation=OperationType::Insert;
            if(s.reuse_deleted_keys&&!dead.empty()) {request.key=dead.back();dead.pop_back();}
            else {request.key=next[c];next[c]+=static_cast<int>(s.clients);}
            keys.push_back(request.key);request.value=value();++population;w.peak_population=std::max(w.peak_population,population);break;
        }
        case 3: request.operation=OperationType::Insert;request.key=keys[pick()];request.value=value();break;
        case 4: {
            request.operation=OperationType::Delete;auto position=pick();request.key=keys[position];
            dead.push_back(request.key);keys[position]=keys.back();keys.pop_back();--population;break;
        }
        case 5: request.operation=OperationType::Delete;request.key=-static_cast<int>(i+1);break;
        }
        auto phase = s.prefix_operations && i >= s.prefix_operations ? 2U : 1U;
        if (!ends.empty()) phase = static_cast<unsigned>(std::upper_bound(ends.begin(), ends.end(), i) - ends.begin()) + 1;
        requests.push_back({i+1,phase,std::move(request)});
    }
    w.trace=prepare_workload_trace(std::move(initial),std::move(requests),s.seed);
    w.trace.generator=s.dataset_keys.empty() ? (s.hot_keys ? "ResearchHotOwnedKeysV1" : "ResearchUniformOwnedKeysV1")
        : (s.hot_keys ? "ResearchDatasetHotKeysV1" : "ResearchDatasetUniformKeysV1");
    if(w.trace.new_key_inserts!=w.operation_counts[2]||w.trace.existing_key_updates!=w.operation_counts[3]||w.trace.successful_deletes!=w.operation_counts[4])
        throw std::logic_error("Research mutation composition mismatch");
    return w;
}
void write_research_workload_metadata(const std::string& directory,const ResearchWorkload& w) {
    const auto path=std::filesystem::path(directory)/"research_workload.csv";
    if(std::filesystem::exists(path))throw std::runtime_error("Refusing existing research metadata");
    std::ofstream f(path);if(!f)throw std::runtime_error("Cannot write research metadata");
    const auto& s=w.spec;f<<std::boolalpha<<std::setprecision(17);
    f<<"ResearchSchemaVersion,Generator,Seed,TraceFingerprint,InitialPopulation,TotalOperations,Clients,OfferedOpsPerSecond,PointReadBps,RangeBps,SuccessfulMutationBps,NewInsertBps,OverwriteBps,SuccessfulDeleteBps,FailedDeleteBps,NewInsertFractionAmongSuccessfulMutations,OverwriteFractionAmongSuccessfulMutations,DeleteFractionAmongSuccessfulMutations,ValueBytes,KeyDistribution,RequestedPointHitBps,RangeSelectivityBps,RangeSelectivityDefinition,ReuseDeletedKeys,PointReads,RangeQueries,NewKeyInserts,Overwrites,SuccessfulDeletes,FailedDeletes,Reinserts,PointHitsSequential,PointMissesSequential,PeakLogicalPopulation,FinalLogicalPopulation\n";
    const std::array<unsigned,6> suffix{s.point_read_bps,s.range_bps,s.new_insert_bps,s.overwrite_bps,s.delete_bps,s.failed_delete_bps};
    std::array<double,6> overall{};
    for(std::size_t k=0;k<6;++k) {
        if (s.phases.empty()) overall[k]=(s.prefix_operations*static_cast<double>(s.prefix_bps[k])+
            (s.total_operations-s.prefix_operations)*static_cast<double>(suffix[k]))/s.total_operations;
        else for (const auto& [length, mix] : s.phases)
            overall[k] += static_cast<double>(length) * mix[k] / s.total_operations;
    }
    const auto mutations=overall[2]+overall[3]+overall[4];
    f<<1<<','<<w.trace.generator<<','<<s.seed<<','<<w.trace.fingerprint<<','<<s.initial_population<<','<<s.total_operations<<','<<s.clients<<','<<s.offered_ops_per_second<<','<<overall[0]<<','<<overall[1]<<','<<mutations<<','<<overall[2]<<','<<overall[3]<<','<<overall[4]<<','<<overall[5]<<',';
    if(mutations) {f<<overall[2]/mutations;}
    f<<',';
    if(mutations) {f<<overall[3]/mutations;}
    f<<',';
    if(mutations)f<<overall[4]/mutations;
    f<<','<<s.value_bytes<<','<<(s.hot_keys ? "NinetyPercentFirstDecileLiveSlots" : "PseudoUniformModuloOwnedLiveKeys")<<','
     <<s.point_hit_bps<<','<<s.range_selectivity_bps<<','
     <<(s.dataset_keys.empty() ? "NominalWidthRelativeToInitialKeyDomain" : "AdjacentKeysFromSelectedStart")
     <<','<<s.reuse_deleted_keys;
    for(auto n:w.operation_counts)f<<','<<n;
    f<<','<<w.trace.reinsert_after_delete<<','<<w.point_hits<<','<<w.point_misses<<','<<w.peak_population<<','<<w.trace.final_reference.size()<<'\n';
    f.flush();if(!f)throw std::runtime_error("Research metadata write failed");
    const auto phase_path=std::filesystem::path(directory)/"research_phases.csv";
    if(std::filesystem::exists(phase_path))throw std::runtime_error("Existing research phase metadata");
    std::ofstream phases(phase_path);if(!phases)throw std::runtime_error("Cannot write phase metadata");
    phases<<"Phase,FirstOperationId,LastOperationId,PointReadBps,RangeBps,NewInsertBps,OverwriteBps,SuccessfulDeleteBps,FailedDeleteBps\n";
    const auto phase_row=[&](std::size_t phase,std::size_t begin,std::size_t end,const auto& mix){phases<<phase<<','<<begin<<','<<end;for(auto n:mix)phases<<','<<n;phases<<'\n';};
    if (s.phases.empty()) {
        if(s.prefix_operations)phase_row(1,1,s.prefix_operations,s.prefix_bps);
        phase_row(s.prefix_operations?2:1,s.prefix_operations+1,s.total_operations,suffix);
    } else {
        std::size_t start = 1, phase = 1;
        for (const auto& [length, mix] : s.phases) {
            phase_row(phase++, start, start + length - 1, mix);
            start += length;
        }
    }
    phases.flush();if(!phases)throw std::runtime_error("Phase metadata write failed");
}
