#pragma once
#include "ResearchWorkload.h"
#include "PerformanceRunner.h"

struct ResearchReversalResult {
    std::string point;
    bool cancellation_enabled=false, requested=false, accepted=false;
    bool original_authoritative=false, exact_final_state=false, cleanup_complete=false, restart_succeeded=false, teardown_complete=false;
    OnlineMigrationStatus at_request, terminal, restart;
    std::size_t construction_progress_entries=0;
    std::chrono::nanoseconds request_to_terminal{0};
    LatencySummary foreground_latency;
    LatencySummary post_decision_latency;
    RunResources resources;
};
// A bounded handshake-based mechanism pilot, not natural open-loop performance.
ResearchReversalResult run_research_reversal(const ResearchWorkload&,IndexChoice,const std::string&,bool);
void write_research_reversal(const std::string&,const ResearchReversalResult&);
