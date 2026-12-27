"""Validate sequence coverage and summarize matched migration-extension effects."""
import argparse
from collections import defaultdict
import json
from pathlib import Path

from analyze_optional_study import chart, paired_effect, percentages, read_job, save_csv
from run_optional_study import digest, dump, require, rows


def analyze(raw, output):
    spec = json.loads((raw / "manifest.json").read_text())
    receipts = [json.loads(line) for line in (raw / "ledger.jsonl").read_text().splitlines()]
    output.mkdir(exist_ok=False)
    validity, records = [], []
    for i, case in enumerate(spec["cases"]):
        receipt = receipts[i] if i < len(receipts) else {"error": "unattempted", "case": case}
        require(receipt["case"] == case, "Execution order differs from manifest")
        valid = "error" not in receipt
        validity.append({"id": case["id"], "valid": valid, "eligible": receipt.get("scheduler_eligible"),
                         "reason": receipt.get("error")})
        if not valid:
            continue
        directory = raw / "jobs" / case["id"]
        migration, = rows(directory / "performance_migrations.csv")
        start = int(migration["SnapshotSequence"])
        logical = int(migration["ReplayedMutations"])
        physical = int(migration["PhysicalReplayOperations"])
        for event in rows(directory / "performance_replay.csv"):
            end = int(event["MutationSequence"])
            count = int(event["LogicalMutationsCovered"])
            require(count > 0 and start + count == end, "Replay interval coverage is invalid")
            start = end
        require(start == int(migration["CandidateSequence"]) and
                logical == start - int(migration["SnapshotSequence"]), "Replay watermark is inconsistent")
        if case["tier"] != "timed":
            continue
        item = read_job(raw, receipt)
        run, = rows(directory / "performance_run.csv")
        operations = rows(directory / "performance_operations.csv")
        item.update(published=int(migration["State"] == "Completed"), outcome=migration["State"],
                    reason=migration["Reason"], logical=logical, physical=physical,
                    saved=logical - physical if migration["State"] == "Completed" else None,
                    reduction_fraction=1 - physical / logical if logical and migration["State"] == "Completed" else None,
                    captured=int(migration["CapturedMutations"]), backlog=int(migration["MaximumPendingEntries"]),
                    lag=int(migration["MaximumObservedSequenceLag"]), buffer_bytes=int(migration["PeakRetainedLogEstimatedBytes"]),
                    coalescing_ms=int(migration["CoalescingNs"]) / 1e6,
                    distinct_batch_keys=int(migration["DistinctKeysAcrossBatches"]) if migration["DistinctKeysAcrossBatches"] else None,
                    cleanup_ms=float(migration["CancellationCleanupNs"]) / 1e6 if migration["CancellationCleanupNs"] else None)
        if "latency-target-us" in case["options"]:
            target = 1000 * case["options"]["latency-target-us"]
            for kind in ("Service", "Response"):
                item[f"{kind.lower()}_target_fraction"] = sum(
                    int(op[kind + "LatencyNs"]) > target for op in operations) / len(operations)
            wait = [int(op["ForegroundIndexWaitNs"]) for op in operations if op.get("ForegroundIndexWaitNs")]
            if wait:
                for percentile, amount in percentages(wait).items():
                    item[f"foreground_wait_{percentile}_ms"] = amount / 1e6
        for name in ("SchedulerCheckpoints", "SchedulerPacedCheckpoints", "SchedulerPauseNs", "SchedulerDecisionNs"):
            item[name] = int(migration[name]) if migration.get(name) else None
        if "adaptive-schedule" in case["options"]:
            decision_rows = rows(directory / "migration_scheduler.csv")
            item["scheduler_rows"] = len(decision_rows)
            for name in ("foreground latency pressure", "logical backlog pressure", "migration deadline approaching"):
                item[name] = sum(row["Reason"] == name for row in decision_rows)
        item["offered_ops_s"] = float(run["OfferedOpsPerSecond"])
        records.append(item)
    save_csv(output / "validity.csv", validity)
    save_csv(output / "per_job.csv", records)
    by_arm = defaultdict(dict)
    for item in records:
        by_arm[item["cell"], item["arm"]][item["seed"]] = item
    comparisons = [("compressed", "original")]
    if spec["study"] == "scheduler":
        comparisons += [("adaptive", "original"), ("combined", "compressed"), ("combined", "original")]
    metrics = ("physical", "logical", "captured", "backlog", "lag", "buffer_bytes", "coalescing_ms", "cleanup_ms",
               "published", "MigrationTotal_ms", "ActiveReplay_ms", "Snapshot_ms", "Build_ms", "ModelPrepare_ms",
               "response_p50_ms", "response_p95_ms", "response_p99_ms", "service_p50_ms", "service_p95_ms",
               "service_p99_ms", "scheduled_window_ops_s", "drain_ops_s", "process_cpu_ms", "process_peak_mib",
               "service_target_fraction", "response_target_fraction", "foreground_wait_p50_ms", "foreground_wait_p95_ms",
               "foreground_wait_p99_ms", "SchedulerPauseNs", "SchedulerDecisionNs")
    effects = []
    for cell in dict.fromkeys(x["cell"] for x in records):
        for first, second in comparisons:
            a, b = by_arm[cell, first], by_arm[cell, second]
            paired = [(a[s], b[s]) for s in sorted(a.keys() & b.keys())]
            for population in ("all", "eligible"):
                pairs = paired if population == "all" else [(x,y) for x,y in paired if x["timing_eligible"] and y["timing_eligible"]]
                for metric in metrics:
                    diffs = [x[metric] - y[metric] for x,y in pairs if x.get(metric) is not None and y.get(metric) is not None]
                    if diffs:
                        effects.append({"cell": cell, "first": first, "second": second, "population": population,
                                        "metric": metric, **paired_effect(diffs)})
    save_csv(output / "paired.csv", effects)
    for metric, title in (("physical", "Physical candidate replay calls"), ("response_p99_ms", "Foreground response p99 (ms)"),
                          ("MigrationTotal_ms", "Migration duration (ms)")):
        first, second = ("adaptive", "original") if spec["study"] == "scheduler" else comparisons[0]
        points = [{**row, "label": row["cell"]} for row in effects if row["metric"] == metric and
                  row["population"] == "eligible" and row["first"] == first and row["second"] == second and "ci95_low" in row]
        if points:
            chart(output / f"{metric}.svg", title, f"{first} minus {second}, paired 95% interval", points)
    dump(output / "provenance.json", {"manifest": digest(raw / "manifest.json"), "raw_inventory": digest(raw / "SHA256SUMS.txt"),
                                     "analyzer": digest(Path(__file__)), "outcome_valid": sum(x["valid"] for x in validity)})
    with (output / "SHA256SUMS.txt").open("x", encoding="utf-8") as inventory:
        for path in sorted(output.iterdir()):
            if path.name != "SHA256SUMS.txt":
                inventory.write(f"{digest(path)}  {path.name}\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("raw", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    analyze(args.raw, args.output)
