"""Summarize episodes and label matched admission feasibility against forced shadow trials."""
import argparse
from collections import Counter
import json
from pathlib import Path

from analyze_adaptation_study import analyze
from analyze_optional_study import save_csv
from run_optional_study import digest, rows


def summarize(raw, out):
    analyze(raw, out)
    ledger = [json.loads(line) for line in (raw / "ledger.jsonl").read_text().splitlines()]
    groups, shadow, counts = {}, [], Counter()
    for receipt in ledger:
        if "error" in receipt:
            continue
        case = receipt["case"]
        job = raw / "jobs" / case["id"]
        migrations = rows(job / "performance_migrations.csv")
        key = case["cell"], case["seed"], case["arm"]
        groups[key] = (job, migrations)
        for m in migrations:
            counts[case["cell"], case["arm"], m["State"], m["Reason"]] += 1
    for (cell, seed, arm), (job, migrations) in groups.items():
        if arm != "admission":
            continue
        for event in rows(job / "migration_admission.csv"):
            counts[cell, arm, "forecast", event["Outcome"]] += 1
            if (event["Source"], event["Target"], event["Observation"]) != ("BPlusTree", "PGM", "256"):
                continue
            reference = groups.get((cell, seed, "edge-bplus-pgm"))
            if not reference:
                continue
            m, = reference[1]
            after = m["State"]
            forecast = ("rejected" if event["Outcome"] in ("backlog risk", "memory risk") else
                        "passes resource screen" if event["ProjectedPeak"] else "unclassified")
            shadow.append({"cell": cell, "seed": seed, "resource_forecast": forecast, "shadow_outcome": after,
                           "decision": event["Outcome"], "reason": m["Reason"], "projected_peak": event["ProjectedPeak"],
                           "shadow_peak": m["MaximumPendingEntries"],
                           "false_resource_rejection": forecast == "rejected" and after == "Completed",
                           "false_feasible_forecast": forecast == "passes resource screen" and m["Reason"] == "delta backlog limit"})
    save_csv(out / "admission_outcomes.csv", [{"cell": c, "arm": a, "category": k, "reason": r, "count": n}
                                             for (c, a, k, r), n in sorted(counts.items())])
    save_csv(out / "matched_shadow.csv", shadow)
    for name in ("admission_outcomes.csv", "matched_shadow.csv"):
        with (out / "SHA256SUMS.txt").open("a", encoding="utf-8") as f:
            f.write(f"{digest(out / name)}  {name}\n")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("raw", type=Path)
    p.add_argument("output", type=Path)
    a = p.parse_args()
    summarize(a.raw, a.output)
