"""Execute an explicit, bounded research pilot plan serially in fresh processes."""
import argparse
import csv
import json
import math
from pathlib import Path
import subprocess
import sys
import time

sys.dont_write_bytecode = True
from run_performance_cases import read_result

WORKLOAD = {"initial-size": 1024, "operations": 8000, "clients": 1, "rate": 10000,
            "reads-bps": 2000, "ranges-bps": 0, "inserts-bps": 1000, "overwrites-bps": 6000,
            "deletes-bps": 1000, "failed-deletes-bps": 0, "hit-bps": 9500, "selectivity-bps": 100,
            "value-bytes": 32, "seed": 2026, "reuse-deleted": True,
            "prefix-operations": 0, "prefix-reads-bps": 2000, "prefix-ranges-bps": 0,
            "prefix-inserts-bps": 1000, "prefix-overwrites-bps": 6000, "prefix-deletes-bps": 1000,
            "prefix-failed-deletes-bps": 0}
EXECUTION = {"backend": "online", "initial": "bplus", "profile": "convergence", "sample-stride": 32,
             "arrival": "scheduled", "start-id": 65, "window-ms": 1, "spin-us": 0,
             "maximum-pending": 4096, "deadline-ms": 30000, "settle-ms": 5000,
             "repetition": 1}


def one_csv(path):
    with Path(path).open(newline="", encoding="utf-8") as stream:
        reader = csv.reader(stream)
        header = next(reader)
        rows = list(reader)
    if len(rows) != 1 or len(rows[0]) != len(header):
        raise ValueError(f"Invalid one-row metadata: {path}")
    return dict(zip(header, rows[0]))


def expanded_case(case, defaults):
    workload = {**WORKLOAD, **defaults.get("workload", {}), **case.get("workload", {})}
    execution = {**EXECUTION, **defaults.get("execution", {}), **case.get("execution", {})}
    if set(workload) != set(WORKLOAD) or set(execution) - (set(EXECUTION) | {"reversal", "cancel", "pressure-validation"}):
        raise ValueError("Unknown workload/execution configuration key")
    return workload, execution


def verify(directory, workload):
    directory = Path(directory)
    metadata = one_csv(directory / "research_workload.csv")
    fields = {"initial-size": "InitialPopulation", "operations": "TotalOperations", "clients": "Clients",
              "rate": "OfferedOpsPerSecond", "reads-bps": "PointReadBps", "ranges-bps": "RangeBps",
              "inserts-bps": "NewInsertBps", "overwrites-bps": "OverwriteBps", "deletes-bps": "SuccessfulDeleteBps",
              "failed-deletes-bps": "FailedDeleteBps", "hit-bps": "RequestedPointHitBps",
              "selectivity-bps": "RangeSelectivityBps", "value-bytes": "ValueBytes", "seed": "Seed"}
    expected = dict(workload)
    for key in ("reads-bps", "ranges-bps", "inserts-bps", "overwrites-bps", "deletes-bps", "failed-deletes-bps"):
        expected[key] = (workload["prefix-operations"] * workload["prefix-" + key] + (workload["operations"] - workload["prefix-operations"]) * workload[key]) / workload["operations"]
    if any(not math.isclose(float(metadata[field]), expected[key], rel_tol=1e-12, abs_tol=1e-12) for key, field in fields.items()):
        raise ValueError("Requested workload metadata did not persist exactly")
    if metadata["ReuseDeletedKeys"] != str(workload["reuse-deleted"]).lower():
        raise ValueError("Reuse metadata mismatch")
    with (directory / "research_phases.csv").open(newline="") as stream:
        phases = list(csv.DictReader(stream))
    mixes = []
    if workload["prefix-operations"]:
        mixes.append((1, 1, workload["prefix-operations"], "prefix-"))
    mixes.append((len(mixes)+1, workload["prefix-operations"]+1, workload["operations"], ""))
    phase_fields = ("PointReadBps", "RangeBps", "NewInsertBps", "OverwriteBps", "SuccessfulDeleteBps", "FailedDeleteBps")
    mix_keys = ("reads-bps", "ranges-bps", "inserts-bps", "overwrites-bps", "deletes-bps", "failed-deletes-bps")
    if len(phases) != len(mixes):
        raise ValueError("Phase count mismatch")
    for phase, (number, first, last, prefix) in zip(phases, mixes):
        if [int(phase[k]) for k in ("Phase", "FirstOperationId", "LastOperationId")] != [number, first, last] or any(int(phase[field]) != workload[prefix + key] for field, key in zip(phase_fields, mix_keys)):
            raise ValueError("Phase composition did not persist exactly")
    if (directory / "reversal.csv").exists():
        reversal = one_csv(directory / "reversal.csv")
        for field in ("ExactFinalState", "CleanupComplete", "RestartSucceeded", "TeardownComplete", "OriginalAuthoritativeAtDecision"):
            if reversal[field] != "true":
                raise ValueError(f"Reversal validation failed: {field}")
        return {"metadata": metadata, "reversal": reversal}
    result = read_result(directory)
    run = result["run"]
    if run["TraceFingerprint"] != metadata["TraceFingerprint"]:
        raise ValueError("Trace identity mismatch")
    for field in ("NewKeyInserts", "Overwrites", "SuccessfulDeletes", "FailedDeletes"):
        if run[field] != metadata[field]:
            raise ValueError("Actual mutation mix differs from prepared trace")
    return {"metadata": metadata, **result}


