#include "MatchedWorkloadExperiment.h"
#include "BenchmarkReporter.h"
#include "ResearchMeasurement.h"

#include <iostream>
#include <filesystem>
#include <limits>
#include <stdexcept>

namespace {
std::size_t number(const std::string& value) {
    if (value.empty() || value.find_first_not_of("0123456789") != std::string::npos)
        throw std::invalid_argument("Expected unsigned integer");
    std::size_t consumed = 0;
    const auto parsed = std::stoull(value, &consumed);
    if (parsed > std::numeric_limits<std::size_t>::max()) throw std::invalid_argument("Integer too large");
    return static_cast<std::size_t>(parsed);
}
}
int main(int argc, char* argv[]) {
    try {
        MatchedExperimentConfig config;
        std::size_t initial_count = 128;
        std::array<std::size_t, 3> phases{256, 256, 256};
        std::uint32_t seed = 2026;
        std::string output;
        std::string run_prefix = "smoke";
        std::optional<MatchedConfiguration> single;
        for (int argument = 1; argument < argc; ++argument) {
            const std::string option = argv[argument];
            if (option == "--help") {
                std::cout << "AdaptiveCoreMatchedExperiment --mode controlled|workload --clients 1|4 --initial bplus|pgm "
                    "--initial-size N --phases N,N,N --seed N --start-after N --window N --persistence N --cooldown N "
                    "--run-id ID --source-label LABEL --output DIRECTORY "
                    "--configuration bplus|pgm|historical|online|forced --tier direct|checked|instrumented "
                    "--reversal-cancellation true|false "
                    "--repetition N --execution-order N\n";
                return 0;
            }
            if (++argument >= argc) throw std::invalid_argument("Missing option value");
            const std::string value = argv[argument];
            if (option == "--mode") {
                if (value != "controlled" && value != "workload") throw std::invalid_argument("Unknown mode");
                config.mode = value == "controlled" ? MatchedMode::Controlled : MatchedMode::WorkloadDriven;
            } else if (option == "--clients") config.clients = number(value);
            else if (option == "--initial") {
                if (value != "bplus" && value != "pgm") throw std::invalid_argument("Unknown initial family");
                config.initial_family = value == "pgm" ? IndexChoice::PGM : IndexChoice::BPlusTree;
            } else if (option == "--initial-size") initial_count = number(value);
            else if (option == "--seed") {
                const auto parsed = number(value);
                if (parsed > std::numeric_limits<std::uint32_t>::max()) throw std::invalid_argument("Seed too large");
                seed = static_cast<std::uint32_t>(parsed);
            } else if (option == "--start-after") config.controlled_start_after = number(value);
            else if (option == "--window") config.controller.window_size = number(value);
            else if (option == "--persistence") config.controller.persistence_windows = number(value);
            else if (option == "--cooldown") config.controller.cooldown_windows = number(value);
            else if (option == "--reversal-cancellation") {
                if (value != "true" && value != "false")
                    throw std::invalid_argument("Reversal cancellation must be true or false");
                config.controller.workload_reversal_cancellation = value == "true";
            }
            else if (option == "--run-id") run_prefix = value;
            else if (option == "--source-label") config.source_label = value;
            else if (option == "--output") output = value;
            else if (option == "--tier") config.measurement_tier = value;
            else if (option == "--repetition") config.repetition = number(value);
            else if (option == "--execution-order") config.execution_order = number(value);
            else if (option == "--configuration") {
                if (value == "bplus") single = MatchedConfiguration::FixedBPlusTree;
                else if (value == "pgm") single = MatchedConfiguration::FixedPGM;
                else if (value == "historical") single = MatchedConfiguration::AdaptiveIndex;
                else if (value == "online") single = MatchedConfiguration::OnlineAdaptive;
                else if (value == "forced") single = MatchedConfiguration::ForcedSynchronous;
                else throw std::invalid_argument("Unknown configuration");
            }
            else if (option == "--phases") {
                std::size_t begin = 0;
                for (std::size_t phase = 0; phase < 3; ++phase) {
                    const auto end = value.find(',', begin);
                    if ((phase < 2 && end == std::string::npos) || (phase == 2 && end != std::string::npos))
                        throw std::invalid_argument("Expected exactly three phase lengths");
                    phases[phase] = number(value.substr(begin, end == std::string::npos ? end : end - begin));
                    begin = end == std::string::npos ? value.size() : end + 1;
                }
            } else throw std::invalid_argument("Unknown option: " + option);
        }
        if (output.empty()) throw std::invalid_argument("Specify a fresh --output directory");
        if (config.measurement_tier == "instrumented" && !single)
            throw std::invalid_argument("Resource measurements require exactly one --configuration per process");
        const std::filesystem::path directory(output);
        if (!directory.parent_path().empty()) std::filesystem::create_directories(directory.parent_path());
        if (!std::filesystem::create_directory(directory)) throw std::runtime_error("Output directory already exists");
        config.fresh_process = single.has_value(); // This entry point executes just one run when selected.
        const auto trace_started = std::chrono::steady_clock::now();
        const auto trace = generate_matched_trace(initial_count, phases, seed); // Once, before every baseline.
        const auto trace_ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - trace_started).count();
        std::vector<MatchedRunResult> runs;
        for (auto variant : {MatchedConfiguration::FixedBPlusTree, MatchedConfiguration::FixedPGM,
                             MatchedConfiguration::AdaptiveIndex, MatchedConfiguration::OnlineAdaptive,
                             MatchedConfiguration::ForcedSynchronous}) {
            if (single && variant != *single) continue;
            if (variant == MatchedConfiguration::ForcedSynchronous && config.mode != MatchedMode::Controlled) continue;
            config.configuration = variant;
            config.run_id = run_prefix + "-" + matched_configuration_name(variant);
            runs.push_back(run_research_measurement(trace, config));
            runs.back().trace_prepare_ns = trace_ns;
        }
        BenchmarkReporter::write_matched_csv(output, runs);
        bool correct = true;
        for (const auto& run : runs) {
            const bool passed = run.exact_reference_equal && run.result_mismatch_count == 0 &&
                run.trace_execution_complete && !run.duplicate_execution && !run.parity_violation && run.teardown_complete;
            correct = correct && passed;
            std::cout << run.config.run_id << ": operations=" << run.total_operations << ", correctness="
                << (passed ? "PASS" : "FAIL") << ", migrations=" << run.migrations.size() << '\n';
        }
        std::cout << "Harness smoke only; no publication claim. CSV directory: " << output << '\n';
        return correct ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
