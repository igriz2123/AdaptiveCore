"""Validate saved pilot outputs and summarize evidence; never launch experiments."""
import argparse
import csv
import json
from pathlib import Path
import statistics
import sys

sys.dont_write_bytecode = True
from run_research_pilots import verify


def analyze(root):
    root = Path(root)
    manifest = json.loads((root / "execution_manifest.json").read_text())
    rows, groups = [], {}
    for entry in manifest:
        if entry.get("exit_status") != 0 or not entry.get("validated"):
            raise ValueError(f"Unvalidated pilot: {entry['name']}")
        data = verify(root / entry["name"], entry["workload"])
        row = {"name": entry["name"], "workload": entry["workload"], "execution": entry["execution"], **data}
        if "run" in data:
            with (root / entry["name"] / "performance_migrations.csv").open(newline="") as stream:
                row["migrations"] = list(csv.DictReader(stream))
            windows = data["windows"]
            source_count = sum(int(w["CapturedSourceMutations"] or 0) for w in windows)
            if windows and source_count != sum(int(m["CapturedMutations"]) for m in row["migrations"]):
                raise ValueError("Source capture classification does not conserve migration mutations")
            def maximum(field):
                values = [int(w[field]) for w in windows if w[field]]
                return max(values) if values else None
            row["window_summary"] = {"count": len(windows), "captured_source_mutations": source_count,
                                     "maximum_offered_outstanding": maximum("OfferedNotCompleted"),
                                     "maximum_dispatched_outstanding": maximum("DispatchedNotCompleted"),
                                     "maximum_sampled_lag": maximum("SequenceLag"),
                                     "maximum_sampled_pending": maximum("PendingEntries"),
                                     "maximum_sampled_detached_unapplied": maximum("DetachedUnappliedEntries"),
                                     "maximum_lambda": max((float(w["LambdaMutationsPerSecond"]) for w in windows), default=None),
                                     "maximum_source_lambda": max((float(w["SourceLambdaMutationsPerSecond"]) for w in windows if w["SourceLambdaMutationsPerSecond"]), default=None),
                                     "maximum_mu": max((float(w["MuApplicationsPerSecond"]) for w in windows), default=None)}
            # Aggregate only bins with capture/replay work; not a replay capacity estimate.
            busy = [w for w in windows if int(w["CapturedSourceMutations"] or 0) or int(w["ReplayApplications"])]
            duration = sum(int(w["IntervalEndNs"])-int(w["IntervalStartNs"]) for w in busy)
            row["capture_replay_bins"] = {"count": len(busy), "duration_ns": duration,
                                          "source_lambda": source_count*1e9/duration if duration else None,
                                          "mu": sum(int(w["ReplayApplications"]) for w in busy)*1e9/duration if duration else None}
            key = f"{data['run']['Backend']}/{entry['execution']['profile']}/{entry['execution']['sample-stride']}"
            if "rep" in entry["name"]:
                groups.setdefault(key, []).append(float(data["run"]["AchievedOpsPerSecond"]))
        rows.append(row)
    summaries = {key: {"count": len(values), "mean_ops_s": statistics.mean(values),
                       "sd_ops_s": statistics.stdev(values) if len(values)>1 else None}
                 for key, values in groups.items()}
    return {"root": str(root.resolve()), "runs": rows, "profile_groups": summaries}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directories", nargs="+")
    parser.add_argument("--output", required=True)
    args = parser.parse_args()
    results = [analyze(path) for path in args.directories]
    with Path(args.output).open("x", encoding="utf-8") as stream:
        json.dump(results, stream, indent=2)


if __name__ == "__main__":
    main()
