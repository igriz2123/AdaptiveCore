"""Audit a completed G5 pressure launch and analyze its frozen seed pairs."""
import argparse
from collections import Counter, defaultdict
import csv
import json
import math
from pathlib import Path
import sys

import numpy as np

sys.dont_write_bytecode = True
from analyze_matched_followup import describe, exact_interval, holm, paired, require, sha, write_csv
from g5_pressure import FAMILIES, plan
from research_telemetry import ACTIVE, convergence_outcome, coverage, fixed_windows
from run_research_pilots import expanded_case

ONLINE = "online"
DURING = "CONVERGED_DURING_LOAD"
AFTER = "CONVERGED_AFTER_QUIESCENCE"
BACKLOG = "BACKLOG_LIMIT_CANCELLED"
OUTCOMES = (
    DURING, AFTER, "CONVERGED_DURING_OFFERED_BACKLOG_DRAIN", BACKLOG,
    "TIMEOUT_CANCELLED", "SETTLEMENT_TIMEOUT_CANCELLED_INFERRED",
    "AMBIGUOUS_PUBLICATION_LOAD_BOUNDARY",
)
OP_FIELDS = ("NewKeyInserts", "Overwrites", "SuccessfulDeletes", "FailedDeletes")


def csv_rows(path):
    with path.open(encoding="utf-8", newline="") as stream:
        reader = csv.DictReader(stream)
        require(reader.fieldnames and len(reader.fieldnames) == len(set(reader.fieldnames)),
                f"Invalid header in {path}")
        for row in reader:
            require(None not in row and None not in row.values(), f"Invalid row in {path}")
            yield row


def only(path):
    result, = csv_rows(path)
    return result


def value(row, name, scale=1):
    return float(row[name])/scale if row[name] else None


