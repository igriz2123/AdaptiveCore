#include "PerformanceRunner.h"
#include <filesystem>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
std::size_t number(const std::string& s) {
    if (s.empty() || s.find_first_not_of("0123456789") != std::string::npos) throw std::invalid_argument("Expected unsigned integer");
    const auto value = std::stoull(s);
    if (value > std::numeric_limits<std::size_t>::max()) throw std::out_of_range("Integer too large");
    return static_cast<std::size_t>(value);
}
bool boolean(const std::string& s) { if (s == "true") return true; if (s == "false") return false; throw std::invalid_argument("Expected true or false"); }
IndexChoice family(const std::string& s) { if (s == "bplus") return IndexChoice::BPlusTree; if (s == "pgm") return IndexChoice::PGM; throw std::invalid_argument("Family must be bplus or pgm"); }
}
int main(int argc, char* argv[]) {
    try {
        PerformanceOptions o;
        std::size_t initial = 1024;
        std::array<std::size_t,3> phases{8000,8000,8000};
        std::uint32_t seed = 2026;
        std::string output;
        o.run_id = "performance";
        for (int i = 1; i < argc; ++i) {
            const std::string option = argv[i];
            if (option == "--help") {
                std::cout << "AdaptiveCorePerformanceExperiment --backend bplus|pgm|historical|online --arrival direct|unlimited|scheduled --rate OPS_PER_SECOND "
                    "--clients 1|4 --control manual|controller|no-cancel --initial bplus|pgm --target bplus|pgm --manual-start-id N "
                    "--initial-size N --phases N,N,N --seed N --window-ms N --spin-us 0..1000 --latency true|false --telemetry true|false "
                    "--resources true|false --operation-csv true|false --sample-stride N --completion-only true|false "
                    "--followup-transitions true|false --run-id ID --source-label LABEL --output FRESH_DIRECTORY\n";
                return 0;
            }
            if (++i >= argc) throw std::invalid_argument("Missing option value");
            const std::string value = argv[i];
            if (option == "--backend") {
                if (value == "bplus") o.backend = PerformanceBackend::BPlusTree;
                else if (value == "pgm") o.backend = PerformanceBackend::PGM;
                else if (value == "historical") o.backend = PerformanceBackend::Historical;
                else if (value == "online") o.backend = PerformanceBackend::Online;
                else throw std::invalid_argument("Unknown backend");
            } else if (option == "--arrival") {
                if (value == "direct") o.arrival = ArrivalMode::Direct;
                else if (value == "unlimited") o.arrival = ArrivalMode::Unlimited;
                else if (value == "scheduled") o.arrival = ArrivalMode::Scheduled;
                else throw std::invalid_argument("Unknown arrival mode");
            } else if (option == "--control") {
                if (value == "manual") o.control = PerformanceControl::Manual;
                else if (value == "controller") o.control = PerformanceControl::Controller;
                else if (value == "no-cancel") o.control = PerformanceControl::ControllerNoCancellation;
                else throw std::invalid_argument("Unknown controller mode");
            } else if (option == "--rate") { std::size_t used = 0; o.offered_operations_per_second = std::stod(value,&used); if (used != value.size()) throw std::invalid_argument("Invalid offered rate"); }
            else if (option == "--clients") o.clients = number(value);
            else if (option == "--initial") o.initial = family(value);
            else if (option == "--target") o.target = family(value);
            else if (option == "--manual-start-id") o.manual_start_id = number(value);
            else if (option == "--initial-size") initial = number(value);
            else if (option == "--seed") { const auto n = number(value); if (n > UINT32_MAX) throw std::out_of_range("Seed too large"); seed = static_cast<std::uint32_t>(n); }
            else if (option == "--window-ms") o.telemetry_window = std::chrono::milliseconds(number(value));
            else if (option == "--spin-us") o.spin_window = std::chrono::microseconds(number(value));
            else if (option == "--latency") o.latency_sampling = boolean(value);
            else if (option == "--telemetry") o.telemetry = boolean(value);
            else if (option == "--resources") o.resource_sampling = boolean(value);
            else if (option == "--operation-csv") o.operation_csv = boolean(value);
            else if (option == "--sample-stride") o.latency_sample_stride = number(value);
            else if (option == "--completion-only") o.completion_only_timing = boolean(value);
            else if (option == "--followup-transitions") o.followup_transitions = boolean(value);
            else if (option == "--run-id") o.run_id = value;
            else if (option == "--source-label") o.source_label = value;
            else if (option == "--output") output = value;
            else if (option == "--repetition") o.repetition = number(value);
            else if (option == "--execution-order") o.execution_order = number(value);
            else if (option == "--controller-window") o.controller.window_size = number(value);
            else if (option == "--persistence") o.controller.persistence_windows = number(value);
            else if (option == "--cooldown") o.controller.cooldown_windows = number(value);
            else if (option == "--phases") {
                std::size_t begin = 0;
                for (std::size_t p = 0; p < phases.size(); ++p) {
                    const auto end = value.find(',',begin);
                    if ((p < 2 && end == std::string::npos) || (p == 2 && end != std::string::npos)) throw std::invalid_argument("Expected three phase lengths");
                    phases[p] = number(value.substr(begin,end == std::string::npos ? end : end-begin));
                    begin = end == std::string::npos ? value.size() : end+1;
                }
            } else throw std::invalid_argument("Unknown option: " + option);
        }
        if (output.empty() || std::filesystem::exists(output)) throw std::runtime_error("Specify a fresh --output directory");
        const auto trace = generate_matched_trace(initial,phases,seed);
        const auto result = run_performance(trace,o);
        write_performance_results(output,result);
        const bool valid = performance_result_valid(result);
        std::cout << o.run_id << ": " << (valid ? "PASS" : "FAIL") << ", achieved=" << result.achieved_operations_per_second
                  << " ops/s; performance mode validates final write-journal state, not concurrent read linearizability.\n";
        return valid ? 0 : 1;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
