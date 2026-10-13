"""Summarize explicitly selected runner output directories; never execute experiments."""
import argparse
import csv
import json
from pathlib import Path
import statistics
import sys

sys.dont_write_bytecode = True
from run_performance_cases import read_result


def analyze(root):
    root = Path(root)
    manifest = json.loads((root / "execution_manifest.json").read_text())
    rows = []
    groups = {}
    for entry in manifest:
        if entry.get("exit_status") != 0 or not entry.get("validated"):
            raise ValueError(f"Unvalidated child: {entry['name']}")
        data = read_result(root / entry["name"])
        run, latency, windows = data["run"], data["latencies"], data["windows"]
        row = {"name": entry["name"], "run": run,
               "latencies": latency,
               "maximum_offered_not_admitted": max((int(w["OfferedNotAdmitted"]) for w in windows if w["OfferedNotAdmitted"]), default=None),
               "maximum_dispatched_not_started": max((int(w["DispatchedNotStarted"]) for w in windows if w["DispatchedNotStarted"]), default=None),
               "window_backlog": [{k: w[k] for k in ("IntervalEndNs", "OfferedNotAdmitted", "DispatchedNotStarted")} for w in windows],
               "window_count": len(windows)}
        with (root / entry["name"] / "performance_migrations.csv").open(newline="") as stream:
            row["migrations"] = list(csv.DictReader(stream))
        rows.append(row)
        key = " / ".join(run[k] for k in ("Backend", "ArrivalMode", "Clients", "InitialEntries", "Operations", "OfferedOpsPerSecond", "SpinWindowUs", "LatencySamplingEnabled", "TelemetryEnabled", "ResourceSamplingEnabled", "ControlMode"))
        key += " / " + run.get("LatencySampleStride", "1") + " / " + run.get("AdmissionTimestampsComplete", "true")
        groups.setdefault(key, []).append(float(run["AchievedOpsPerSecond"]))
    summaries = {}
    for key, values in groups.items():
        mean = statistics.mean(values)
        sd = statistics.stdev(values) if len(values) > 1 else None
        summaries[key] = {"count": len(values), "mean_ops_s": mean,
                          "sample_sd_ops_s": sd, "cv_percent": sd / mean * 100 if sd is not None else None}
    return {"root": str(root.resolve()), "runs": rows, "groups": summaries}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directories", nargs="+")
    parser.add_argument("--output", required=True, help="Fresh JSON file")
    args = parser.parse_args()
    results = [analyze(path) for path in args.directories]
    with Path(args.output).open("x", encoding="utf-8") as stream:
        json.dump(results, stream, indent=2)


if __name__ == "__main__":
    main()
