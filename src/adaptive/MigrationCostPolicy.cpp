#include "MigrationCostPolicy.h"

#include <algorithm>
#include <cmath>

namespace {
bool finite_nonnegative(double value) { return std::isfinite(value) && value >= 0; }

bool size_in_range(std::size_t actual, std::size_t calibrated) {
    return calibrated > 0 && actual > 0 && actual >= static_cast<double>(calibrated) / 2 &&
        actual <= static_cast<double>(calibrated) * 2;
}

std::array<std::size_t, 4> counts(const WorkloadSnapshot& w) {
    return {w.point_lookups, w.range_queries, w.inserts, w.deletes};
}
}

std::optional<MigrationStageProfile> estimate_migration_stages(const MigrationStageProfiles& profiles,
    IndexChoice source, IndexChoice target, std::size_t entries) {
    const MigrationStageProfile* selected = nullptr;
    const auto distance = [entries](const auto& profile) { return std::abs(std::log(double(entries) / profile.entries)); };
    for (const auto& profile : profiles) {
        if (profile.source != source || profile.target != target || !size_in_range(entries, profile.entries)) continue;
        if (!selected || distance(profile) < distance(*selected)) selected = &profile;
    }
    if (!selected) return {};
    auto result = *selected;
    const double scale = double(entries) / result.entries;
    result.entries = entries;
    for (auto* value : {&result.snapshot_ns, &result.build_ns, &result.replay_ns, &result.catchup_ns,
                        &result.publication_ns, &result.reader_drain_ns, &result.reclamation_ns, &result.total_ns}) {
        *value *= scale;
        if (!finite_nonnegative(*value)) return {};
    }
    if (result.total_ns <= 0) return {};
    if (result.preparation_ns) {
        *result.preparation_ns *= scale;
        if (!finite_nonnegative(*result.preparation_ns)) return {};
    }
    return result;
}

const char* admission_outcome_name(AdmissionOutcome outcome) {
    switch (outcome) {
    case AdmissionOutcome::Admit: return "admit";
    case AdmissionOutcome::Defer: return "defer";
    case AdmissionOutcome::BacklogRisk: return "backlog risk";
    case AdmissionOutcome::MemoryRisk: return "memory risk";
    case AdmissionOutcome::InsufficientBenefit: return "insufficient benefit";
    case AdmissionOutcome::InsufficientEvidence: return "insufficient evidence";
    }
    return "unknown";
}

const char* memory_admission_outcome_name(MemoryAdmissionOutcome outcome) {
    switch (outcome) {
    case MemoryAdmissionOutcome::Admit: return "admit";
    case MemoryAdmissionOutcome::Hold: return "hold";
    case MemoryAdmissionOutcome::Defer: return "defer: retained migration memory";
    case MemoryAdmissionOutcome::Reject: return "reject: forecast exceeds budget";
    }
    return "unknown";
}

MemoryAdmissionDecision assess_memory_budget(const MigrationMemoryBudget& budget, IndexChoice source, IndexChoice target,
    std::size_t entries, std::optional<double> projected_log_bytes, std::size_t retained) {
    MemoryAdmissionDecision decision;
    if (!budget.limit_bytes || !projected_log_bytes || !finite_nonnegative(*projected_log_bytes)) return decision;
    const MigrationMemoryEstimate* profile = nullptr;
    const auto distance = [entries](std::size_t n) { return std::abs(std::log(double(entries) / n)); };
    for (const auto& row : budget.estimates) {
        if (row.source != source || row.target != target || !size_in_range(entries, row.entries)) continue;
        if (!profile || distance(row.entries) < distance(profile->entries)) profile = &row;
    }
    if (!profile || !finite_nonnegative(profile->peak_bytes_per_entry)) return decision;
    const auto forecast = entries * profile->peak_bytes_per_entry + *projected_log_bytes;
    if (!std::isfinite(forecast)) return decision;
    decision.predicted_bytes = forecast;
    decision.outcome = forecast > budget.limit_bytes ? MemoryAdmissionOutcome::Reject :
        forecast + retained > budget.limit_bytes ? MemoryAdmissionOutcome::Defer : MemoryAdmissionOutcome::Admit;
    return decision;
}