def check_schedule(path, meta, run, windows, workload, execution):
    operations = workload["operations"]
    rate = workload["rate"]
    step = 10**9 // rate
    end = operations*step
    weights = {"PointReadBps": "reads-bps", "RangeBps": "ranges-bps", "NewInsertBps": "inserts-bps",
               "OverwriteBps": "overwrites-bps", "SuccessfulDeleteBps": "deletes-bps", "FailedDeleteBps": "failed-deletes-bps"}
    require(rate*step == 10**9 and int(run["LastScheduledArrivalNs"]) == end-step, "Unexpected offered horizon")
    phases = only(path/"research_phases.csv")
    require(int(phases["FirstOperationId"]) == 1 and int(phases["LastOperationId"]) == operations
            and all(float(meta[field]) == int(phases[field]) == workload[key] for field, key in weights.items()),
            "Phase boundaries or operation mix differ")
    require(run["TraceFingerprint"] == meta["TraceFingerprint"] and run["TraceGenerator"] == meta["Generator"]
            and int(run["InitialEntries"]) == int(meta["InitialPopulation"]) == workload["initial-size"]
            and int(run["Operations"]) == int(meta["TotalOperations"]) == operations
            and int(run["Seed"]) == int(meta["Seed"]) == workload["seed"]
            and float(run["OfferedOpsPerSecond"]) == float(meta["OfferedOpsPerSecond"]) == rate
            and run["ArrivalMode"] == "ScheduledOpenLoop"
            and int(run["Clients"]) == int(meta["Clients"]) == workload["clients"]
            and all(run[field] == meta[field] for field in OP_FIELDS), "Workload metadata mismatch")
    require(run["ActualInitialFamily"] == FAMILIES[execution["initial"]] and run["Backend"] ==
            {"online": "OnlineAdaptiveIndex", "bplus": "FixedBPlusTree", "pgm": "FixedPGM"}[execution["backend"]]
            and int(run["TelemetryWindowNs"]) == 1_000_000
            and int(run["MaximumPendingMutations"]) == execution["maximum-pending"]
            and int(run["MigrationTimeoutMs"]) == execution["deadline-ms"]
            and int(run["SettleTimeoutMs"]) == execution["settle-ms"]
            and int(run["LatencySampleStride"]) == execution["sample-stride"]
            and int(run["SpinWindowUs"]) == execution["spin-us"], "Experiment settings differ")
    require(all(int(w["ScheduledCount"]) == max(0, min(operations, (int(w["IntervalEndNs"])+step-1)//step)
                - min(operations, (int(w["IntervalStartNs"])+step-1)//step)) for w in windows)
            and all(sum(int(w[field]) for w in windows) == operations
                    for field in ("ScheduledCount", "DispatchedCount", "CompletedCount")), "Offered schedule or counts differ")
    samples = 0
    for row in csv_rows(path/"performance_operations.csv"):
        i = int(row["OperationId"])
        scheduled, dispatch, start, completion = (int(row[key]) for key in
            ("ScheduledNs", "DispatchNs", "ActualStartNs", "CompletionNs"))
        require(1 <= i <= operations and scheduled == (i-1)*step and scheduled <= dispatch <= start <= completion
                and row["Executions"] == "1", "Sampled arrival or execution mismatch")
        samples += 1
    return end, samples


def add_values(dst, source, mapping):
    for column, (key, scale) in mapping.items():
        dst[column] = value(source, key, scale)


def read_job(path, case, record, head):
    workload, execution = expanded_case(case, {})
    run = only(path/"performance_run.csv")
    require(run["SourceLabel"] == head and int(run["ExecutionOrder"]) == record["index"], "Run provenance differs")
    require(all(run[f] == "true" for f in ("ExactOnce", "ExactFinalState", "TeardownComplete", "SequentialOracleEqualDiagnostic"))
            and all(run[f] == "0" for f in ("JournalResultMismatches", "FinalMismatches")), "Outcome correctness failed")
    windows = list(csv_rows(path/"performance_windows.csv"))
    workload_meta = only(path/"research_workload.csv")
    offered_ns, sample_count = check_schedule(path, workload_meta, run, windows, workload, execution)
    latency = {r["Definition"]: r for r in csv_rows(path/"performance_latency.csv")}
    require(all(int(r["SampleCount"]) == sample_count for r in latency.values()), "Latency coverage mismatch")
    scheduler_ms = value(latency["SchedulerLateness"], "P99Ns", 1e6)
    scheduled_ns = int(run["LastScheduledArrivalNs"])
    delivery_error = abs(int(run["LastDispatchNs"])-scheduled_ns)/scheduled_ns
    scheduler_ok = delivery_error <= .01 and scheduler_ms <= 2
    require(record["scheduler_ok"] == scheduler_ok and record["fingerprint"] == run["TraceFingerprint"],
            "Ledger differs from raw evidence")
    # The recorder can finish in the last scheduled millisecond. Its partial
    # bin then holds the final events and the exact-once check proves no
    # completions remain. If a bin straddles the horizon, the frozen width
    # would be inconsistent with the integral offered boundary.
    offered = [w for w in windows if int(w["IntervalEndNs"]) <= offered_ns]
    require(offered and offered_ns % 1_000_000 == 0 and
            not any(int(w["IntervalStartNs"]) < offered_ns < int(w["IntervalEndNs"]) for w in windows),
            "Offered horizon cannot be resolved from the event counters")
    if int(offered[-1]["IntervalEndNs"]) < offered_ns:
        require(offered[-1] == windows[-1] and sum(int(w["CompletedCount"]) for w in offered) == workload["operations"],
                "Offered window ended with unaccounted completions")
    seconds = offered_ns/1e9
    dst = {"cell":case["cell_id"], "source":execution["initial"], "arm":execution["backend"], "seed":workload["seed"],
           "rate":workload["rate"], "size":workload["initial-size"], "offered_seconds":seconds, "samples":sample_count,
           "fingerprint":run["TraceFingerprint"], "scheduler_ok":scheduler_ok, "scheduler_p99_ms":scheduler_ms,
           "dispatch_duration_relative_error":delivery_error,
           "fixed_window_ops_s":sum(int(w["CompletedCount"]) for w in offered)/seconds,
           "fixed_window_mutations_s":sum(int(w["SuccessfulMutations"]) for w in offered)/seconds,
           "offered_outstanding_peak":max(int(w["OfferedNotCompleted"]) for w in offered)}
    dst["peak_logical_population"] = int(workload_meta["PeakLogicalPopulation"])
    require(dst["peak_logical_population"] <= workload["initial-size"]+int(run["NewKeyInserts"]), "Invalid population peak")
    add_values(dst, run, {"drain_ops_s":("AchievedOpsPerSecond",1), "cpu_ms":("ProcessCpuTotalMs",1),
                        "foreground_cpu_ms":("ForegroundCpuTotalMs",1), "peak_working_set_mib":("PeakWorkingSetBytes",2**20),
                        "working_set_start_mib":("WorkingSetStartBytes",2**20),"working_set_end_mib":("WorkingSetEndBytes",2**20),
                        "private_commit_start_mib":("PrivateCommitStartBytes",2**20),
                        "private_commit_end_mib":("PrivateCommitEndBytes",2**20)})
    for definition, tag in (("ServiceLatency","service"), ("ResponseLatency","response")):
        for p in (50,95,99):
            dst[f"{tag}_p{p}_ms"] = value(latency[definition],f"P{p}Ns",1e6) if p != 99 or sample_count >= 100 else None
    migrations = list(csv_rows(path/"performance_migrations.csv"))
    evidence = list(csv_rows(path/"pressure_validation.csv"))
    if dst["arm"] != ONLINE:
        require(not migrations and not evidence, "Fixed control emitted migration")
        return dst, [], []
    m, = migrations
    proof, = evidence
    require(run["ControlMode"] == "ManualTarget" and int(run["ManualStartOperationId"]) == execution["start-id"]
            and proof["Valid"] == "true" and proof["TraceFingerprint"] == dst["fingerprint"]
            and proof["State"] == m["State"] and proof["RetiredGenerationPresent"] == "false"
            and all(proof[f] == "0" for f in ("RemainingPending","RemainingDetached","RemainingLog","RemainingPreserved"))
            and run["FinalActiveMutationSequence"] == run["ExpectedActiveMutationSequence"] != "", "Invalid terminal evidence")
    require(m["SourceFamily"] == run["ActualInitialFamily"] and m["MigrationTargetFamily"] != m["SourceFamily"],
            "Migration directions differ")
    require(int(m["SnapshotSequence"]) == workload["initial-size"]+execution["start-id"]-1,
            "Unexpected snapshot mutation boundary for write-only workload")
    if m["State"] == "Completed":
        require(proof["FinalActiveFamily"] == m["MigrationTargetFamily"] and
                proof["CutoverCommitted"] == proof["OldIndexReclaimed"] == "true"
                and m["SourceSequence"] == m["CandidateSequence"] == m["CutoverSequence"]
                and m["CapturedMutations"] == m["ReplayedMutations"], "Publication parity or authority failed")
    else:
        require(m["State"] == "Cancelled" and proof["CutoverCommitted"] == "false"
                and proof["FinalActiveFamily"] == m["SourceFamily"], "Source authority failed")
    seq = int(m["SnapshotSequence"])
    last_replay_ns = None
    for r in csv_rows(path/"performance_replay.csv"):
        seq += 1
        require(int(r["MutationSequence"]) == seq, "Replay sequence discontinuity")
        last_replay_ns = int(r["ApplyObservedNs"])
    require(seq == int(m["CandidateSequence"]) and seq-int(m["SnapshotSequence"]) == int(m["ReplayedMutations"]),
            "Replay counts differ")
    obs = list(csv_rows(path/"performance_observations.csv"))
    bins = fixed_windows(windows,obs,1_000_000)
    outcome = convergence_outcome(run,m,obs)
    cov = coverage(run,m,bins,outcome)
    require(outcome == record["outcome"] and record["trajectory_ok"] == (scheduler_ok and cov["valid_g5_trajectory"]),
            "Outcome or coverage differs from launcher")
    active = [w for w in bins if w["IntervalEndNs"] <= offered_ns and w["IntervalEndNs"]-w["IntervalStartNs"] == 1_000_000
              and w["ActiveLagObservationCount"]]
    # Use the last observed phase in each bin, as in the frozen launcher.
    supplied = [w for w in active if w["MigrationStage"] == "CatchingUp" and
                int(w["SequenceLag"]) > 0 and w["ReplayApplications"]]
    def rates(rows, prefix):
        dst[f"{prefix}_bins"] = len(rows)
        for tag, key in (("lambda","SuccessfulMutations"),("captured_lambda","CapturedSourceMutations"),("mu","ReplayApplications")):
            dst[f"{prefix}_{tag}"] = sum(w[key] for w in rows)*1000/len(rows) if rows else None
    rates(active,"active")
    rates(supplied,"positive_replay")
    require(dst["positive_replay_bins"] == record["positive_lag_replay_windows"]
            and dst["active_bins"] == record["active_windows"]
            and dst["active_lambda"] == record["active_lambda"]
            and dst["active_mu"] == record["active_mu"]
            and record["replay_exposure_ok"] == (scheduler_ok and len(supplied) >= 3),
            "Rate windows differ from launcher")
    dst.update(outcome=outcome, terminal_state=m["State"], terminal_reason=m["Reason"],
               weak_trajectory_ok=record["trajectory_ok"], exposure_ok=record["replay_exposure_ok"],
               trend_ok=scheduler_ok and cov["trend_eligible"],
               coverage_reasons=" ".join(record["trajectory_reasons"]),
               observed_snap_build_bins=sum(w["MigrationStage"] in ("Snapshotting","Building") for w in active),
               guard_before_replay=outcome==BACKLOG and m["ReplayedMutations"]=="0",
               guard_after_replay=outcome==BACKLOG and m["ReplayedMutations"]!="0",
               post_write_zero_to_ready_ms=record["post_write_zero_to_ready_lower_ms"])
    add_values(dst,m,{"migration_ms":("MigrationTotalNs",1e6),"snapshot_ms":("SnapshotNs",1e6),
                      "build_ms":("BuildNs",1e6),"catchup_ms":("CatchupWallNs",1e6),"active_replay_ms":("ActiveReplayNs",1e6),
                      "prepare_ms":("ModelPrepareNs",1e6),"publication_ms":("CutoverNs",1e6),
                      "gate_wait_ms":("GateWaitNs",1e6),"reader_drain_ms":("ReaderDrainNs",1e6),
                      "temporary_state_clear_ms":("TemporaryStateClearNs",1e6),
                      "max_lag":("MaximumObservedSequenceLag",1),"max_pending":("MaximumPendingEntries",1),
                      "peak_log_kib":("PeakRetainedLogEstimatedBytes",1024),"captured":("CapturedMutations",1),
                      "applied":("ReplayedMutations",1),"snapshot_sequence":("SnapshotSequence",1),
                      "source_sequence":("SourceSequence",1),"candidate_sequence":("CandidateSequence",1)})
    dst["snapshot_estimated_bytes"] = None
    if m["State"] != "Completed":
        for k in ("publication_ms","gate_wait_ms","reader_drain_ms"):
            dst[k] = None
    if not dst["applied"]:
        dst["active_replay_ms"] = None
    if dst["catchup_ms"] is None:
        dst["prepare_ms"] = None
    if m["State"] != "Completed" and dst["build_ms"] == 0:
        dst["build_ms"] = None
    dst["guard_before_catchup"] = outcome == BACKLOG and dst["catchup_ms"] is None
    dst["guard_in_catchup_before_apply"] = dst["guard_before_replay"] and not dst["guard_before_catchup"]
    require(dst["max_pending"] <= execution["maximum-pending"], "Pending guard was exceeded")
    active_obs = [o for o in obs if o["MigrationStage"] in ACTIVE]
    for o in active_obs:
        lag = int(o["SourceSequence"])-int(o["CandidateSequence"])
        require(lag == int(o["SequenceLag"]) and int(o["PendingEntries"]) >= 0
                and int(o["DetachedUnappliedEntries"]) >= 0, "Invalid lag observation")
    dst["max_detached_unapplied_observed"] = max((int(o["DetachedUnappliedEntries"]) for o in active_obs),default=None)
    dst["readiness_zero_lag_observed"] = dst["post_write_zero_to_ready_ms"] is not None
    ready = int(m["ReadyObservedNs"])
    post_write_zero = [int(o["StatusReadEndNs"]) for o in active_obs
                       if o["MigrationStage"] == "CatchingUp" and o["SequenceLag"] == "0"
                       and int(run["LastSuccessfulMutationReturnNs"]) < int(o["StatusReadEndNs"]) < ready]
    require(dst["post_write_zero_to_ready_ms"] == ((ready-post_write_zero[0])/1e6 if post_write_zero else None),
            "Post-write readiness bound differs from observed data")
    dst["maximum_snapshot_build_lag_observed"] = max(
        (int(o["SequenceLag"]) for o in active_obs if o["MigrationStage"] in ("Snapshotting","Building")),default=None)
    dst["maximum_catchup_lag_observed"] = max(
        (int(o["SequenceLag"]) for o in active_obs if o["MigrationStage"] == "CatchingUp"),default=None)
    dst["last_replay_since_origin_ms"] = last_replay_ns/1e6 if last_replay_ns is not None else None
    # Measured lag transitions require consecutive bins with applied work and sampled CatchingUp state at both ends.
    deltas = [int(b["SequenceLag"])-int(a["SequenceLag"]) for a,b in zip(active,active[1:])
              if a["IntervalEndNs"] == b["IntervalStartNs"] and a["ReplayApplications"] and b["ReplayApplications"] and
              a["MigrationStage"] == b["MigrationStage"] == "CatchingUp"]
    for sign, label in ((1,"rising"),(-1,"falling"),(0,"flat")):
        dst[f"replay_lag_{label}_steps"] = sum((d>0)-(d<0) == sign for d in deltas)
    # Compact display points use actual first observed active state per 5 ms relative bin.
    # The original 1 ms state and event tables stay intact in the raw directory.
    points = {}
    start = int(m["StartObservedNs"])
    if dst["weak_trajectory_ok"]:
        for o in active_obs:
            time_ms = (int(o["StatusReadEndNs"])-start)/1e6
            if time_ms < 0:
                continue
            bucket = int(time_ms//5)
            points.setdefault(bucket, {"cell":dst["cell"], "source":dst["source"], "seed":dst["seed"],
                "relative_ms":time_ms, "bin_5ms":bucket, "stage":o["MigrationStage"], "lag":int(o["SequenceLag"]),
                "pending":int(o["PendingEntries"]), "detached_unapplied":int(o["DetachedUnappliedEntries"]),
                "source_sequence":int(o["SourceSequence"]), "candidate_sequence":int(o["CandidateSequence"])})
    rate_rows = []
    for w in active:
        rate_rows.append({"cell":dst["cell"],"source":dst["source"],"seed":dst["seed"],"start_ns":w["IntervalStartNs"],
                          "end_ns":w["IntervalEndNs"],"state":w["MigrationStage"],"lag":w["SequenceLag"],
                          "pending":w["PendingEntries"],"detached_unapplied":w["DetachedUnappliedEntries"],
                          "source_sequence":w["SourceSequence"],"candidate_sequence":w["CandidateSequence"],
                          "arrival_events":w["SuccessfulMutations"],"captured_events":w["CapturedSourceMutations"],
                          "replay_events":w["ReplayApplications"],"pressure_coverage":dst["weak_trajectory_ok"]})
    return dst,list(points.values()),rate_rows


def discordance(a,b,scope,arm_a,arm_b):
    seeds = sorted(a.keys() & b.keys())
    up = sum(a[s]["outcome"] == DURING and b[s]["outcome"] != DURING for s in seeds)
    down = sum(b[s]["outcome"] == DURING and a[s]["outcome"] != DURING for s in seeds)
    both = sum(a[s]["outcome"] == b[s]["outcome"] == DURING for s in seeds)
    n = up+down
    p = min(1.,2*sum(math.comb(n,k) for k in range(min(up,down)+1))/2**n) if seeds else None
    return dict(scope=scope,arm_a=arm_a,arm_b=arm_b,n=len(seeds),a_only=up,b_only=down,
                both_during=both,neither_during=len(seeds)-up-down-both,
                paired_proportion_difference=(up-down)/len(seeds) if seeds else None,p=p,p_holm=None)


def analyze(raw,out):
    load = lambda p: json.loads(p.read_bytes())
    spec = load(raw/"manifest.json")
    launch = load(raw/"launch.json")
    require(not launch["dirty"] and launch["manifest_sha256"] == sha(raw/"manifest.json"),"Source or manifest provenance mismatch")
    planned = plan(spec)
    records = load(raw/"ledger.json")
    require(len(records) <= len(planned) and all(r["index"] == i for i,r in enumerate(records,1)),"Invalid order in ledger")
    results, validity, points = [], [], []
    rate_fields = ("cell","source","seed","start_ns","end_ns","state","lag","pending","detached_unapplied",
                   "source_sequence","candidate_sequence","arrival_events","captured_events","replay_events","pressure_coverage")
    with (out/"active_event_windows_1ms.csv").open("w",encoding="utf-8",newline="") as f:
        csv.DictWriter(f,fieldnames=rate_fields).writeheader()
    fingerprints = defaultdict(set)
    for i,case in enumerate(planned,1):
        record = records[i-1] if i <= len(records) else {}
        role = case["execution"]["backend"]
        audit = {"index":i,"job":case["name"],"cell":case["cell_id"],"source":case["execution"]["initial"],"arm":role,
                 "seed":case["workload"]["seed"],"attempted":bool(record.get("attempted")),"completed":False,
                 "outcome_valid":False,"scheduler_ok":None,"metric_coverage_valid":False,"trajectory_ok":None,
                 "strong_exposure_ok":None,"trend_ok":None,"exit_status":None,"issue":record.get("error","Missing ledger record")}
        validity.append(audit)
        if record:
            require(all(record[k]==v for k,v in case.items()),"Ledger descriptor is not the frozen plan")
        if not audit["attempted"]:
            continue
        folder = raw/f"{i:03d}-{case['name']}"
        if not (folder/"execution_manifest.json").is_file() and not record["outcome_valid"]:
            audit["issue"] = record.get("error","No child execution manifest")
            continue
        child, = load(folder/"execution_manifest.json")
        workload, execution = expanded_case(case,{})
        args = [a for k,v in {**workload,**execution}.items() for a in (f"--{k}",str(v).lower() if isinstance(v,bool) else str(v))]
        path = folder/child["name"]
        require(child["command"][:-1] == [launch["executable"],*args,"--run-id",child["name"],
                    "--source-label",launch["head"],"--execution-order",str(i),"--output"]
                and Path(child["command"][-1]).parts[-2:] == (folder.name,path.name),
                "Child command differs from frozen plan")
        code = child["exit_status"]
        audit.update(exit_status=code,completed=code is not None and code != 124)
        if not record["outcome_valid"]:
            continue
        require(code == 0,"An outcome-valid job has nonzero exit")
        observations, reduced, event_windows = read_job(path,case,record,launch["head"])
        results.append(observations)
        points.extend(reduced)
        if event_windows:
            with (out/"active_event_windows_1ms.csv").open("a",encoding="utf-8",newline="") as f:
                csv.DictWriter(f,fieldnames=rate_fields).writerows(event_windows)
        fingerprints[case["cell_id"],audit["seed"]].add(observations["fingerprint"])
        audit.update(outcome_valid=True,scheduler_ok=observations["scheduler_ok"],
                     metric_coverage_valid=observations["scheduler_ok"] and observations["samples"] >= 100,
                     trajectory_ok=observations.get("weak_trajectory_ok"), strong_exposure_ok=observations.get("exposure_ok"),
                     trend_ok=observations.get("trend_ok"),issue="" if observations["scheduler_ok"] else "Frozen scheduler gate")
    require(all(len(x)==1 for x in fingerprints.values()),"Matched fingerprints differ")
    require(len(results)==sum(r.get("outcome_valid",False) for r in records),"Outcome-valid denominator differs")
    block_arms = Counter((r["cell"],r["seed"]) for r in validity if r["outcome_valid"])
    write_csv(out,"paired_fingerprints.csv",[
        {"cell":cell,"seed":seed,"fingerprint":next(iter(digests)),"valid_arms":block_arms[cell,seed]}
        for (cell,seed),digests in sorted(fingerprints.items())])
    write_csv(out,"validity.csv",validity)
    write_csv(out,"per_job.csv",results)
    if points:
        write_csv(out,"trajectory_observations_5ms.csv",points)
    groups = defaultdict(dict)
    for row in results:
        groups[row["cell"],row["source"],row["arm"]][row["seed"]] = row
    exploratory, outcomes, primary, directional, occupancy, summaries, conditional = [], [], [], [], [], [], []
    online_metrics = ("migration_ms","snapshot_ms","build_ms","active_replay_ms","catchup_ms","prepare_ms","publication_ms",
                      "gate_wait_ms","reader_drain_ms","temporary_state_clear_ms",
                      "max_lag","max_pending","max_detached_unapplied_observed","peak_log_kib","captured","applied",
                      "maximum_snapshot_build_lag_observed","maximum_catchup_lag_observed",
                      "active_lambda","active_captured_lambda","active_mu","positive_replay_lambda","positive_replay_mu",
                      "post_write_zero_to_ready_ms","positive_replay_bins","replay_lag_rising_steps","replay_lag_falling_steps",
                      "replay_lag_flat_steps")
    shared = ("drain_ops_s","fixed_window_ops_s","fixed_window_mutations_s","offered_outstanding_peak","cpu_ms",
              "foreground_cpu_ms","peak_working_set_mib","working_set_start_mib","working_set_end_mib",
              "private_commit_start_mib","private_commit_end_mib",
              "service_p50_ms","service_p95_ms","service_p99_ms","response_p50_ms","response_p95_ms","response_p99_ms")
    for (cell,source,arm), seeds in groups.items():
        values = list(seeds.values())
        base = dict(cell=cell,source=source,arm=arm,rate=values[0]["rate"],size=values[0]["size"])
        for m in shared+(online_metrics if arm==ONLINE else ()):
            scope = "outcome_valid"
            eligible = values
            if m in ("active_lambda","active_captured_lambda","active_mu"):
                scope = "trajectory_sufficient"
                eligible = [r for r in values if r["weak_trajectory_ok"]]
                observed = [r for r in values if r["scheduler_ok"]]
                summaries.append({**base,"metric":m,"scope":"scheduler_eligible_active_bins_descriptive",
                                  **describe(r[m] for r in observed)})
            if m in ("positive_replay_lambda","positive_replay_mu"):
                scope = "strong_replay_exposure"
                eligible = [r for r in values if r["weak_trajectory_ok"] and r["exposure_ok"]]
            summaries.append({**base,"metric":m,"scope":scope,**describe(r[m] for r in eligible)})
        if arm != ONLINE:
            continue
        counts = Counter(r["outcome"] for r in values)
        for outcome in dict.fromkeys((*OUTCOMES,*counts)):
            k = counts[outcome]
            low,high = exact_interval(k,len(values))
            outcomes.append({**base,"outcome":outcome,"count":k,"n":len(values),"proportion":k/len(values),"ci_low":low,"ci_high":high})
            if k:
                subset = [r for r in values if r["outcome"] == outcome]
                for m in ("migration_ms","snapshot_ms","build_ms","prepare_ms","active_replay_ms",
                          "catchup_ms","publication_ms","max_lag","max_pending","peak_log_kib","applied",
                          "post_write_zero_to_ready_ms"):
                    conditional.append({**base,"outcome":outcome,"outcome_n":k,"metric":m,
                                        **describe(r[m] for r in subset)})
        occupancy.append({**base,"outcome_n":len(values),**{m:sum(r[m] for r in values) for m in
                         ("scheduler_ok","weak_trajectory_ok","trend_ok","guard_before_replay","guard_after_replay",
                          "guard_before_catchup","guard_in_catchup_before_apply","readiness_zero_lag_observed")},
                         "strong_trajectory_n":sum(r["weak_trajectory_ok"] and r["exposure_ok"] for r in values)})
        fixed = groups[cell,source,source]
        for m in shared:
            a,b = ({s:r for s,r in side.items() if r["scheduler_ok"]} for side in (seeds,fixed))
            exploratory.append(paired(a,b,m,"eligible_online_minus_fixed",(f"{cell}-{source}-online",f"{cell}-{source}-fixed")))
    for source,low,high in (("bplus","ow16k10","ow16k40"),("pgm","ow16k10","ow16k40"),("pgm","ow64k40","ow64k80")):
        a,b = groups[high,source,ONLINE],groups[low,source,ONLINE]
        labels = (f"{high}-{source}",f"{low}-{source}")
        primary.append(discordance(a,b,"high_minus_low",*labels))
        for m in ("migration_ms","snapshot_ms","build_ms","max_lag","max_pending"):
            exploratory.append(paired(a,b,m,"rate_all_valid_attempts",labels))
    holm(primary)
    for cell in ("ow16k10","ow16k40","del16k20"):
        a,b = groups[cell,"bplus",ONLINE],groups[cell,"pgm",ONLINE]
        labels = (f"{cell}-bplus",f"{cell}-pgm")
        directional.append(discordance(a,b,"forward_minus_reverse",*labels))
        for m in ("migration_ms","snapshot_ms","build_ms","max_lag","max_pending"):
            exploratory.append(paired(a,b,m,"direction_all_valid_attempts",labels))
        for m in ("migration_ms","publication_ms","active_replay_ms","catchup_ms"):
            left,right = ({s:r for s,r in g.items() if r["terminal_state"]=="Completed"} for g in (a,b))
            exploratory.append(paired(left,right,m,"direction_conditioned_on_both_publishing",labels))
        for m in ("active_lambda","active_mu","positive_replay_lambda","positive_replay_mu"):
            left,right = ({s:r for s,r in g.items() if r["weak_trajectory_ok"] and
                           (r["exposure_ok"] or not m.startswith("positive_replay"))} for g in (a,b))
            exploratory.append(paired(left,right,m,"direction_conditioned_on_rate_coverage",labels))
    for name,data in (("outcomes",outcomes),("coverage",occupancy),("descriptive",summaries),("conditional_stages",conditional),
                      ("primary_rate_paired",primary),("direction_outcome_paired",directional),("exploratory_paired",exploratory)):
        write_csv(out,name+".csv",data)
    inventory = [dict(path=p.relative_to(raw).as_posix(),bytes=p.stat().st_size,sha256=sha(p))
                 for p in sorted(raw.rglob("*")) if p.is_file()]
    write_csv(out,"raw_checksums.csv",inventory)
    metadata = dict(launch=launch,planned=len(planned),attempted=sum(r["attempted"] for r in validity),
                    completed=sum(r["completed"] for r in validity),outcome_valid=len(results),
                    incomplete=sum(r["attempted"] and not r["completed"] for r in validity),
                    unattempted=sum(not r["attempted"] for r in validity),
                    watchdogs=sum(r["exit_status"] == 124 for r in validity),
                    hard_invalid=sum(r["completed"] and not r["outcome_valid"] for r in validity),
                    metric_coverage_valid=sum(r["metric_coverage_valid"] for r in validity),
                    trajectory_valid=sum(r["trajectory_ok"] is True for r in validity),
                    strong_trajectory_valid=sum(r["strong_exposure_ok"] is True and r["trajectory_ok"] is True for r in validity),
                    fingerprint_blocks=len(fingerprints),raw_files=len(inventory),raw_bytes=sum(r["bytes"] for r in inventory),
                    analysis_sha256=sha(Path(__file__)),python=sys.version.split()[0],
                    numpy=np.__version__,bootstrap_resamples=30_000)
    (out/"analysis_metadata.json").write_text(json.dumps(metadata,indent=2)+"\n",encoding="utf-8")
    return metadata


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--raw",type=Path,required=True)
    parser.add_argument("--output",type=Path,required=True)
    args = parser.parse_args()
    require(not args.output.resolve().is_relative_to(args.raw.resolve()),"Keep outputs outside raw directory")
    args.output.mkdir(parents=True,exist_ok=False)
    print(json.dumps(analyze(args.raw,args.output),indent=2))


if __name__ == "__main__":
    main()
