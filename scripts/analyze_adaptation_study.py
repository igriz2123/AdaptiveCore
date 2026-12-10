"""Analyze recorded controller runs without launching a benchmark."""
import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path
from statistics import mean

from analyze_optional_study import chart, paired_effect, read_job, save_csv
from run_optional_study import digest, dump, require, rows


def analyze(raw, out):
    spec = json.loads((raw / "manifest.json").read_text())
    data = [json.loads(line) for line in (raw / "ledger.jsonl").read_text().splitlines()]
    require([r["case"] for r in data] == spec["cases"][:len(data)], "Ledger order differs from frozen plan")
    out.mkdir(parents=True, exist_ok=False)
    jobs, decisions, migrations, backend_time, validity = [], [], [], [], []
    for i, case in enumerate(spec["cases"]):
        r = data[i] if i < len(data) else {"error": "unattempted"}
        valid = "error" not in r
        validity.append({"id": case["id"], "tier": case["tier"], "valid": valid,
                         "eligible": r.get("scheduler_eligible"), "reason": r.get("error")})
        if not valid or case["tier"] != "timed":
            continue
        path = raw / "jobs" / case["id"]
        item = read_job(raw, r)
        ops = rows(path / "performance_operations.csv")
        run, = rows(path / "performance_run.csv")
        attempts = rows(path / "performance_migrations.csv")
        forecasts = rows(path / "decision_costs.csv") if (path / "decision_costs.csv").is_file() else []
        accepted = [x for x in forecasts if x["Selected"] == "true" and x["Action"] == "1"]
        if case["arm"].startswith("cost-"):
            require(len(accepted) == len(attempts), f"Missing accepted cost decision in {case['id']}")
        started = iter(accepted)
        decisions.extend({"id": case["id"], **x} for x in forecasts)
        item.update(cumulative_response_ms=sum(int(op["ResponseLatencyNs"]) for op in ops)/1e6,
                    attempts=len(attempts), completed=sum(x["State"] == "Completed" for x in attempts),
                    cancelled=sum(x["State"] == "Cancelled" for x in attempts),
                    rejection_windows=len({x["Window"] for x in forecasts if x["Action"] != "1"
                                           and x["ObservedState"] in ("Idle", "Cancelled", "Failed", "Completed")}),
                    total_migration_ms=sum(int(x["MigrationTotalNs"]) for x in attempts)/1e6,
                    maximum_pending=max((int(x["MaximumPendingEntries"]) for x in attempts), default=0),
                    maximum_sequence_lag=max((int(x["MaximumObservedSequenceLag"]) for x in attempts), default=0))
        jobs.append(item)
        active, last = case["initial"], 0
        end = int(run["ForegroundRuntimeNs"])
        durations = Counter()
        deadline = case["operations"] * 10**9 // int(case["options"]["rate"])
        last_write = int(run["LastSuccessfulMutationReturnNs"])
        for x in attempts:
            prediction = next(started, None)
            if prediction:
                require((prediction["Active"], prediction["Candidate"]) == (x["SourceFamily"], x["MigrationTargetFamily"]),
                        f"Forecast and migration edges disagree in {case['id']}")
            observed = int(x["MigrationTotalNs"])
            upper, lower = int(x["PublicationObservedUpperBoundNs"]), int(x["ReadyObservedNs"])
            def boundary(t):
                if x["State"] != "Completed": return x["State"]
                return "during" if upper and upper < t else "after" if lower >= t else "boundary uncertain"
            migrations.append({"id": case["id"], "cell": case["cell"], "arm": case["arm"],
                               "offer_convergence": boundary(deadline),
                               "write_convergence": boundary(last_write) if last_write else "no mutations",
                               "estimated_ns": prediction["MigrationNs"] if prediction else None,
                               "forecast_error_ns": observed - float(prediction["MigrationNs"]) if prediction else None,
                               "observed_ns": observed, **{k: x[k] for k in
                               ("SourceFamily", "MigrationTargetFamily", "State", "Reason", "SnapshotNs", "BuildNs",
                                "ActiveReplayNs", "ModelPrepareNs", "CatchupWallNs", "CutoverNs", "MaximumPendingEntries",
                                "MaximumObservedSequenceLag")}})
            if x["State"] == "Completed":
                observed_at = max(last, min(end, upper))
                durations[active] += observed_at - last
                last, active = observed_at, x["MigrationTargetFamily"]
        durations[active] += max(0, end-last)
        backend_time.extend({"id": case["id"], "family": family, "foreground_interval_ms": ns/1e6}
                            for family, ns in durations.items())
    identity = {job["id"]: (job["cell"], job["arm"]) for job in jobs}
    residence = Counter()
    arrivals = Counter()
    publications = Counter()
    for row in backend_time:
        residence[*identity[row["id"]], row["family"]] += row["foreground_interval_ms"]
    for row in migrations:
        key = row["cell"], row["arm"], row["MigrationTargetFamily"]
        arrivals[key] += 1
        publications[key] += row["State"] == "Completed"
    selection = [{"cell": cell, "arm": arm, "family": family, "attempts": arrivals[cell, arm, family],
                  "publications": publications[cell, arm, family], "foreground_interval_ms": residence[cell, arm, family]}
                 for cell, arm in sorted(set(identity.values())) for family in ("BPlusTree", "PGM", "OfficialDynamicPGM")]
    for name, records in (("validity", validity), ("per_job", jobs), ("decision_costs", decisions), ("backend_selection", selection),
                          ("migration_outcomes", migrations), ("backend_time", backend_time)):
        if records:
            save_csv(out / f"{name}.csv", records)
    metrics = ("response_p50_ms", "response_p95_ms", "response_p99_ms", "service_p50_ms", "service_p95_ms",
               "service_p99_ms", "cumulative_response_ms", "scheduled_window_ops_s", "drain_ops_s",
               "process_cpu_ms", "process_peak_mib", "process_end_private_mib", "total_migration_ms",
               "maximum_pending", "maximum_sequence_lag", "attempts", "completed", "cancelled", "rejection_windows")
    groups = defaultdict(dict)
    for j in jobs:
        groups[j["cell"], j["arm"]][j["seed"]] = j
    summary, pairs = [], []
    comparisons = spec.get("comparisons", [["cost-binary", x] for x in ("legacy", "fixed-bplus", "fixed-pgm")])
    for (cell, arm), group in list(groups.items()):
        for metric in metrics:
            values = [r[metric] for r in group.values() if r.get(metric) is not None]
            if values:
                summary.append({"cell": cell, "arm": arm, "metric": metric, "n": len(values), "mean": mean(values)})
        for first, second in comparisons:
            if arm != first:
                continue
            other = groups[cell, second]
            for population in ("all", "eligible"):
                matched = [(group[s], other[s]) for s in sorted(group.keys() & other.keys())
                           if population == "all" or group[s]["timing_eligible"] and other[s]["timing_eligible"]]
                for metric in metrics:
                    d = [a[metric] - b[metric] for a,b in matched if a.get(metric) is not None and b.get(metric) is not None]
                    if d:
                        pairs.append({"cell": cell, "first": first, "second": second, "metric": metric,
                                      "population": population, **paired_effect(d)})
    for name, values in (("summary", summary), ("paired", pairs)):
        if values:
            save_csv(out / f"{name}.csv", values)
    for metric, title in (("cumulative_response_ms", "Cumulative response time (ms)"),
                          ("scheduled_window_ops_s", "Fixed-window throughput (ops/s)")):
        primary = comparisons[0]
        points = [{**r, "label": r["cell"]} for r in pairs if r["metric"] == metric and
                  [r["first"],r["second"]] == primary and r["population"] == "eligible" and "ci95_low" in r]
        if points:
            chart(out / f"{metric}.svg", title, f"{primary[0]} − {primary[1]}, paired 95% interval", points)
    dump(out / "provenance.json", {"manifest": digest(raw / "manifest.json"), "analyzer": digest(Path(__file__)),
                                  "raw_inventory": digest(raw / "SHA256SUMS.txt"), "valid": sum(x["valid"] for x in validity)})
    with (out / "SHA256SUMS.txt").open("x", encoding="utf-8") as f:
        for path in sorted(out.iterdir()):
            if path.name != "SHA256SUMS.txt":
                f.write(f"{digest(path)}  {path.name}\n")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("raw", type=Path)
    p.add_argument("output", type=Path)
    a = p.parse_args()
    analyze(a.raw, a.output)
