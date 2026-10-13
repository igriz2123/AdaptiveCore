#pragma once
#include "MatchedWorkloadExperiment.h"
// Additive wrapper: checked/instrumented keep the locked request scheduler.
// Direct is a one-client fixed-backend calibration control only.
MatchedRunResult run_research_measurement(const WorkloadTrace& trace, const MatchedExperimentConfig& config);
