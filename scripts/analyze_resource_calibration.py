"""Summarize calibration evidence, without drawing index-performance conclusions."""
import argparse
import csv
import json
from pathlib import Path
import statistics


def stats(values):
    mean = statistics.mean(values)
    sd = statistics.stdev(values) if len(values) > 1 else None
    return {"n": len(values), "mean": mean, "sd": sd, "cv_percent": sd / mean * 100 if sd is not None and mean else None,
            "min": min(values), "max": max(values)}


def analyze(root):
    groups = {}
    for path in sorted(Path(root).rglob("run_summary.csv")):
        with path.open(newline="", encoding="utf-8") as stream:
            rows = list(csv.DictReader(stream))
        if len(rows) != 1:
            raise ValueError(f"Not an isolated result: {path}")
        row = rows[0]
        required_true = ("ExactReferenceEqual", "ExactOnceTraceExecution", "TeardownComplete", "FreshProcess")
        mismatch_expected = "" if row["MeasurementTier"] == "direct" else "0"
        if any(row[key] != "true" for key in required_true) or row["OperationResultMismatchCount"] != mismatch_expected or row["ParityViolationDetected"] != "false":
            raise ValueError(f"Invalid run: {path}")
        with (path.parent / "latency_summary.csv").open(newline="", encoding="utf-8") as stream:
            latency = next(csv.DictReader(stream))
        if int(latency["Samples"]) != int(row["OperationCount"]):
            raise ValueError("Latency sample count mismatch")
        if not (0 <= float(latency["P50Ns"]) <= float(latency["P95Ns"]) <= float(latency["P99Ns"]) <= float(latency["MaximumNs"])):
            raise ValueError("Invalid latency quantiles")
        if row["MeasurementTier"] == "instrumented" and row["ResourceMetricStatus"].startswith("windows"):
            if any(not row[key] or float(row[key]) < 0 for key in ("ProcessCpuUserMs", "ProcessCpuSystemMs", "ProcessCpuTotalMs", "WorkingSetStartBytes", "WorkingSetEndBytes", "PeakWorkingSetBytes")):
                raise ValueError("Unavailable or negative Windows metrics")
            if float(row["PeakWorkingSetBytes"]) < max(float(row["WorkingSetStartBytes"]), float(row["WorkingSetEndBytes"])):
                raise ValueError("Invalid working-set peak")
        with (path.parent / "migration_events.csv").open(newline="", encoding="utf-8") as stream:
            migrations = list(csv.DictReader(stream))
        key = tuple(row[field] for field in ("SourceLabel", "Configuration", "MeasurementTier", "InitialEntries", "OperationCount", "Clients", "RequestedInitialFamily", "TraceFingerprint", "Mode", "ControlledStartAfter", "Seed", "PhaseOperationCounts")) + (str(path.parent.parent.relative_to(root)),)
        groups.setdefault(key, []).append((row, latency, migrations))
    output = []
    for key, records in groups.items():
        values = {"source": key[0], "configuration": key[1], "tier": key[2], "initial_entries": int(key[3]),
                  "operations": int(key[4]), "clients": int(key[5]), "initial_family": key[6], "fingerprint": key[7],
                  "mode": key[8], "controlled_start_after": key[9], "seed": key[10], "phases": key[11], "series": key[12]}
        for field in ("ForegroundOpsPerSecond", "InitializationNs", "TotalRuntimeNs", "MeasuredCallNs", "MeasurementEnvelopeNs", "TracePrepareNs",
                      "ForegroundRuntimeNs", "ProcessCpuTotalMs", "PeakWorkingSetBytes"):
            measurements = [float(row[field]) for row, _, _ in records if row[field]]
            if measurements:
                values[field] = stats(measurements)
        for field in ("AverageNs", "P50Ns", "P95Ns", "P99Ns"):
            values[field] = stats([float(latency[field]) for _, latency, _ in records])
        values["migrations"] = [{field: migration[field] for field in ("State", "MigrationDurationNs", "BuildNs", "SnapshotEntries", "LogPeakEntries", "LogPeakEstimatedBytes", "SnapshotEstimatedLogicalBytes", "CandidatePgmModelBytes")}
                                 for _, _, migrations in records for migration in migrations]
        output.append(values)
    return output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root")
    parser.add_argument("--output", required=True)
    args = parser.parse_args()
    result = analyze(args.root)
    with Path(args.output).open("x", encoding="utf-8") as stream:
        json.dump(result, stream, indent=2)
    print(f"Validated {sum(group['ForegroundOpsPerSecond']['n'] for group in result)} isolated runs in {len(result)} groups")


if __name__ == "__main__":
    main()
