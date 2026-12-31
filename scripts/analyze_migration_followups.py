"""Produce directional stage and contention summaries or seed-paired ablation tables."""
import argparse
from collections import defaultdict
import json
from pathlib import Path
from statistics import mean, median

from analyze_optional_study import chart, paired_effect, percentages, read_job, save_csv
from run_optional_study import digest, dump, require, rows


def analyze(raw, out):
    spec = json.loads((raw / "manifest.json").read_text())
    ledger = [json.loads(line) for line in (raw / "ledger.jsonl").read_text().splitlines()]
    out.mkdir(exist_ok=False)
    validity, data = [], []
    numeric = ("SnapshotNs", "BuildNs", "ModelPrepareNs", "ActiveReplayNs", "CatchupWallNs", "CutoverNs",
               "GateWaitNs", "ReaderDrainNs", "ReclamationNs", "MigrationTotalNs", "PhysicalReplayOperations", "ReplayedMutations",
               "MaximumPendingEntries", "MaximumObservedSequenceLag", "PeakRetainedLogEstimatedBytes", "CoalescingNs",
               "CompressionEstimationNs", "SelectiveCompressedBatches", "SchedulerPauseNs", "SchedulerDecisionNs")
    for i, case in enumerate(spec["cases"]):
        receipt = ledger[i] if i < len(ledger) else {"case": case, "error": "unattempted"}
        require(receipt["case"] == case, "Frozen order differs")
        valid = "error" not in receipt
        validity.append({"id": case["id"], "valid": valid, "eligible": receipt.get("scheduler_eligible"), "reason": receipt.get("error")})
        if not valid:
            continue
        job = raw / "jobs" / case["id"]
        migration, = rows(job / "performance_migrations.csv")
        expected = int(migration["SnapshotSequence"])
        for event in rows(job / "performance_replay.csv"):
            expected += int(event["LogicalMutationsCovered"])
            require(expected == int(event["MutationSequence"]), "Discontinuous replay interval")
        require(expected == int(migration["CandidateSequence"]), "Final watermark differs")
        report = read_job(raw, receipt)
        report.update({name: int(migration[name]) for name in numeric if migration.get(name)})
        report["published"] = int(migration["State"] == "Completed")
        report["reason"] = migration["Reason"]
        ops = rows(job / "performance_operations.csv")
        report["cumulative_response_ms"] = sum(int(op["ResponseLatencyNs"]) for op in ops) / 1e6
        for column in ("ForegroundIndexWaitNs", "AdmissionGateWaitNs", "GenerationLockWaitNs"):
            measured = [int(op[column]) for op in ops if op.get(column)]
            if measured:
                report[column + "P99"] = percentages(measured)["p99"]
        for filename in ("migration_components.csv",):
            if (job / filename).is_file():
                points = rows(job / filename)
                for column in points[0] if points else ():
                    if not column.endswith("Bytes"):
                        continue
                    values = [int(x[column]) for x in points if x[column]]
                    if values:
                        report[column] = max(values)
        data.append(report)
    save_csv(out / "validity.csv", validity)
    save_csv(out / "per_job.csv", data)
    groups = defaultdict(dict)
    for item in data:
        groups[item["cell"], item["arm"]][item["seed"]] = item
    metrics = (*numeric, "published", "foreground_cpu_ms", "process_cpu_ms", "process_peak_mib",
               "cumulative_response_ms", "scheduled_window_ops_s", "service_p99_ms", "response_p99_ms",
               "ForegroundIndexWaitNsP99", "AdmissionGateWaitNsP99", "GenerationLockWaitNsP99")
    effects, summary = [], []
    for (cell, arm), samples in groups.items():
        for metric in dict.fromkeys((*metrics, *[m for row in samples.values() for m in row if m.endswith("Bytes")])):
            values = [row[metric] for row in samples.values() if row.get(metric) is not None]
            if values:
                summary.append({"cell": cell, "arm": arm, "metric": metric, "n": len(values),
                                "mean": mean(values), "median": median(values)})
        for first, second in spec["comparisons"]:
            if first != arm:
                continue
            other = groups[cell, second]
            pairs = [(samples[s], other[s]) for s in sorted(samples.keys() & other.keys())]
            for population in ("all", "eligible"):
                for metric in metrics:
                    differences = [a[metric] - b[metric] for a, b in pairs if metric in a and metric in b and
                                   (population == "all" or a["timing_eligible"] and b["timing_eligible"])]
                    if differences:
                        effects.append({"cell": cell, "first": first, "second": second, "metric": metric,
                                        "population": population, **paired_effect(differences)})
    save_csv(out / "summary.csv", summary)
    if spec["study"] == "memory":
        contrasts = []
        for regime in ("fixed", "growing"):
            reference = groups[regime + "1", "original"]
            for clients in (2, 4, 8):
                sample = groups[regime + str(clients), "original"]
                for metric in ("AdmissionGateWaitNsP99", "GenerationLockWaitNsP99", "response_p99_ms", "process_peak_mib"):
                    changes = [sample[s][metric] - reference[s][metric] for s in sorted(sample.keys() & reference.keys())
                               if metric in sample[s] and metric in reference[s]]
                    if changes:
                        contrasts.append({"regime": regime, "clients": clients, "reference_clients": 1,
                                          "metric": metric, **paired_effect(changes)})
        save_csv(out / "exploratory_load_contrasts.csv", contrasts)
    if effects:
        save_csv(out / "paired.csv", effects)
        for metric in ("ActiveReplayNs", "response_p99_ms"):
            points = [{**row, "label": row["cell"]} for row in effects if row["metric"] == metric and
                      row["population"] == "eligible" and [row["first"], row["second"]] == spec["comparisons"][0]
                      and "ci95_low" in row]
            if points:
                chart(out / f"{metric}.svg", metric, "Paired estimate and 95% interval", points)
    dump(out / "provenance.json", {"valid": sum(x["valid"] for x in validity), "manifest": digest(raw / "manifest.json"),
                                   "analyzer": digest(Path(__file__)), "raw_inventory": digest(raw / "SHA256SUMS.txt")})
    with (out / "SHA256SUMS.txt").open("x", encoding="utf-8") as index:
        for path in sorted(out.iterdir()):
            if path.name != "SHA256SUMS.txt":
                index.write(f"{digest(path)}  {path.name}\n")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("raw", type=Path)
    p.add_argument("output", type=Path)
    a = p.parse_args()
    analyze(a.raw, a.output)
