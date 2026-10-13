#include "MatchedWorkloadExperiment.h"
#include "BenchmarkReporter.h"

#include <iostream>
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
        for (int argument = 1; argument < argc; ++argument) {
            const std::string option = argv[argument];
            if (option == "--help") {
                std::cout << "AdaptiveCoreMatchedExperiment --mode controlled|workload --clients 1|4 --initial bplus|pgm "
                    "--initial-size N --phases N,N,N --seed N --start-after N --window N --persistence N --cooldown N "
                    "--run-id ID --source-label LABEL --output DIRECTORY\n";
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
            else if (option == "--run-id") run_prefix = value;
            else if (option == "--source-label") config.source_label = value;
            else if (option == "--output") output = value;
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
        const auto trace = generate_matched_trace(initial_count, phases, seed); // Once, before every baseline.
        std::vector<MatchedRunResult> runs;
        for (auto variant : {MatchedConfiguration::FixedBPlusTree, MatchedConfiguration::FixedPGM,
                             MatchedConfiguration::AdaptiveIndex, MatchedConfiguration::OnlineAdaptive,
                             MatchedConfiguration::ForcedSynchronous}) {
            if (variant == MatchedConfiguration::ForcedSynchronous && config.mode != MatchedMode::Controlled) continue;
            config.configuration = variant;
            config.run_id = run_prefix + "-" + matched_configuration_name(variant);
            runs.push_back(ChangingWorkloadExperiment::run_matched(trace, config));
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
