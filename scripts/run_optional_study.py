"""Run a frozen list of cases serially and retain data, validation and provenance."""
import argparse
import ctypes
import hashlib
import json
import math
from pathlib import Path
import platform
import shutil
import subprocess
import time

from run_matched_followup import rows
from run_performance_cases import read_result


ROOT = Path(__file__).resolve().parents[1]

class WindowsMemoryCounters(ctypes.Structure):
    _fields_ = [("size", ctypes.c_ulong), ("faults", ctypes.c_ulong)] + [
        (name, ctypes.c_size_t) for name in ("peak_working_set", "working_set", "peak_paged", "paged",
                                            "peak_nonpaged", "nonpaged", "pagefile", "peak_pagefile")]


def monitored_run(command, stdout, budget):
    limit = budget.get("peak_working_set_bytes")
    if limit is None:
        return subprocess.run(command, cwd=ROOT, stdout=stdout, stderr=subprocess.STDOUT,
                              timeout=budget["job_timeout_seconds"]).returncode
    require(platform.system() == "Windows", "Live memory monitoring requires Windows")
    function = ctypes.WinDLL("psapi", use_last_error=True).GetProcessMemoryInfo
    function.argtypes = [ctypes.c_void_p, ctypes.POINTER(WindowsMemoryCounters), ctypes.c_ulong]
    function.restype = ctypes.c_int
    started = time.monotonic()
    with subprocess.Popen(command, cwd=ROOT, stdout=stdout, stderr=subprocess.STDOUT) as child:
        while child.poll() is None:
            data = WindowsMemoryCounters()
            data.size = ctypes.sizeof(data)
            if function(int(child._handle), ctypes.byref(data), data.size) and data.peak_working_set > limit:
                child.kill()
                child.wait()
                raise ValueError("live peak working-set guard")
            if time.monotonic() - started >= budget["job_timeout_seconds"]:
                child.kill()
                child.wait()
                raise subprocess.TimeoutExpired(command, budget["job_timeout_seconds"])
            time.sleep(.05)
        return child.returncode


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def dump(path, data):
    with path.open("x", encoding="utf-8", newline="\n") as stream:
        stream.write(json.dumps(data, indent=2) + "\n")


def git(*args):
    return subprocess.check_output(["git", *args], cwd=ROOT, text=True).strip()


def arguments(case):
    return [part for key, value in case["options"].items() for part in ("--" + key, str(value))]


