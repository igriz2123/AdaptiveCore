"""Audit the frozen follow-up and write seed-paired statistical tables."""
import argparse
from collections import Counter, defaultdict
import csv
import hashlib
import json
import math
from pathlib import Path
from statistics import NormalDist
import sys

import numpy as np

sys.dont_write_bytecode = True
from run_matched_followup import BASELINES, check_checked, check_performance, make_plan, rows

NORMAL = NormalDist()
RESAMPLES = 30_000
ENABLED = "online-enabled"
DISABLED = "online-disabled"
PRIMARY = ("response_p99_ms", "fixed_window_ops_s")
ARMS = list(BASELINES)


def require(condition, message):
    if not condition:
        raise ValueError(message)


def sha(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def one(path):
    result, = rows(path)
    return result


def number(row, key, scale=1):
    return float(row[key]) / scale if row[key] else None


def describe(values):
    data = np.array([x for x in values if x is not None], dtype=float)
    count = len(data)
    stats = dict(n=count, mean=None, sd=None, median=None, q25=None, q75=None, iqr=None, min=None, max=None)
    if count:
        q25, median, q75 = map(float, np.quantile(data, [.25, .5, .75]))
        stats.update(mean=float(data.mean()), sd=float(data.std(ddof=1)) if count > 1 else None,
                     median=median, q25=q25, q75=q75, iqr=q75-q25, min=float(data.min()), max=float(data.max()))
    return stats


def signed_rank(differences):
    nonzero = [x for x in differences if x]
    if not nonzero:
        return None, None, 0
    order = sorted(range(len(nonzero)), key=lambda i: abs(nonzero[i]))
    counts = Counter(abs(x) for x in nonzero)
    doubled_ranks = {}
    start = 0
    for value in sorted(counts):
        end = start + counts[value]
        doubled_ranks[value] = start + end + 1
        start = end
    weights = [doubled_ranks[abs(nonzero[i])] for i in order]
    plus = sum(w for i, w in zip(order, weights) if nonzero[i] > 0)
    total = sum(weights)
    distribution = Counter({0: 1})
    for w in weights:
        distribution.update({s+w: count for s, count in distribution.items()})
    tail = min(plus, total-plus)
    p = min(1., 2 * sum(count for s, count in distribution.items() if s <= tail) / 2**len(nonzero))
    return p, (2*plus-total)/total, len(nonzero)


def paired(a, b, metric, scope, arms, difference_scale=1):
    seeds = sorted(s for s in a.keys() & b.keys() if a[s].get(metric) is not None and b[s].get(metric) is not None)
    # Both latency (ns) and fixed-window completion counts are exact before conversion.
    d = np.array([a[s][metric]-b[s][metric] for s in seeds], dtype=float)
    stats = describe(d/difference_scale)
    low = high = None
    status = "Fewer than two pairs"
    if len(d) >= 2:
        if np.ptp(d) == 0:
            status = "Constant observed differences; interval unavailable"
        else:
            key = "|".join((scope, *arms, metric))
            seed = int.from_bytes(hashlib.sha256(key.encode()).digest()[:8], "little")
            rng = np.random.default_rng(seed)
            ix = rng.integers(0, len(d), size=(RESAMPLES, len(d)))
            boot = d[ix].sum(axis=1)
            target = d.sum()
            probability = (np.count_nonzero(boot < target) + .5*np.count_nonzero(boot == target))/RESAMPLES
            z0 = NORMAL.inv_cdf(float(np.clip(probability, .5/RESAMPLES, 1-.5/RESAMPLES)))
            centered = d - d.mean()
            acceleration = np.sum(centered**3)/(6*np.sum(centered**2)**1.5)
            z = [z0+NORMAL.inv_cdf(t) for t in (.025, .975)]
            denominators = [1-acceleration*x for x in z]
            if min(denominators) > 0:
                levels = [NORMAL.cdf(z0+x/y) for x, y in zip(z, denominators)]
                low, high = map(float, np.quantile(boot, levels)/(len(d)*difference_scale))
                status = "95% BCa"
            else:
                status = "BCa adjustment undefined"
    p, rank, nonzero_n = signed_rank(d)
    return {"scope": scope, "arm_a": arms[0], "arm_b": arms[1], "metric": metric,
            "seeds": " ".join(map(str, seeds)), **stats, "ci_low": low, "ci_high": high,
            "ci_status": status, "p": p, "p_holm": None, "rank_biserial": rank, "signed_rank_n": nonzero_n}


def holm(family):
    # An undefined test stays blank and still counts toward the predeclared family size.
    previous = 0
    for i, row in enumerate(sorted((r for r in family if r["p"] is not None), key=lambda r: r["p"])):
        previous = max(previous, min(1., (len(family)-i)*row["p"]))
        row["p_holm"] = previous


def exact_interval(k, n):
    if not n:
        return None, None
    def inverse_cdf(target, last):
        lo, hi = 0., 1.
        for _ in range(60):
            mid = (lo+hi)/2
            cdf = sum(math.comb(n, j)*mid**j*(1-mid)**(n-j) for j in range(last+1))
            if cdf > target:
                lo = mid
            else:
                hi = mid
        return (lo+hi)/2
    return (inverse_cdf(.975, k-1) if k else 0., inverse_cdf(.025, k) if k < n else 1.)


def write_csv(out, name, data):
    require(bool(data), f"No rows for {name}")
    fields = list(dict.fromkeys(k for row in data for k in row))
    with (out / name).open("w", newline="", encoding="utf-8") as stream:
        writer = csv.DictWriter(stream, fieldnames=fields)
        writer.writeheader()
        writer.writerows(data)


def read_performance(path, case, audit):
    run = one(path/"performance_run.csv")
    latency = {r["Definition"]: r for r in rows(path/"performance_latency.csv")}
    ops = rows(path/"performance_operations.csv")
    for row in ops:
        sched, dispatch, start, end = (int(row[key]) for key in ("ScheduledNs", "DispatchNs", "ActualStartNs", "CompletionNs"))
        require(sched <= dispatch <= start <= end and end-sched == int(row["ResponseLatencyNs"])
                and end-start == int(row["ServiceLatencyNs"]), f"Invalid timestamps in {case['id']}")
    record = {"seed": case["seed"], "arm": case["arm"], "fingerprint": run["TraceFingerprint"],
              "scheduler_pass": audit["scheduler_coverage_valid"],
              "scheduler_p99_ms": audit["scheduler_lateness_p99_ns"]/1e6,
              "fixed_window_completions": audit["common_window_completions"],
              "fixed_window_ops_s": audit["common_window_achieved_ops_s"],
              "outstanding_at_deadline": audit["outstanding_at_deadline"],
              "offered_ops_s": number(run, "OfferedOpsPerSecond"),
              "drain_inclusive_runner_ops_s": number(run, "AchievedOpsPerSecond"),
              "origin_to_last_completion_ops_s": len(ops)*1e9/max(int(r["CompletionNs"]) for r in ops),
              "foreground_cpu_ms": number(run, "ForegroundCpuTotalMs"), "process_cpu_ms": number(run, "ProcessCpuTotalMs"),
              "peak_working_set_mib": number(run, "PeakWorkingSetBytes", 2**20),
              "working_set_start_mib": number(run, "WorkingSetStartBytes", 2**20),
              "working_set_end_mib": number(run, "WorkingSetEndBytes", 2**20),
              "private_commit_start_mib": number(run, "PrivateCommitStartBytes", 2**20),
              "private_commit_end_mib": number(run, "PrivateCommitEndBytes", 2**20)}
    for label in ("Service", "Response"):
        durations = sorted(int(r[label+"LatencyNs"]) for r in ops)
        for p in ("P50", "P95", "P99"):
            field = f"{label.lower()}_{p.lower()}_ms"
            rank = math.ceil(int(p[1:])*len(durations)/100)-1
            require(int(latency[label+"Latency"][p+"Ns"]) == durations[rank],
                    f"Latency quantile mismatch in {case['id']}")
            record[field] = number(latency[label+"Latency"], p+"Ns", 1e6)
            if label == "Response" and p == "P99":
                record["response_p99_ns"] = int(latency[label+"Latency"][p+"Ns"])
            for phase, cohort in enumerate(audit["phase_latency_ns"], 1):
                record[f"phase{phase}_{field}"] = cohort[label+"LatencyNs"][p.lower()]/1e6
        record[label.lower()+"_samples"] = int(latency[label+"Latency"]["SampleCount"])
    migrations = rows(path/"performance_migrations.csv")
    transitions = rows(path/"followup_transitions.csv")
    decisions = rows(path/"performance_controller.csv")
    for row in migrations:
        if row["State"] == "Completed":
            require(row["CandidateSequence"] == row["CutoverSequence"] == row["SourceSequence"] and
                    row["ReplayedMutations"] == row["CapturedMutations"], "Publication parity mismatch")
    if case["arm"] in (ENABLED, DISABLED):
        require(run["FinalActiveMutationSequence"] == run["ExpectedActiveMutationSequence"] != "",
                "Timed mutation sequence mismatch")
    return record, transitions, decisions, ops


def online_outcomes(record, transitions, decisions, ops):
    starts = [d for d in decisions if d["Action"] == "1"]
    reversal = next(d for d in decisions if d["ObservationNumber"] == "192")
    suppressions = [d for d in decisions if "disabled by ablation" in d["Reason"]]
    requests = [d for d in decisions if d["Action"] == "2"]
    require(len(starts) == len(transitions), "Controller starts and online attempts differ")
    first = transitions[0] if transitions else None
    cancelled = [t for t in transitions if t["State"] == "Cancelled"]
    explicit = [t for t in cancelled if t["Reason"] == "explicit cancellation"]
    before = bool(first and first["CutoverCommitted"] == "true" and
                  (reversal["ObservedCutoverCommitted"] == "true" or reversal["ObservedMigrationState"] == "Completed"))
    after = bool(first and first["CutoverCommitted"] == "true" and
                 any(int(s["ObservationNumber"]) == 192 and s["ObservedCutoverCommitted"] == "false" for s in suppressions))
    cleanup = sum(t["CutoverCommitted"] == "false" and t["RetiredGenerationPresent"] == "false" and
                  t["RemainingLogEntries"] == t["RemainingPreservedEntries"] == "0" for t in cancelled)
    require(cleanup == len(cancelled) and len(explicit) == len(requests), "Cancellation/cleanup count mismatch")
    require(all(t["OldIndexReclaimed"] == "true" for t in transitions if t["State"] == "Completed"),
            "Completed migration did not reclaim its retired generation")
    events = [{"seed": record["seed"], "arm": record["arm"], "observation": i,
               "scheduled_ms": int(ops[i-1]["ScheduledNs"])/1e6,
               "completion_ms": int(ops[i-1]["CompletionNs"])/1e6, "state": d["ObservedMigrationState"],
               "recommendation": {"0": "Hold", "1": "BPlusTree", "2": "PGM"}[d["Recommendation"]],
               "action": d["Action"], "reason": d["Reason"]}
              for d in decisions for i in [int(d["ObservationNumber"])]]
    return {"seed": record["seed"], "arm": record["arm"], "attempts": len(transitions),
            "reversal_window": int(reversal["Recommendation"] == "1"),
            "unpublished_at_reversal": int(bool(reversal["ObservedMigrationTarget"]) and reversal["ObservedCutoverCommitted"] == "false"),
            "requests": len(requests), "natural_cancel": int(bool(explicit)),
            "natural_cancellations": len(explicit), "guard_cancellations": len(cancelled)-len(explicit),
            "suppression_decisions": len(suppressions), "seeds_with_suppression": int(bool(suppressions)),
            "publications_before_reversal": int(before), "first_publication_after_suppression": int(after),
            "cleanup_passes": cleanup, "total_publications": sum(t["State"] == "Completed" for t in transitions),
            "subsequent_attempts": max(0, len(transitions)-1),
            "subsequent_publications": sum(t["State"] == "Completed" for t in transitions[1:])}, events


def analyze(raw, out):
    spec = json.loads((raw/"manifest.json").read_bytes())
    launch = json.loads((raw/"launch.json").read_bytes())
    ledger = json.loads((raw/"execution_ledger.json").read_bytes())
    require(launch["scope"] == "full" and not launch["tracked_dirty"] and
            sha(raw/"manifest.json") == launch["manifest_sha256"], "Invalid raw provenance")
    plan = make_plan(spec, False)
    planned = {row["id"]: row for row in plan}
    ledger_by_id = {row["id"]: row for row in ledger}
    require(len(ledger_by_id) == len(ledger) and ledger_by_id.keys() <= planned.keys(), "Unexpected ledger IDs")
    require([r["order"] for r in ledger] == sorted(r["order"] for r in ledger), "Ledger is out of order")
    validity, perf, transitions, outcomes, controllers, controls = [], [], [], [], [], []
    fingerprints = defaultdict(set)
    for key, case in planned.items():
        entry = ledger_by_id.get(key)
        row = {k: case[k] for k in ("id", "seed", "arm", "tier", "order")}
        row.update(attempted=entry is not None, completed=bool(entry and entry.get("exit_status") == 0),
                   outcome_valid=False, metric_coverage_valid=False, issue="Missing ledger entry")
        validity.append(row)
        if entry is None:
            continue
        require(all(entry[k] == case[k] for k in case), f"Executed descriptor differs for {key}")
        executable, *arguments = entry["command"]
        expected = [*case["args"], "--run-id", key, "--source-label", launch["head"],
                    "--execution-order", str(case["order"])]
        require(executable == launch["executables"][case["tier"]]["path"] and
                arguments[:-2] == expected and arguments[-2] == "--output" and Path(arguments[-1]).name == key,
                f"Executed command differs for {key}")
        if not entry["valid"]:
            row["issue"] = entry.get("validation_error", "Runner marked result invalid")
            continue
        path = raw/key
        scheduled = case["tier"] == "performance"
        audit = (check_performance if scheduled else check_checked)(path, spec, case)
        require(audit["fingerprint"] == entry["fingerprint"], f"Ledger fingerprint differs for {key}")
        head = one(path/("performance_run.csv" if scheduled else "run_summary.csv"))
        require(head["SourceLabel"] == launch["head"] and head["ExecutionOrder"] == str(case["order"]),
                f"Run provenance differs for {key}")
        fingerprints[case["seed"]].add(audit["fingerprint"])
        coverage = audit.get("scheduler_coverage_valid", True)
        row.update(outcome_valid=True, metric_coverage_valid=coverage, fingerprint=audit["fingerprint"],
                   scheduler_p99_ns=audit.get("scheduler_lateness_p99_ns"),
                   issue="" if coverage else "Dispatch lateness p99 exceeds the frozen 1 ms cutoff")
        if scheduled:
            record, stages, decisions, ops = read_performance(path, case, audit)
            perf.append(record)
            transitions.extend({"seed": case["seed"], "arm": case["arm"], **{k: v for k, v in t.items()
                                if k not in head or k == "RunId"}} for t in stages)
            if case["arm"] in (ENABLED, DISABLED):
                outcome, events = online_outcomes(record, stages, decisions, ops)
                outcomes.append(outcome)
                controllers.extend(events)
        elif case["tier"] == "same_trigger":
            stage = one(path/"migration_events.csv")
            latency = one(path/"latency_summary.csv")
            require(head["Mode"] == "Controlled" and stage["SourceFamily"] == "BPlusTree" and
                    stage["TargetFamily"] == "PGM" and stage["StartOperationId"] == "128",
                    f"Unequal control trigger/target for {key}")
            controls.append(dict(seed=case["seed"], arm=case["arm"], fingerprint=audit["fingerprint"],
                migration_ms=number(stage,"MigrationDurationNs",1e6), snapshot_ms=number(stage,"SnapshotNs",1e6),
                build_ms=number(stage,"BuildNs",1e6), barrier_ms=number(stage,"CutoverBarrierNs",1e6),
                checked_p50_ms=number(latency,"P50Ns",1e6), checked_p95_ms=number(latency,"P95Ns",1e6),
                checked_p99_ms=number(latency,"P99Ns",1e6), foreground_ms=number(head,"ForegroundRuntimeNs",1e6)))
    require(all(len(x) == 1 for x in fingerprints.values()), "Trace mismatch within a seed")
    require(perf and controls and outcomes, "Required result tiers unavailable")
    write_csv(out, "job_validity.csv", validity)
    write_csv(out, "performance_per_seed.csv", perf)
    write_csv(out, "transition_per_attempt.csv", transitions)
    write_csv(out, "controller_events.csv", controllers)
    write_csv(out, "cancellation_per_seed.csv", outcomes)
    write_csv(out, "same_trigger_per_seed.csv", controls)
    summaries, contrasts = [], []
    natural = {r["seed"] for r in outcomes if r["arm"] == ENABLED and r["natural_cancel"]}
    timed_by_scope = {
        "scheduler_eligible": [r for r in perf if r["scheduler_pass"]],
        "all_outcome_valid": perf,
        "conditional_on_enabled_natural_cancel": [r for r in perf if r["seed"] in natural],
    }
    for scope, records in timed_by_scope.items():
        for arm in ARMS:
            subset = [r for r in records if r["arm"] == arm]
            metrics = [k for k in perf[0] if k not in ("seed", "arm", "fingerprint", "scheduler_pass")]
            summaries.extend(dict(scope=scope, arm=arm, metric=m, **describe(r[m] for r in subset)) for m in metrics)
        enabled = {r["seed"]: r for r in records if r["arm"] == ENABLED}
        for arm in [DISABLED] if scope.startswith("conditional") else ARMS[:-2]+[DISABLED]:
            comparator = {r["seed"]: r for r in records if r["arm"] == arm}
            for metric, raw_key, scale in (("response_p99_ms", "response_p99_ns", 1e6),
                                            ("fixed_window_ops_s", "fixed_window_completions", .0768)):
                result = paired(enabled, comparator, raw_key, scope, (ENABLED, arm), scale)
                result["metric"] = metric
                contrasts.append(result)
    holm([r for r in contrasts if r["scope"] == "scheduler_eligible"])
    write_csv(out, "baseline_summary.csv", summaries)
    write_csv(out, "primary_paired.csv", contrasts)
    secondary = []
    for scope in ("all_outcome_valid", "conditional_on_enabled_natural_cancel"):
        records = timed_by_scope[scope]
        by_arm = [{r["seed"]:r for r in records if r["arm"] == arm} for arm in (ENABLED, DISABLED)]
        for metric in ("service_p50_ms","service_p95_ms","service_p99_ms","response_p50_ms","response_p95_ms",
                       "drain_inclusive_runner_ops_s","process_cpu_ms","foreground_cpu_ms","peak_working_set_mib",
                       "private_commit_end_mib"):
            secondary.append(paired(*by_arm, metric, scope, (ENABLED, DISABLED)))
    write_csv(out, "cancellation_secondary_paired.csv", secondary)
    control_arms = ("control-online","control-forced")
    group = [{r["seed"]:r for r in controls if r["arm"] == arm} for arm in control_arms]
    control_metrics = ("migration_ms", "snapshot_ms", "build_ms", "checked_p50_ms", "checked_p95_ms",
                       "checked_p99_ms", "foreground_ms")
    write_csv(out, "same_trigger_paired.csv", [paired(*group, m, "same_trigger", control_arms) for m in control_metrics])
    write_csv(out, "same_trigger_summary.csv",
              [{"arm": arm, "metric": m, **describe(r[m] for r in controls if r["arm"] == arm)}
               for arm in control_arms for m in (*control_metrics, "barrier_ms")])
    counts = []
    categories = ("reversal_window", "unpublished_at_reversal", "natural_cancel", "seeds_with_suppression",
                  "publications_before_reversal", "first_publication_after_suppression")
    for arm in (ENABLED, DISABLED):
        sub = [r for r in outcomes if r["arm"] == arm]
        for category in outcomes[0].keys() - {"seed", "arm"}:
            k = sum(r[category] for r in sub)
            lo, hi = exact_interval(k, len(sub)) if category in categories else (None, None)
            counts.append(dict(arm=arm, event=category, count=k, seed_runs=len(sub), proportion_ci_low=lo, proportion_ci_high=hi))
    write_csv(out, "cancellation_counts.csv", sorted(counts, key=lambda r: (r["arm"],r["event"])))
    pair_outcomes = [{r["seed"]:r for r in outcomes if r["arm"] == arm} for arm in (ENABLED, DISABLED)]
    discordances = []
    for event in categories:
        a, b = pair_outcomes
        pairs = [(a[s][event], b[s][event]) for s in sorted(a.keys() & b.keys())]
        up, down = pairs.count((1,0)), pairs.count((0,1))
        n = up+down
        p = min(1., 2*sum(math.comb(n,i) for i in range(min(up,down)+1))/2**n)
        discordances.append(dict(event=event, n=len(pairs), enabled_only=up, disabled_only=down, exact_p=p))
    write_csv(out, "cancellation_discordance.csv", discordances)
    stage_columns = [k for k in transitions[0] if k.endswith("Ns") or k.endswith("Entries") or k.endswith("Mutations")]
    stage_groups = sorted({(t["arm"], t["State"], t["TransitionOrdinal"]) for t in transitions})
    write_csv(out, "transition_summary.csv",
              [dict(arm=arm, state=state, ordinal=ordinal, metric=m, missing=len(sub)-stats["n"], **stats)
               for arm, state, ordinal in stage_groups
               for sub in [[t for t in transitions if (t["arm"],t["State"],t["TransitionOrdinal"]) == (arm,state,ordinal)]]
               for m in stage_columns for stats in [describe(number(t,m) for t in sub)]])
    artifacts = []
    for path in sorted(p for p in raw.rglob("*") if p.is_file()):
        artifacts.append(dict(file=path.relative_to(raw).as_posix(), bytes=path.stat().st_size, sha256=sha(path)))
    write_csv(out,"raw_checksums.csv",artifacts)
    result = {"planned":len(plan), "attempted":len(ledger), "completed":sum(r["completed"] for r in validity),
              "outcome_valid":sum(r["outcome_valid"] for r in validity),
              "coverage_valid":sum(r["metric_coverage_valid"] for r in validity), "fingerprint_seeds":len(fingerprints),
              "conditional_seeds":sorted(natural), "raw_files":len(artifacts),"raw_bytes":sum(r["bytes"] for r in artifacts),
              "numpy":np.__version__,"python":sys.version.split()[0],"script_sha256":sha(Path(__file__)),
              "launch":launch, "bootstrap_resamples":RESAMPLES}
    (out/"analysis_metadata.json").write_text(json.dumps(result,indent=2)+"\n",encoding="utf-8")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--raw",type=Path,required=True)
    parser.add_argument("--output",type=Path,required=True)
    args = parser.parse_args()
    require(args.raw.resolve() not in (args.output.resolve(), *args.output.resolve().parents),
            "Use an output directory outside the raw tree")
    args.output.mkdir(parents=True, exist_ok=False)
    print(json.dumps(analyze(args.raw,args.output),indent=2))


if __name__ == "__main__":
    main()
