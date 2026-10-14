"""Execute a supplied calibration plan serially, in fresh processes, without a shell."""
import argparse
import csv
import json
from pathlib import Path
import subprocess
import sys

sys.dont_write_bytecode = True


def selected_latency_count(operations, seed, stride):
    if stride < 1:
        raise ValueError("Invalid sampling stride")
    if stride == 1:
        return operations
    mask = (1 << 64) - 1
    count = 0
    for operation_id in range(1, operations + 1):
        x = ((operation_id ^ (seed << 32)) + 0x9e3779b97f4a7c15) & mask
        x = ((x ^ (x >> 30)) * 0xbf58476d1ce4e5b9) & mask
        x = ((x ^ (x >> 27)) * 0x94d049bb133111eb) & mask
        count += ((x ^ (x >> 31)) % stride == 0)
    return count


def read_result(directory):
    directory = Path(directory)
    with (directory / "performance_run.csv").open(newline="", encoding="utf-8") as stream:
        runs = list(csv.DictReader(stream))
    if len(runs) != 1:
        raise ValueError("Expected one performance run per process")
    run = runs[0]
    for field in ("ExactFinalState", "ExactOnce", "TeardownComplete"):
        if run[field] != "true":
            raise ValueError(f"Invalid result: {field}")
    if run["JournalResultMismatches"] != "0" or run["FinalMismatches"] != "0":
        raise ValueError("Post-run validation failed")
    for path in directory.glob("performance_*.csv"):
        with path.open(newline="", encoding="utf-8") as stream:
            reader = csv.reader(stream)
            header = next(reader, None)
            if not header or any(len(row) != len(header) for row in reader):
                raise ValueError(f"Invalid schema widths: {path}")
    with (directory / "performance_latency.csv").open(newline="", encoding="utf-8") as stream:
        latencies = {row["Definition"]: row for row in csv.DictReader(stream)}
    expected_samples = selected_latency_count(int(run["Operations"]), int(run["Seed"]), int(run.get("LatencySampleStride", "1")))
    for row in latencies.values():
        if run["LatencySamplingEnabled"] == "true":
            count = int(row["SampleCount"])
            if count != expected_samples or (count and not (0 <= float(row["P50Ns"]) <= float(row["P95Ns"]) <= float(row["P99Ns"]) <= float(row["MaximumNs"]))):
                raise ValueError("Invalid latency samples/quantiles")
            if not count and any(row[k] for k in ("MeanNs", "P50Ns", "P95Ns", "P99Ns", "MaximumNs")):
                raise ValueError("No samples must mean unavailable latency")
        elif row["MeanNs"]:
            raise ValueError("Disabled latency sampling must not fabricate values")
    with (directory / "performance_windows.csv").open(newline="", encoding="utf-8") as stream:
        windows = list(csv.DictReader(stream))
    for window in windows:
        seconds = (int(window["IntervalEndNs"]) - int(window["IntervalStartNs"])) / 1e9
        if seconds <= 0:
            raise ValueError("Invalid window duration")
        for count, rate in (("SuccessfulMutations", "LambdaMutationsPerSecond"), ("ReplayApplications", "MuApplicationsPerSecond")):
            if abs(int(window[count]) / seconds - float(window[rate])) > max(1e-6, abs(float(window[rate])) * 1e-12):
                raise ValueError("Common-window rate mismatch")
        if window["SequenceLag"] and int(window["SourceSequence"]) - int(window["CandidateSequence"]) != int(window["SequenceLag"]):
            raise ValueError("Sequence lag mismatch")
        if window.get("CapturedSourceMutations"):
            expected=int(window["CapturedSourceMutations"])/seconds
            actual=float(window["SourceLambdaMutationsPerSecond"])
            if abs(expected-actual)>max(1e-6,abs(actual)*1e-12):
                raise ValueError("Captured source common-window rate mismatch")
    fields = ["ScheduledCount", "DispatchedCount", "CompletedCount"]
    if run.get("AdmissionTimestampsComplete", "true") == "true":
        fields.append("AdmittedCount")
    if windows and any(sum(int(w[field]) for w in windows) != int(run["Operations"]) for field in fields):
        raise ValueError("Window operation counts do not conserve trace")
    if run.get("PerformanceSchemaVersion")=="3":
        with (directory/"performance_observations.csv").open(newline="",encoding="utf-8") as stream:
            observations=list(csv.DictReader(stream))
        width=int(run["TelemetryWindowNs"])
        expected=[0]*len(windows)
        previous=-1
        for observation in observations:
            start,end=int(observation["StatusReadStartNs"]),int(observation["StatusReadEndNs"])
            if start<0 or end<start or end<previous or end//width>=len(windows):
                raise ValueError("Invalid observation read span/bucket")
            previous=end;expected[end//width]+=1
        cumulative_mutations=cumulative_replay=0
        for window,count in zip(windows,expected):
            cumulative_mutations+=int(window["SuccessfulMutations"])
            cumulative_replay+=int(window["ReplayApplications"])
            if int(window["ObservationCount"])!=count or window["StateCoverage"]!=("Observed" if count else "Missing"):
                raise ValueError("Observation coverage mismatch")
            if int(window["CumulativeSuccessfulMutations"])!=cumulative_mutations or int(window["CumulativeReplayApplications"])!=cumulative_replay:
                raise ValueError("Cumulative event count mismatch")
            if not count and any(window[k] for k in ("SequenceLag","SourceSequence","CandidateSequence")):
                raise ValueError("Missing observation fabricated a sequence state")
    return {"run": run, "latencies": latencies, "windows": windows}


def execute_plan(executable, root, cases, timeout=120):
    root = Path(root)
    if not cases:
        raise ValueError("Empty plan")
    root.mkdir(parents=True, exist_ok=False)
    (root / "plan.json").write_text(json.dumps(cases, indent=2), encoding="utf-8")
    manifest = []
    for position, case in enumerate(cases):
        name = f"{position + 1:03d}-{case['name']}"
        directory = root / name
        command = [str(Path(executable).resolve()), *case["arguments"], "--run-id", name,
                   "--execution-order", str(position + 1), "--output", str(directory.resolve())]
        entry = {"name": name, "command": command, "exit_status": None}
        manifest.append(entry)
        manifest_path = root / "execution_manifest.json"
        manifest_path.write_text(json.dumps(manifest, indent=2), encoding="utf-8")
        flags = subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0
        try:
            completed = subprocess.run(command, capture_output=True, text=True, shell=False, creationflags=flags, timeout=timeout)
            entry["exit_status"] = completed.returncode
            directory.mkdir(exist_ok=True)
            (directory / "stdout.txt").write_text(completed.stdout, encoding="utf-8")
            (directory / "stderr.txt").write_text(completed.stderr, encoding="utf-8")
            if completed.returncode:
                raise RuntimeError(f"Child failure {completed.returncode}: {name}: {completed.stderr}")
            data = read_result(directory)
            entry["achieved_ops_s"] = float(data["run"]["AchievedOpsPerSecond"])
            entry["validated"] = True
        except subprocess.TimeoutExpired as error:
            entry["exit_status"] = 124
            raise RuntimeError(f"Child timed out: {name}") from error
        finally:
            manifest_path.write_text(json.dumps(manifest, indent=2), encoding="utf-8")
        print(name, "PASS", round(entry["achieved_ops_s"], 1), "ops/s", flush=True)
    return manifest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--executable", required=True)
    parser.add_argument("--output", required=True)
    parser.add_argument("--plan", required=True)
    parser.add_argument("--timeout", type=float, default=120)
    args = parser.parse_args()
    try:
        execute_plan(args.executable, args.output, json.loads(Path(args.plan).read_text(encoding="utf-8-sig")), args.timeout)
    except (OSError, ValueError, RuntimeError) as error:
        print(error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