def execute_plan(executable, root, plan, source_label, timeout=60, *, order_offset=0):
    if plan.get("schema_version") != 1 or plan.get("purpose") not in ("pilot", "calibration"):
        raise ValueError("Only explicitly labelled pilot/calibration plans may execute")
    cases = plan["cases"]
    if not 0 < len(cases) <= 64:
        raise ValueError("A pilot plan must contain 1..64 cases")
    root = Path(root)
    root.mkdir(parents=True, exist_ok=False)
    (root / "plan.json").write_text(json.dumps(plan, indent=2))
    manifest = []
    for position, case in enumerate(cases):
        workload, execution = expanded_case(case, plan.get("defaults", {}))
        name = f"{position + 1:03d}-{case['name']}"
        if Path(name).name != name or any(c in name for c in '<>:"/\\|?*'):
            raise ValueError("Pilot names must be safe directory names")
        directory = root / name
        command = [str(Path(executable).resolve())]
        for key, value in {**workload, **execution}.items():
            command.extend([f"--{key}", str(value).lower() if isinstance(value, bool) else str(value)])
        command.extend(["--run-id", name, "--source-label", source_label, "--execution-order",
                        str(order_offset + position + 1), "--output", str(directory.resolve())])
        entry = {"name": name, "command": command, "workload": workload, "execution": execution, "exit_status": None}
        manifest.append(entry)
        manifest_path = root / "execution_manifest.json"
        manifest_path.write_text(json.dumps(manifest, indent=2))
        try:
            child_started = time.perf_counter()
            child = subprocess.run(command, shell=False, capture_output=True, text=True, timeout=timeout,
                                   creationflags=subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0)
            entry["child_wall_seconds"] = time.perf_counter()-child_started
            entry["exit_status"] = child.returncode
            directory.mkdir(exist_ok=True)
            (directory / "stdout.txt").write_text(child.stdout)
            (directory / "stderr.txt").write_text(child.stderr)
            if child.returncode:
                raise RuntimeError(f"Pilot failed: {name}: {child.stderr}")
            result = verify(directory, workload)
            entry["validated"] = True
            entry["fingerprint"] = result["metadata"]["TraceFingerprint"]
            if "run" in result:
                entry["achieved_ops_s"] = float(result["run"]["AchievedOpsPerSecond"])
            print(name, "PASS", entry.get("achieved_ops_s", "mechanism-only"), flush=True)
        except subprocess.TimeoutExpired as error:
            entry["child_wall_seconds"] = time.perf_counter()-child_started
            entry["exit_status"] = 124
            raise RuntimeError(f"Pilot timed out: {name}") from error
        finally:
            manifest_path.write_text(json.dumps(manifest, indent=2))
    return manifest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--executable", required=True)
    parser.add_argument("--plan", required=True)
    parser.add_argument("--output", required=True)
    parser.add_argument("--source-label", required=True)
    parser.add_argument("--timeout", type=float, default=60)
    args = parser.parse_args()
    execute_plan(args.executable, args.output, json.loads(Path(args.plan).read_text()), args.source_label, args.timeout)


if __name__ == "__main__":
    main()
