"""Offline fixed-window telemetry and conservative G5 validity assessment.

No experiment execution. Event counts are exact hook/API-return counts; cumulative
counts are sums inferred from those events, never reconstructed index sequences.
State remains a read observed within [read_start, read_end], assigned by read_end.
"""
import argparse
import csv
import json
from pathlib import Path

ACTIVE = {"Snapshotting", "Building", "CatchingUp", "ReadyToCutover", "CuttingOver"}
TERMINAL = {"Completed", "Cancelled", "Failed"}
COUNTS = ("ScheduledCount", "DispatchedCount", "CompletedCount", "SuccessfulMutations",
          "CapturedSourceMutations", "ReplayApplications")
STATE = ("MigrationStage", "SourceSequence", "CandidateSequence", "SequenceLag",
         "PendingEntries", "DetachedUnappliedEntries", "ObservedMigrationOrdinal")


def bucket_observations(observations, width_ns, finish_ns):
    if width_ns <= 0 or finish_ns <= 0:
        raise ValueError("Positive window and duration required")
    bins = [[] for _ in range((finish_ns + width_ns - 1) // width_ns)]
    previous = -1
    for observation in observations:
        start, end = int(observation["StatusReadStartNs"]), int(observation["StatusReadEndNs"])
        if start < 0 or end < start or end < previous or end >= finish_ns:
            raise ValueError("Invalid/out-of-order observation span")
        previous = end
        bins[end // width_ns].append(observation)
    return bins


def fixed_windows(base_windows, observations, width_ns, base_width_ns=None):
    if not base_windows:
        return []
    base_width = base_width_ns if base_width_ns is not None else int(base_windows[0]["IntervalEndNs"]) - int(base_windows[0]["IntervalStartNs"])
    if base_width <= 0: raise ValueError("Positive saved event-window width required")
    if width_ns <= 0 or width_ns % base_width:
        raise ValueError("Exact rebinning requires a multiple of saved event-window width")
    finish = int(base_windows[-1]["IntervalEndNs"])
    bins = bucket_observations(observations, width_ns, finish)
    rows = [{"IntervalStartNs": i*width_ns, "IntervalEndNs": min(finish, (i+1)*width_ns),
             **{k: 0 for k in COUNTS}} for i in range(len(bins))]
    previous_end = 0
    for w in base_windows:
        start, end = int(w["IntervalStartNs"]), int(w["IntervalEndNs"])
        if start != previous_end or start%base_width or end <= start or end-start>base_width or (end-1)//width_ns != start//width_ns:
            raise ValueError("Noncontiguous or straddling saved event bin")
        previous_end = end
        row = rows[start//width_ns]
        for key in COUNTS:
            row[key] += int(w[key] or 0) # Native backends have no captured source.
    cumulative = dict.fromkeys(COUNTS, 0)
    for row, reads in zip(rows, bins):
        seconds = (row["IntervalEndNs"]-row["IntervalStartNs"])/1e9
        row.update({"LambdaMutationsPerSecond": row["SuccessfulMutations"]/seconds,
                    "SourceLambdaMutationsPerSecond": row["CapturedSourceMutations"]/seconds,
                    "MuApplicationsPerSecond": row["ReplayApplications"]/seconds,
                    "ObservationCount": len(reads), "StateCoverage": "Observed" if reads else "Missing",
                    "ActiveObservationCount": sum(x["MigrationStage"] in ACTIVE for x in reads),
                    "ActiveLagObservationCount": sum(x["MigrationStage"] in ACTIVE and x["SequenceLag"] != "" for x in reads),
                    "FirstObservationReadEndNs": int(reads[0]["StatusReadEndNs"]) if reads else None,
                    "LastObservationReadEndNs": int(reads[-1]["StatusReadEndNs"]) if reads else None})
        for key in COUNTS:
            cumulative[key] += row[key]
            row["Cumulative"+key] = cumulative[key]
        # No interpolation, averaging, carrying forward, or mixing generations.
        row.update({key: reads[-1][key] if reads else None for key in STATE})
        row["CompletionCancellationState"] = reads[-1]["MigrationStage"] if reads and reads[-1]["MigrationStage"] in TERMINAL else None
        row["MaximumObservedLagInWindow"] = max((int(x["SequenceLag"]) for x in reads), default=None)
        row["MaximumActiveObservedLagInWindow"] = max((int(x["SequenceLag"]) for x in reads if x["MigrationStage"] in ACTIVE),default=None)
    return rows


def convergence_outcome(run, migration, observations=()):
    state, reason = migration.get("State"), migration.get("Reason", "")
    if state == "Cancelled":
        if reason == "delta backlog limit":
            return "BACKLOG_LIMIT_CANCELLED"
        if reason == "migration deadline":
            return "TIMEOUT_CANCELLED"
        if reason == "explicit cancellation" and run.get("ControlMode")=="ManualTarget" and int(run.get("SettlementNs",0)) >= int(run.get("SettleTimeoutMs",5000))*1000000:
            # Research CLI manual mode only requests cancel after its settle wait.
            # This is inferred from the locked harness path, not a core reason.
            return "SETTLEMENT_TIMEOUT_CANCELLED_INFERRED"
        return "OTHER_CANCELLED"
    if state == "Failed":
        return "OTHER_FAILURE"
    last_write = int(run.get("LastSuccessfulMutationReturnNs", 0))
    if not last_write:
        return "NO_SUCCESSFUL_MUTATIONS"
    if state != "Completed":
        near_end = [s for s in observations if int(s["StatusReadEndNs"]) <= last_write]
        freshness = int(run.get("TelemetryWindowNs",0))
        if near_end and freshness and last_write-int(near_end[-1]["StatusReadEndNs"])<=freshness and int(near_end[-1]["SequenceLag"]) > 0:
            return "LOAD_ENDED_WITH_POSITIVE_LAG"
        return "NO_TERMINAL_OUTCOME"
    lower = int(migration.get("ReadyObservedNs", 0))
    upper = int(migration.get("PublicationObservedUpperBoundNs", 0))
    final_sequence = int(run.get("FinalActiveMutationSequence") or 0)
    cutover = int(migration["CutoverSequence"])
    offered_end = int(run.get("LastScheduledArrivalNs", 0))
    if upper and upper < last_write and cutover < final_sequence:
        if upper < offered_end:
            return "CONVERGED_DURING_LOAD"
        return "CONVERGED_DURING_OFFERED_BACKLOG_DRAIN"
    if lower > last_write:
        return "CONVERGED_AFTER_QUIESCENCE"
    # Effect-to-return and hook gaps prevent a definite boundary classification.
    return "AMBIGUOUS_PUBLICATION_LOAD_BOUNDARY"


def coverage(run, migration, windows, outcome, minimum_active_windows=3, minimum_load_windows=10):
    reasons = []
    mutation_end = int(run.get("LastSuccessfulMutationReturnNs", 0))
    load = [w for w in windows if w["IntervalEndNs"] <= mutation_end]
    active = [w for w in windows if w["ActiveObservationCount"]]
    replay = [w for w in windows if w["ReplayApplications"]]
    if len(load) < minimum_load_windows: reasons.append("INSUFFICIENT_LOAD_WINDOWS")
    if len(active) < minimum_active_windows: reasons.append("INSUFFICIENT_ACTIVE_STATE_WINDOWS")
    if not any(w["CapturedSourceMutations"] for w in windows): reasons.append("NO_CAPTURED_SOURCE_MUTATIONS")
    if not replay: reasons.append("NO_REPLAY_RATE_INTERVAL")
    if not any(w["ActiveLagObservationCount"] for w in windows): reasons.append("NO_ACTIVE_SEQUENCE_LAG_OBSERVATION")
    if not load or not any(w["SuccessfulMutations"] for w in load): reasons.append("NO_VALID_LAMBDA_INTERVAL")
    if outcome in {"AMBIGUOUS_PUBLICATION_LOAD_BOUNDARY", "NO_TERMINAL_OUTCOME", "NO_SUCCESSFUL_MUTATIONS", "OTHER_FAILURE", "OTHER_CANCELLED"}: reasons.append("UNCLASSIFIED_OR_FAILED_OUTCOME")
    if run.get("ExactFinalState") != "true" or run.get("ExactOnce") != "true" or run.get("TeardownComplete") != "true": reasons.append("EXACT_STATE_OR_EXECUTION_FAILURE")
    scheduled = int(run.get("LastScheduledArrivalNs", 0))
    dispatched = int(run.get("LastDispatchNs", 0))
    # Delivered schedule duration, not backend throughput. Fine-spacing validity
    # additionally needs the separate paired fixed-backend scheduler calibration.
    if run.get("ArrivalMode") != "ScheduledOpenLoop" or not scheduled or abs(dispatched-scheduled)/scheduled > .01:
        reasons.append("SCHEDULER_DELIVERY_INVALID")
    observed_load = [w for w in load if w["ObservationCount"]]
    if load and len(observed_load)/len(load) < .8: reasons.append("LOW_LOAD_OBSERVATION_COVERAGE")
    return {"valid_g5_trajectory": not reasons, "exclusion_reasons": reasons,
            "load_windows": len(load), "active_state_windows": len(active), "replay_event_windows": len(replay),
            "observed_load_fraction": len(observed_load)/len(load) if load else None,
            "minimum_active_windows": minimum_active_windows,
            "trend_eligible": not reasons and len(active) >= 10}


def read_csv(path):
    with Path(path).open(newline="", encoding="utf-8") as stream:
        return list(csv.DictReader(stream))


def assess_directory(directory, widths_ms=(5, 10, 25, 50)):
    directory = Path(directory)
    run = read_csv(directory/"performance_run.csv")[0]
    base = read_csv(directory/"performance_windows.csv")
    observations = read_csv(directory/"performance_observations.csv")
    migrations = read_csv(directory/"performance_migrations.csv")
    if len(migrations)>1:
        raise ValueError("This research analysis requires one controlled manual migration")
    output = {"directory": str(directory), "run": run, "migrations": migrations, "windows": {}}
    for width in widths_ms:
        rows = fixed_windows(base, observations, width*1000000,int(run["TelemetryWindowNs"]))
        outcomes = [{"outcome": convergence_outcome(run,m,observations),
                     "coverage": coverage(run,m,rows,convergence_outcome(run,m,observations))} for m in migrations]
        output["windows"][str(width)] = {"rows": rows, "outcomes": outcomes}
    return output


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("directories", nargs="+")
    p.add_argument("--width-ms", type=int, nargs="+", default=[5,10,25,50])
    p.add_argument("--output", required=True)
    args = p.parse_args()
    result = [assess_directory(d,args.width_ms) for d in args.directories]
    with Path(args.output).open("x",encoding="utf-8") as stream:
        json.dump(result,stream,indent=2)


if __name__ == "__main__":
    main()
