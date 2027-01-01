"""Analyze event accounting, periodic misses, controlled labels and paired overhead."""
import argparse
from collections import defaultdict
import json
from pathlib import Path

from analyze_optional_study import chart, paired_effect, read_job, save_csv
from run_optional_study import digest, dump, require, rows


def analyze(raw, out):
    out.mkdir(exist_ok=False)
    manifest = json.loads((raw / "manifest.json").read_text())
    ledger = [json.loads(line) for line in (raw / "ledger.jsonl").read_text().splitlines()]
    cases = defaultdict(dict)
    validity = []
    for position, case in enumerate(manifest["cases"]):
        receipt = ledger[position] if position < len(ledger) else {"case": case, "error": "unattempted"}
        require(receipt["case"] == case, "Frozen case order differs")
        validity.append({"id": case["id"], "valid": "error" not in receipt, "reason": receipt.get("error", "")})
        if "error" in receipt:
            continue
        data = read_job(raw, receipt)
        job = raw / "jobs" / case["id"]
        migrations = rows(job / "performance_migrations.csv")
        data["published"] = int(bool(migrations) and migrations[0]["State"] == "Completed")
        data["cancelled"] = int(bool(migrations) and migrations[0]["State"] == "Cancelled")
        if migrations:
            m = migrations[0]
            data["migration_ms"] = int(m["MigrationTotalNs"]) / 1e6
            data["migration_reason"] = m["Reason"]
        if (job / "event_migration_memory.csv").exists():
            events = rows(job / "event_migration_memory.csv")
            for event in events:
                data.update({k: int(v) for k, v in event.items() if k not in ("MigrationOrdinal", "State") and v})
        if (job / "migration_components.csv").exists():
            for component in ("SnapshotRetainedLogicalBytes", "PendingEstimatedBytes", "DetachedEstimatedBytes"):
                observed = [int(row[component]) for row in rows(job / "migration_components.csv") if row[component]]
                if observed:
                    data[f"Periodic{component}"] = max(observed)
        if (job / "controlled_memory_admission.csv").exists():
            decision, = rows(job / "controlled_memory_admission.csv")
            data.update(budget_outcome=decision["Outcome"], forecast_bytes=float(decision["ForecastBytes"]),
                        budget_bytes=int(decision["BudgetBytes"]))
        cases[case["cell"], case["seed"]][case["arm"]] = data
    save_csv(out / "validity.csv", validity)
    save_csv(out / "per_job.csv", [r for group in cases.values() for r in group.values()])
    contrasts = defaultdict(list)
    classifiers, misses = [], []
    metrics = ("response_p95_ms", "response_p99_ms", "scheduled_window_ops_s", "process_cpu_ms",
               "process_peak_mib", "migration_ms", "published", "cancelled")
    for (cell, seed), arms in cases.items():
        for first, second in (("events", "off"), ("periodic", "off"), ("events", "periodic"),
                              ("budget-tight", "events"), ("budget-roomy", "events"), ("events", "fixed-source")):
            if first not in arms or second not in arms:
                continue
            a, b = arms[first], arms[second]
            for stat in metrics:
                if a.get(stat) is not None and b.get(stat) is not None:
                    delta = a[stat] - b[stat]
                    contrasts[cell, first, second, "all", stat].append(delta)
                    if a["timing_eligible"] and b["timing_eligible"]:
                        contrasts[cell, first, second, "eligible", stat].append(delta)
        shadow = arms.get("events", {})
        periodic = arms.get("periodic", {})
        if "IncrementalPeakEstimatedBytes" not in shadow:
            continue
        for name, column in (("Snapshot", "SnapshotRetainedLogicalBytes"), ("Pending", "PendingEstimatedBytes"),
                             ("Detached", "DetachedEstimatedBytes")):
            point = periodic.get("Periodic" + column)
            peak = shadow[name + "PeakBytes"]
            misses.append({"cell": cell, "seed": seed, "component": name, "event_bytes": peak,
                           "periodic_bytes": point, "completely_missed": peak > 0 and point == 0})
        for arm in ("budget-tight", "budget-roomy"):
            if arm not in arms:
                continue
            a = arms[arm]
            actual = shadow["IncrementalPeakEstimatedBytes"]
            exceed = actual > a["budget_bytes"]
            rejected = a["budget_outcome"].startswith("reject")
            classifiers.append({"cell": cell, "seed": seed, "arm": arm, "budget_bytes": a["budget_bytes"],
                "forecast_bytes": a["forecast_bytes"], "shadow_estimated_peak_bytes": actual,
                "error_bytes": a["forecast_bytes"] - actual, "exceeds": exceed, "rejected": rejected,
                "correct": exceed == rejected, "published_shadow": shadow["published"], "cancelled_shadow": shadow["cancelled"]})
    effects = [{"cell": cell, "first": a, "second": b, "population": population, "metric": metric, **paired_effect(delts)}
               for (cell, a, b, population, metric), delts in contrasts.items()]
    save_csv(out / "paired.csv", effects)
    save_csv(out / "shadow.csv", classifiers)
    save_csv(out / "periodic_misses.csv", misses)
    for metric, title, units in (("response_p99_ms", "Foreground response p99", "Event-driven minus disabled (ms)"),
                                 ("process_cpu_ms", "Process CPU cost", "Event-driven minus disabled (ms)")):
        points = [{**r, "label": r["cell"]} for r in effects if r["first"] == "events" and r["second"] == "off"
                  and r["metric"] == metric and r["population"] == "eligible" and "ci95_low" in r]
        if points:
            chart(out / (metric + ".svg"), title, units, points)
    dump(out / "provenance.json", {"manifest": digest(raw / "manifest.json"), "valid": sum(r["valid"] for r in validity),
                                    "analyzer_sha256": digest(Path(__file__))})
    with (out / "SHA256SUMS.txt").open("x", encoding="utf-8") as index:
        for file in sorted(out.iterdir()):
            if file.name != "SHA256SUMS.txt":
                index.write(f"{digest(file)}  {file.name}\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("raw", type=Path)
    parser.add_argument("output", type=Path)
    options = parser.parse_args()
    analyze(options.raw, options.output)