MigrationAdmissionDecision assess_admission(const MigrationAdmissionOptions& policy, IndexChoice source, IndexChoice target,
    std::size_t entries, std::size_t pending, std::optional<double> success_rate, std::optional<double> net_ns,
    double minimum_net_ns, std::size_t persistence, std::size_t horizon) {
    MigrationAdmissionDecision decision;
    decision.observed_mutations_per_second = success_rate;
    decision.net_ns = net_ns;
    decision.pending = pending;
    decision.persistence = persistence;
    decision.horizon = horizon;
    const AdmissionEstimate* edge = nullptr;
    for (const auto& estimate : policy.estimates) {
        if (estimate.source != source || estimate.target != target || !size_in_range(entries, estimate.entries)) continue;
        if (!edge || std::abs(std::log(double(entries) / estimate.entries)) <
                     std::abs(std::log(double(entries) / edge->entries))) edge = &estimate;
    }
    if (!edge || !success_rate || !finite_nonnegative(*success_rate) ||
        !std::isfinite(policy.burst_multiplier) || policy.burst_multiplier < 1 ||
        !policy.pending_limit || !finite_nonnegative(policy.memory_budget_bytes) ||
        !finite_nonnegative(policy.estimated_bytes_per_mutation) || !finite_nonnegative(edge->snapshot_ns) ||
        !finite_nonnegative(edge->construction_ns) || !finite_nonnegative(edge->preparation_ns) ||
        !finite_nonnegative(edge->temporary_bytes_per_entry)) return decision;
    const auto scale = double(entries) / edge->entries;
    decision.snapshot_ns = edge->snapshot_ns * scale;
    decision.construction_ns = edge->construction_ns * scale;
    decision.preparation_ns = edge->preparation_ns * scale;
    const auto stages = estimate_migration_stages(policy.stage_profiles, source, target, entries);
    if (stages) {
        decision.snapshot_ns = stages->snapshot_ns;
        decision.construction_ns = stages->build_ns;
        decision.preparation_ns = stages->preparation_ns;
    }
    const auto rate = *success_rate * policy.burst_multiplier / 1e9;
    decision.projected_pending = pending + rate * (*decision.snapshot_ns + *decision.construction_ns);
    const auto post_build_window = stages ? stages->catchup_ns : decision.preparation_ns.value_or(0.);
    decision.projected_peak_pending = std::max(*decision.projected_pending, pending + rate * post_build_window);
    decision.temporary_bytes = edge->temporary_bytes_per_entry * entries +
                               policy.estimated_bytes_per_mutation * *decision.projected_peak_pending;
    if (!std::isfinite(*decision.projected_peak_pending) || !std::isfinite(*decision.temporary_bytes)) return decision;
    if (policy.event_memory_budget) {
        const auto per_mutation = policy.estimated_bytes_per_mutation;
        decision.memory = assess_memory_budget(*policy.event_memory_budget, source, target, entries,
            per_mutation * (*decision.projected_peak_pending - pending), pending * per_mutation);
    }
    if (*decision.projected_peak_pending >= policy.pending_limit) decision.outcome = AdmissionOutcome::BacklogRisk;
    else if (*decision.temporary_bytes > policy.memory_budget_bytes) decision.outcome = AdmissionOutcome::MemoryRisk;
    else if (decision.memory && decision.memory->outcome == MemoryAdmissionOutcome::Reject) decision.outcome = AdmissionOutcome::MemoryRisk;
    else if (decision.memory && decision.memory->outcome == MemoryAdmissionOutcome::Defer) decision.outcome = AdmissionOutcome::Defer;
    else if (decision.memory && decision.memory->outcome == MemoryAdmissionOutcome::Hold) return decision;
    else if (net_ns && std::isfinite(*net_ns) && finite_nonnegative(minimum_net_ns))
        decision.outcome = *net_ns > minimum_net_ns ? AdmissionOutcome::Admit : AdmissionOutcome::InsufficientBenefit;
    return decision;
}