def timed(path, case):
    result = read_result(path)
    run = result["run"]
    ops = rows(path / "performance_operations.csv")
    options = case["options"]
    rate = int(options["rate"])
    count = case["operations"]
    burst = options.get("burst-arrivals") == "true"
    schedule = [(i // 8 * 8 if burst else i) * 10**9 // rate for i in range(count)]
    require(run["RunId"] == case["id"] and int(run["Seed"]) == case["seed"]
            and int(run["InitialEntries"]) == int(options["initial-size"])
            and int(run["Clients"]) == int(options.get("clients", 1))
            and run["ActualInitialFamily"] == case["initial"]
            and run["ControlMode"] == case["control"]
            and run["Backend"] == case["backend"]
            and run["TraceGenerator"] == case["generator"]
            and run["ArrivalMode"] == "ScheduledOpenLoop"
            and float(run["OfferedOpsPerSecond"]) == rate
            and int(run["Operations"]) == count, "Configuration differs from frozen case")
    require([int(op["OperationId"]) for op in ops] == list(range(1, count + 1))
            and [int(op["ScheduledNs"]) for op in ops] == schedule
            and all(op["Executions"] == "1" for op in ops), "Trace arrivals or executions differ")
    if options.get("scalability") == "true":
        workers = int(options["clients"])
        require(all(int(op["Client"]) == i % workers for i, op in enumerate(ops)), "Worker mapping differs")
    migrations = rows(path / "performance_migrations.csv")
    transitions = rows(path / "followup_transitions.csv")
    require(len(transitions) == len(migrations), "Migration and transition ledgers differ")
    require(not run["ExpectedActiveMutationSequence"] or
            run["ExpectedActiveMutationSequence"] == run["FinalActiveMutationSequence"],
            "Foreground mutation sequence differs")
    sequences = [int(op["LogicalMutationSequence"]) for op in ops if op["LogicalMutationSequence"]]
    scalability = options.get("scalability") == "true"
    if run["ExpectedActiveMutationSequence"]:
        first = int(run["InitialEntries"]) + 1
        require((sorted(sequences) if scalability else sequences) ==
                list(range(first, int(run["ExpectedActiveMutationSequence"]) + 1)),
                "Mutation sequences are discontinuous")
    for migration, transition in zip(migrations, transitions):
        require(migration["State"] == transition["State"] and migration["State"] in ("Completed", "Cancelled"),
                "Unexpected migration outcome")
        require(transition["RemainingLogEntries"] == "0" and transition["RemainingPreservedEntries"] == "0"
                and transition["RetiredGenerationPresent"] == "false", "Terminal migration retained temporary state")
        if migration["State"] == "Completed":
            require(migration["CandidateSequence"] == migration["CutoverSequence"] == migration["SourceSequence"]
                    and migration["FinalSequenceLag"] == "0"
                    and migration["ReplayedMutations"] == migration["CapturedMutations"]
                    and transition["CutoverCommitted"] == "true" and transition["OldIndexReclaimed"] == "true",
                    "Publication occurred without parity or reclamation")
        else:
            require(transition["CutoverCommitted"] == "false", "A cancelled migration published")
    if options.get("control", "manual") == "manual":
        blocked = False
        if options.get("event-memory-table"):
            forecast, = rows(path / "controlled_memory_admission.csv")
            require(forecast["Outcome"] in ("admit", "hold", "defer: retained migration memory", "reject: forecast exceeds budget"),
                    "Unknown controlled memory admission outcome")
            blocked = forecast["Outcome"] != "admit"
        require(len(migrations) == (1 if options["backend"] == "online" and not blocked else 0), "Manual trigger count differs")
        if migrations:
            require(migrations[0]["SourceFamily"] == case["initial"]
                    and migrations[0]["MigrationTargetFamily"] == case["target"], "Wrong migration edge")
    decisions = rows(path / "performance_controller.csv")
    if options.get("backend-comparison") == "true":
        proof, = rows(path / "backend_comparison.csv")
        expected_family = case["initial"]
        if migrations:
            expected_family = (migrations[-1]["MigrationTargetFamily"] if migrations[-1]["State"] == "Completed"
                               else migrations[-1]["SourceFamily"])
        require(proof["CheckedReplies"] == options["checked-replies"] and proof["ReplyMismatches"] == "0"
                and proof["FinalActiveFamily"] == expected_family
                and (scalability or run["SequentialOracleEqualDiagnostic"] == "true"),
                "Backend comparison oracle or authority differs")
        require(all(op["OperationKind"] in ("point", "range", "insert", "overwrite", "delete", "missing_delete")
                    for op in ops), "Invalid operation classification")
        if migrations and options.get("control", "manual") == "manual":
            require(run["ManualStartOperationId"] == str(options["start-id"])
                    and (scalability or int(migrations[0]["SnapshotSequence"]) ==
                         int(run["InitialEntries"]) + sum(bool(op["LogicalMutationSequence"])
                                                            for op in ops[:int(options["start-id"]) - 1])),
                    "Explicit migration did not start at the matched trace boundary")
    reversal = next((row for row in decisions if row["Action"] == "2"
                     or "disabled by ablation" in row["Reason"]), None)
    explicit = [item for item in transitions if item["State"] == "Cancelled"
                and item["Reason"] == "explicit cancellation"]
    if options.get("control") == "no-cancel":
        require(not explicit and all(row["Action"] != "2" for row in decisions),
                "Suppressed arm attempted cancellation")
    deadline = count * 10**9 // rate
    dispatch_p99 = float(result["latencies"]["SchedulerLateness"]["P99Ns"])
    first_transition = transitions[0] if transitions else {}
    return {
        "fingerprint": run["TraceFingerprint"],
        "dispatch_p99_ns": dispatch_p99,
        "scheduler_eligible": dispatch_p99 <= case["scheduler_p99_limit_ns"],
        "scheduled_window_ops_s": sum(int(op["CompletionNs"]) < deadline for op in ops) * 1e9 / deadline,
        "drain_ops_s": float(run["AchievedOpsPerSecond"]),
        "reversal": reversal,
        "explicit_cancellations": len(explicit),
        "first_cancelled": first_transition.get("Reason") == "explicit cancellation",
        "first_published": first_transition.get("CutoverCommitted") == "true",
        "first_terminal": first_transition.get("State"),
        "transitions": len(transitions),
        "first_edge": [first_transition.get(key) for key in ("TransitionSource", "TransitionTarget")],
        "peak_working_set_bytes": int(run["PeakWorkingSetBytes"]) if run["PeakWorkingSetBytes"] else 0,
    }


def checked(path, case):
    run, = rows(path / "run_summary.csv")
    for field in ("ExactReferenceEqual", "ExactOnceTraceExecution", "OperationChecksEnabled", "TeardownComplete"):
        require(run[field] == "true", f"Checked correctness failed: {field}")
    for field in ("LogicalMismatchCount", "OperationResultMismatchCount", "MigrationFailedCount"):
        require(run[field] == "0", f"Checked correctness failed: {field}")
    require(run["ActiveMutationSequence"] == run["ExpectedMutationSequence"]
            and run["ParityViolationDetected"] == "false" and run["HooksEnabled"] == "false"
            and int(run["Seed"]) == case["seed"] and run["TraceGenerator"] == case["generator"]
            and int(run["InitialEntries"]) == int(case["options"]["initial-size"])
            and run["PhaseOperationCounts"] == case["options"]["phases"].replace(",", ";")
            and run["WorkloadReversalCancellationEnabled"] == case["options"]["reversal-cancellation"]
            and run["Configuration"] == "OnlineAdaptiveCore", "Checked configuration or correctness differs")
    return {"fingerprint": run["TraceFingerprint"],
            "transitions": int(run["MigrationCount"]),
            "explicit_cancellations": int(run["AcceptedControllerCancellations"])}


def execute(spec, manifest, build, output):
    cases = spec["cases"]
    budget = spec["budget"]
    require(len(cases) == spec["expected_jobs"] and len({c["id"] for c in cases}) == len(cases)
            and all(c["id"].replace("-", "").isalnum() for c in cases), "Invalid job manifest")
    require(budget["wall_seconds"] <= 3600 and budget["raw_bytes"] <= 2**31
            and 0 < budget["job_timeout_seconds"] < budget["wall_seconds"], "Invalid resource limits")
    require(git("rev-parse", "HEAD") == spec["source_commit"], "Base source commit differs")
    frozen = spec.get("source_files", {})
    changed = set(git("diff", "--name-only", "HEAD").splitlines())
    require(changed <= frozen.keys() and all(digest(ROOT / name) == digest_value
                                            for name, digest_value in frozen.items()),
            "Tracked benchmark checkout differs from frozen source")
    require(all(digest(ROOT / name) == digest_value for name, digest_value in spec.get("input_files", {}).items()),
            "Frozen experimental input differs")
    output.mkdir(parents=True, exist_ok=False)
    require(shutil.disk_usage(output).free > budget["raw_bytes"], "Insufficient disk space")
    cache = build / "CMakeCache.txt"
    cache_text = cache.read_text(encoding="utf-8")
    require("CMAKE_BUILD_TYPE:STRING=Release" in cache_text and
            f"ADAPTIVECORE_ENABLE_OFFICIAL_PGM:BOOL={spec['official_pgm']}" in cache_text, "Wrong build")
    suffix = ".exe" if platform.system() == "Windows" else ""
    binaries = {tier: build / (name + suffix) for tier, name in
                (("timed", "AdaptiveCorePerformanceExperiment"), ("checked", "AdaptiveCoreMatchedExperiment"))
                if any(c["tier"] == tier for c in cases)}
    if frozen:
        binaries = {tier: build / ("AdaptiveCoreResearchPilot" + suffix) for tier in binaries}
        require(all(digest(path) == spec["executable_sha256"] for path in binaries.values()),
                "Benchmark binary differs from frozen preflight binary")
    shutil.copyfile(manifest, output / "manifest.json")
    shutil.copyfile(cache, output / "build_cache.txt")
    dump(output / "launch.json", {
        "source_commit": spec["source_commit"], "manifest_sha256": digest(manifest),
        "build_cache_sha256": digest(cache), "executables": {tier: {"path": str(path), "sha256": digest(path)}
                                                            for tier, path in binaries.items()},
        "runner_sha256": digest(Path(__file__)), "platform": platform.platform(), "python": platform.python_version(),
    })
    work = output / "jobs"
    work.mkdir()
    started, raw = time.monotonic(), 0
    exit_code = 0
    fingerprints = {}
    with (output / "ledger.jsonl").open("x", encoding="utf-8") as ledger:
        for order, case in enumerate(cases, 1):
            elapsed = time.monotonic() - started
            if (elapsed + budget["job_timeout_seconds"] > budget["wall_seconds"]
                    or raw + budget.get("max_job_bytes", 0) >= budget["raw_bytes"]):
                exit_code = 2
                break
            path = work / case["id"]
            command = [str(binaries[case["tier"]]), *arguments(case), "--run-id", case["id"],
                       "--execution-order", str(order), "--source-label", spec["source_commit"], "--output", str(path)]
            receipt = {"case": case, "order": order, "command": command}
            before = time.monotonic()
            try:
                with (work / (case["id"] + ".log")).open("x", encoding="utf-8") as log:
                    receipt["exit"] = monitored_run(command, log, budget)
                require(not receipt["exit"], "Child process returned failure")
                data = (checked if case["tier"] == "checked" and not frozen else timed)(path, case)
                require(data.get("peak_working_set_bytes", 0) <= budget.get("peak_working_set_bytes", math.inf),
                        "recorded peak working-set guard")
                key = (case["cell"], case["seed"])
                require(fingerprints.setdefault(key, data["fingerprint"]) == data["fingerprint"],
                        "Workload fingerprints differ across paired arms or tiers")
                expected = case.get("expected_fingerprint")
                require(expected is None or data["fingerprint"] == expected, "Frozen workload fingerprint differs")
                receipt.update(data)
            except subprocess.TimeoutExpired:
                receipt.update(exit=124, error="watchdog")
            except (ValueError, OSError, KeyError, StopIteration) as error:
                receipt["error"] = str(error)
            job_bytes = sum(p.stat().st_size for p in path.rglob("*") if p.is_file())
            job_bytes += (work / (case["id"] + ".log")).stat().st_size
            raw += job_bytes
            if job_bytes > budget.get("max_job_bytes", budget["raw_bytes"]):
                receipt["error"] = "per-job output budget"
                exit_code = 2
            receipt.update(wall_seconds=time.monotonic() - before, cumulative_job_bytes=raw)
            ledger.write(json.dumps(receipt) + "\n")
            ledger.flush()
            print(case["id"], receipt.get("error", receipt.get("first_terminal", "checked")),
                  receipt.get("first_cancelled", ""), flush=True)
            if exit_code == 2:
                order += 1
                break
            if "error" in receipt and spec["scope"] != "preflight":
                exit_code = 1
                break
        else:
            order += 1
    dump(output / "execution.json", {"planned": len(cases), "unattempted": [c["id"] for c in cases[order - 1:]]
         if exit_code == 2 else [c["id"] for c in cases[order:]], "wall_seconds": time.monotonic() - started,
         "job_bytes": raw, "guard_or_failure": exit_code})
    with (output / "SHA256SUMS.txt").open("x", encoding="utf-8") as sums:
        for path in sorted(output.rglob("*")):
            if path.is_file() and path != output / "SHA256SUMS.txt":
                sums.write(f"{digest(path)}  {path.relative_to(output).as_posix()}\n")
    return exit_code


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("manifest", "build", "output"):
        parser.add_argument(arg, type=Path)
    args = parser.parse_args()
    return execute(json.loads(args.manifest.read_text(encoding="utf-8")), args.manifest,
                   args.build.resolve(), args.output.resolve())


if __name__ == "__main__":
    raise SystemExit(main())