std::optional<double> forecast_service(const MigrationCostOptions& o, IndexChoice family,
                                       const WorkloadSnapshot& w, std::size_t entries, bool pessimistic) {
    if (!w.total_operations || w.total_operations < o.minimum_window_operations) return {};
    const auto n = counts(w);
    const double writes = (static_cast<double>(w.inserts) + w.deletes) / w.total_operations;
    const unsigned workload_class = writes == 0 ? 2U : writes >= .10 ? 1U : 0U;
    const ServiceEstimate* selected = nullptr;
    for (const auto& row : o.service) {
        if (row.family != family || row.workload_class != workload_class || !size_in_range(entries, row.entries)) continue;
        const auto distance = [entries](std::size_t expected) { return std::abs(std::log(double(entries) / expected)); };
        if (!selected || distance(row.entries) < distance(selected->entries)) selected = &row;
    }
    if (!selected) return {};
    double weighted = 0;
    std::size_t accounted = 0;
    for (std::size_t i = 0; i < n.size(); ++i) {
        if (!n[i]) continue;
        accounted += n[i];
        if (!selected->samples[i] || selected->samples[i] < o.minimum_calibration_samples ||
            !finite_nonnegative(selected->ns[i]) || !finite_nonnegative(selected->uncertainty_ns[i])) return {};
        const auto error = selected->uncertainty_ns[i];
        weighted += n[i] * std::max(0., selected->ns[i] + (pessimistic ? error : -error));
    }
    if (accounted != w.total_operations || !std::isfinite(weighted)) return {};
    return weighted / w.total_operations;
}

MigrationCostScore score_migration(const MigrationCostOptions& o, IndexChoice source, IndexChoice target,
                                   const WorkloadSnapshot& w, std::size_t entries, bool previous_guard) {
    MigrationCostScore result{};
    result.target = target;
    result.active_ns = forecast_service(o, source, w, entries, false);
    result.target_ns = forecast_service(o, target, w, entries, true);
    if (!result.active_ns || !result.target_ns) {
        result.reason = "insufficient service evidence";
        return result;
    }
    const auto edge = std::find_if(o.transitions.begin(), o.transitions.end(), [&](const auto& row) {
        return row.source == source && row.target == target && size_in_range(entries, row.entries);
    });
    if (edge == o.transitions.end() || !o.horizon_operations || !o.max_pending_mutations ||
        !finite_nonnegative(o.request_rate) || !finite_nonnegative(o.minimum_net_ns) ||
        !finite_nonnegative(o.temporary_budget_bytes) || !finite_nonnegative(o.migration_budget_ns) ||
        !finite_nonnegative(edge->construction_ns_per_entry) || !finite_nonnegative(edge->preparation_ns_per_entry) ||
        !finite_nonnegative(edge->replay_ns_per_mutation) || !finite_nonnegative(edge->overhead_ns) ||
        !finite_nonnegative(edge->temporary_bytes_per_entry)) {
        result.reason = "missing or invalid transition estimate or limits";
        return result;
    }
    const double construction = edge->construction_ns_per_entry * entries;
    const double preparation = edge->preparation_ns_per_entry * entries;
    const double mutation_rate = o.request_rate * ((double(w.inserts) + w.deletes) / w.total_operations);
    const double fixed = construction + preparation + edge->overhead_ns;
    const double replay_fraction = mutation_rate * edge->replay_ns_per_mutation / 1e9;
    if (!std::isfinite(replay_fraction) || replay_fraction >= .8) {
        result.reason = "estimated replay pressure too high";
        return result;
    }
    const auto stages = estimate_migration_stages(o.stage_profiles, source, target, entries);
    const auto model_total = fixed / (1. - replay_fraction);
    const double migration = (stages ? std::max(model_total, stages->total_ns) : model_total) * (previous_guard ? 2. : 1.);
    const double mutations = mutation_rate * migration / 1e9;
    const double temporary = edge->temporary_bytes_per_entry * entries + mutations * 192.;
    const double savings = (*result.active_ns - *result.target_ns) * o.horizon_operations;
    if (!std::isfinite(migration) || !std::isfinite(mutations) || !std::isfinite(temporary) ||
        !std::isfinite(savings)) {
        result.reason = "non-finite forecast";
        return result;
    }
    result.guaranteed_savings_ns = savings;
    result.migration_ns = migration;
    result.net_ns = savings - migration;
    result.stages = stages;
    result.construction_ns = stages ? stages->build_ns : construction;
    result.preparation_ns = stages ? stages->preparation_ns : std::optional<double>{preparation};
    result.replay_ns = stages ? stages->replay_ns : fixed * replay_fraction / (1. - replay_fraction);
    result.projected_mutations = mutations;
    result.temporary_bytes = temporary;
    if (temporary > o.temporary_budget_bytes || migration > o.migration_budget_ns ||
        mutations >= o.max_pending_mutations) result.reason = "resource forecast exceeds budget";
    else if (*result.net_ns <= o.minimum_net_ns) result.reason = "insufficient conservative net benefit";
    else { result.reason = "benefit clears threshold"; result.eligible = true; }
    return result;
}
