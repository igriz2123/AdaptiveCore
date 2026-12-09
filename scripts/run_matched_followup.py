"""Plan or execute the matched follow-up in fresh, serial child processes."""
import argparse
import csv
import hashlib
import json
import math
import platform
from pathlib import Path
import shutil
import subprocess
import sys
import time

sys.dont_write_bytecode = True
from run_performance_cases import read_result


BASELINES = {
    "fixed-bplus": ("bplus", "manual"),
    "fixed-pgm": ("pgm", "manual"),
    "historical": ("historical", "manual"),
    "online-enabled": ("online", "controller"),
    "online-disabled": ("online", "no-cancel"),
}
CONTROL = {"control-online": "online", "control-forced": "forced"}
ROOT = Path(__file__).resolve().parents[1]


def validate_manifest(spec):
    workload = spec["workload"]
    phases = workload["phase_lengths"]
    controller = spec["controller"]
    seeds = spec["seeds"]
    preflight = spec["preflight_seeds"]
    if (spec["version"] != 1 or spec["baselines"] != {k: list(v) for k, v in BASELINES.items()}
            or spec["same_trigger"]["arms"] != CONTROL or spec["build"]["official_pgm"] is not False
            or (workload["generator"], workload["clients"], workload["initial_family"]) !=
               ("PointUpdatePointV1", 1, "bplus")
            or len(phases) != 3 or min(phases) < 1 or workload["initial_entries"] < 1
            or type(workload["offered_ops_per_second"]) is not int
            or workload["offered_ops_per_second"] <= 0 or workload["window_ms"] < 1
            or not 0 <= workload["spin_us"] <= 1000
            or controller != {"window_operations": 64, "persistence_windows": 2, "cooldown_windows": 2}
            or not 0 < spec["same_trigger"]["start_after"] < sum(phases)
            or spec["same_trigger"]["target"] != "pgm"
            or len(seeds) != spec["repetitions"] or len(set(seeds + preflight)) != len(seeds + preflight)
            or not seeds or not preflight or min(seeds + preflight) < 0 or max(seeds + preflight) > 2**32 - 1
            or spec["expected_runs"] != {"performance": len(seeds) * 5, "checked": len(seeds) * 5,
                                          "same_trigger": len(seeds) * 2, "total": len(seeds) * 12}
            or any(not spec[name] for name in ("measurement", "validity", "analysis", "budget"))):
        raise ValueError("Invalid follow-up manifest")


def make_plan(spec, preflight):
    validate_manifest(spec)
    workload = spec["workload"]
    controller = spec["controller"]
    window, persistence, cooldown = (str(controller[k]) for k in
                                     ("window_operations", "persistence_windows", "cooldown_windows"))
    common = ["--initial", workload["initial_family"], "--initial-size", str(workload["initial_entries"]),
              "--phases", ",".join(map(str, workload["phase_lengths"])), "--clients", str(workload["clients"])]
    plan = []
    for repetition, seed in enumerate(spec["preflight_seeds" if preflight else "seeds"], 1):
        for tier, arms in (("performance", BASELINES), ("checked", BASELINES), ("same_trigger", CONTROL)):
            cases = list(arms)
            offset = (repetition - 1) % len(cases)
            cases = cases[offset:] + cases[:offset]
            for arm in cases:
                args = [*common, "--seed", str(seed), "--repetition", str(repetition)]
                if tier == "performance":
                    backend, control = BASELINES[arm]
                    args += ["--backend", backend, "--control", control, "--arrival", "scheduled",
                             "--rate", str(workload["offered_ops_per_second"]), "--window-ms", str(workload["window_ms"]),
                             "--spin-us", str(workload["spin_us"]), "--controller-window", window,
                             "--persistence", persistence, "--cooldown", cooldown,
                             "--latency", "true", "--sample-stride", "1", "--operation-csv", "true",
                             "--resources", "true", "--telemetry", "true", "--followup-transitions", "true"]
                else:
                    args += ["--tier", "checked", "--window", window, "--persistence", persistence,
                             "--cooldown", cooldown]
                    if tier == "checked":
                        backend, control = BASELINES[arm]
                        args += ["--mode", "workload", "--configuration", backend,
                                 "--reversal-cancellation", str(control != "no-cancel").lower()]
                    else:
                        args += ["--mode", "controlled", "--configuration", CONTROL[arm],
                                 "--start-after", str(spec["same_trigger"]["start_after"])]
                plan.append({"id": f"{seed}-{tier}-{arm}", "seed": seed, "tier": tier, "arm": arm,
                             "args": args, "order": len(plan) + 1})
    return plan


def rows(path):
    with path.open(newline="", encoding="utf-8") as stream:
        header = next(csv.reader(stream))
        if len(header) != len(set(header)):
            raise ValueError(f"Duplicate CSV headers in {path.name}")
        stream.seek(0)
        result = list(csv.DictReader(stream))
    if any(None in row or None in row.values() for row in result):
        raise ValueError(f"Wrong CSV row width in {path.name}")
    return result


def check_performance(path, spec, case):
    result = read_result(path)
    run = result["run"]
    ops = rows(path / "performance_operations.csv")
    windows = result["windows"]
    workload = spec["workload"]
    phase_lengths = workload["phase_lengths"]
    rate = workload["offered_ops_per_second"]
    expected_arrivals = [index * 10**9 // rate for index in range(sum(phase_lengths))]
    if ([int(r["OperationId"]) for r in ops] != list(range(1, len(expected_arrivals) + 1))
            or [int(r["ScheduledNs"]) for r in ops] != expected_arrivals
            or int(run["Seed"]) != case["seed"] or run["TraceGenerator"] != workload["generator"]
            or int(run["InitialEntries"]) != workload["initial_entries"]
            or int(run["ControllerWindow"]) != spec["controller"]["window_operations"]
            or int(run["PersistenceWindows"]) != spec["controller"]["persistence_windows"]
            or int(run["CooldownWindows"]) != spec["controller"]["cooldown_windows"]
            or int(run["TelemetryWindowNs"]) != workload["window_ms"] * 10**6
            or int(run["Clients"]) != workload["clients"]
            or float(run["OfferedOpsPerSecond"]) != rate
            or any(row["Executions"] != "1" for row in ops)
            or not windows or int(windows[0]["IntervalStartNs"]) != 0):
        raise ValueError("Trace, arrivals or measurement origin differ from the manifest")
    control = {"online-enabled": "ControllerCancellationEnabled",
               "online-disabled": "ControllerReversalCancellationDisabled",
               "historical": "HistoricalInternalPolicy"}.get(case["arm"], "NotApplicable")
    if run["ControlMode"] != control:
        raise ValueError("Wrong controller mode")
    expected_backend = {"fixed-bplus": "FixedBPlusTree", "fixed-pgm": "FixedPGM",
                        "historical": "HistoricalAdaptiveIndex"}.get(case["arm"], "OnlineAdaptiveIndex")
    expected_initial = "PGM" if case["arm"] == "fixed-pgm" else "BPlusTree"
    if run["Backend"] != expected_backend or run["ActualInitialFamily"] != expected_initial:
        raise ValueError("Wrong baseline or starting index family")
    transitions = rows(path / "followup_transitions.csv")
    decisions = rows(path / "performance_controller.csv")
    migrations = rows(path / "performance_migrations.csv")
    if case["arm"].startswith("online-") and len(transitions) != len(migrations):
        raise ValueError("Online transition records disagree")
    if case["arm"].startswith("fixed-") and transitions:
        raise ValueError("Fixed index emitted a transition")
    for event in transitions:
        if event["State"] == "Cancelled" and (
                event["CutoverCommitted"] != "false" or event["RetiredGenerationPresent"] != "false"
                or int(event["RemainingLogEntries"]) or int(event["RemainingPreservedEntries"])):
            raise ValueError("Cancelled migration left published or retained state")
    reversal = next((event for event in decisions if event["Action"] == "2"), None)
    suppressed = next((event for event in decisions if "disabled by ablation" in event["Reason"]), None)
    if case["arm"] == "online-disabled" and reversal is not None:
        raise ValueError("Disabled controller issued cancellation")
    start = next((event for event in decisions if event["Action"] == "1"), None)
    first = transitions[0] if transitions else {}
    evidence = reversal or suppressed or {}
    deadline = len(expected_arrivals) * 10**9 // rate
    completed = sum(int(op["CompletionNs"]) < deadline for op in ops)
    phases = []
    begin = 0
    for length in phase_lengths:
        cohort = ops[begin:begin + length]
        summary = {"first_id": begin + 1, "last_id": begin + length, "samples": length}
        for metric in ("ServiceLatencyNs", "ResponseLatencyNs"):
            ordered = sorted(int(row[metric]) for row in cohort)
            summary[metric] = {f"p{percent}": ordered[math.ceil(percent * length / 100) - 1]
                               for percent in (50, 95, 99)}
        phases.append(summary)
        begin += length
    return {"fingerprint": run["TraceFingerprint"], "schedule": expected_arrivals[-1],
            "common_window_end_ns": deadline, "common_window_completions": completed,
            "common_window_achieved_ops_s": completed * 1e9 / deadline,
            "outstanding_at_deadline": len(ops) - completed,
            "phase_latency_ns": phases,
            "scheduler_lateness_p99_ns": float(result["latencies"]["SchedulerLateness"]["P99Ns"]),
            "scheduler_coverage_valid": float(result["latencies"]["SchedulerLateness"]["P99Ns"]) <=
                spec["validity"]["scheduler_p99_limit_ns"],
            "start_observation": start["ObservationNumber"] if start else None,
            "reversal_observation": evidence.get("ObservationNumber"), "reversal_state": evidence.get("ObservedMigrationState"),
            "reversal_unpublished": evidence.get("ObservedCutoverCommitted") == "false",
            "controller_cancel": reversal is not None, "suppressed": suppressed is not None,
            "first_terminal": first.get("State"), "first_reason": first.get("Reason"),
            "first_published": first.get("CutoverCommitted") == "true",
            "transition_count": len(transitions), "process_peak_working_set_bytes": run["PeakWorkingSetBytes"]}


def check_checked(path, spec, case):
    run, = rows(path / "run_summary.csv")
    expected_configuration = {"fixed-bplus": "FixedBPlusTree", "fixed-pgm": "FixedPGM",
                              "historical": "HistoricalAdaptiveIndex", "control-forced":
                              "ForcedSynchronousRebuild"}.get(case["arm"], "OnlineAdaptiveCore")
    if run["Configuration"] != expected_configuration:
        raise ValueError("Wrong checked baseline")
    for field in ("ExactReferenceEqual", "ExactOnceTraceExecution", "OperationChecksEnabled", "TeardownComplete"):
        if run[field] != "true":
            raise ValueError(f"Checked correctness failed: {field}")
    for field in ("LogicalMismatchCount", "OperationResultMismatchCount", "MigrationFailedCount"):
        if run[field] != "0":
            raise ValueError(f"Checked correctness failed: {field}")
    if run["ParityViolationDetected"] != "false" or run["HooksEnabled"] != "false":
        raise ValueError("Checked parity or hook-free contract failed")
    if (int(run["Seed"]) != case["seed"] or run["TraceGenerator"] != spec["workload"]["generator"]
            or int(run["InitialEntries"]) != spec["workload"]["initial_entries"]
            or run["PhaseOperationCounts"] != ";".join(map(str, spec["workload"]["phase_lengths"]))
            or run["ActiveMutationSequence"] != run["ExpectedMutationSequence"]):
        raise ValueError("Checked trace or mutation sequence differs")
    if case["arm"] in ("online-enabled", "online-disabled"):
        expected = "true" if case["arm"] == "online-enabled" else "false"
        if (run["WorkloadReversalCancellationEnabled"] != expected
                or (expected == "false" and run["AcceptedControllerCancellations"] != "0")):
            raise ValueError("Wrong checked controller mode")
    if case["tier"] == "same_trigger":
        transition, = rows(path / "migration_events.csv")
        if (run["ForcedTriggerApplied"] != "true" or transition["State"] != "Completed"
                or int(transition["StartOperationId"]) != spec["same_trigger"]["start_after"]
                or transition["TargetFamily"] != "PGM"):
            raise ValueError("Supplementary control missed the prescribed trigger")
    return {"fingerprint": run["TraceFingerprint"], "checked_mismatches": 0,
            "checked_migrations": int(run["MigrationCount"]), "checked_cancellations": int(run["MigrationCancelledCount"])}


def execute(spec, plan, manifest, build, output, preflight):
    output.mkdir(parents=True, exist_ok=False)
    binaries = {"performance": "AdaptiveCorePerformanceExperiment", "checked": "AdaptiveCoreMatchedExperiment",
                "same_trigger": "AdaptiveCoreMatchedExperiment"}
    executables = {tier: (build / (name + (".exe" if sys.platform == "win32" else ""))).resolve()
                   for tier, name in binaries.items()}
    head = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    status = subprocess.check_output(["git", "--no-optional-locks", "status", "--porcelain"], cwd=ROOT, text=True)
    tracked_dirty = any(not line.startswith("?? ") for line in status.splitlines())
    if tracked_dirty and not preflight:
        raise ValueError("Full evaluation requires a clean tracked source tree")
    if not preflight:
        tracked_manifest = subprocess.check_output(
            ["git", "show", f"{head}:configs/matched_five_baseline_followup.json"], cwd=ROOT)
        if json.loads(tracked_manifest) != spec:
            raise ValueError("Full evaluation requires the manifest from the checked-out commit")
    cache = (build / "CMakeCache.txt").read_text(encoding="utf-8")
    if "ADAPTIVECORE_ENABLE_OFFICIAL_PGM:BOOL=OFF" not in cache or "CMAKE_BUILD_TYPE:STRING=Release" not in cache:
        raise ValueError("Expected a Release build with official PGM disabled")
    shutil.copyfile(manifest, output / "manifest.json")
    shutil.copyfile(build / "CMakeCache.txt", output / "build_cache.txt")
    dump(output / "launch.json", {"scope": "preflight" if preflight else "full", "head": head,
                                 "tracked_dirty": tracked_dirty, "host": platform.platform(),
                                 "cpu": platform.processor(), "python": platform.python_version(),
                                 "manifest_sha256": hashlib.sha256(manifest.read_bytes()).hexdigest(),
                                 "executables": {tier: {"path": str(exe), "sha256": hashlib.sha256(exe.read_bytes()).hexdigest()}
                                                 for tier, exe in executables.items()}})
    ledger = []
    fingerprints = {}
    for case in plan:
        path = output / case["id"]
        executable = executables[case["tier"]]
        label = head + ("-working-tree" if tracked_dirty else "")
        command = [str(executable), *case["args"], "--run-id", case["id"], "--source-label", label,
                   "--execution-order", str(case["order"]), "--output", str(path.resolve())]
        entry = {**case, "command": command, "valid": False}
        started = time.monotonic()
        try:
            child = subprocess.run(command, capture_output=True, text=True,
                                   timeout=spec["budget"]["child_timeout_seconds"])
            path.mkdir(exist_ok=True)
            (path / "stdout.txt").write_text(child.stdout, encoding="utf-8")
            (path / "stderr.txt").write_text(child.stderr, encoding="utf-8")
            entry["exit_status"] = child.returncode
            if child.returncode:
                raise ValueError(f"Child exited {child.returncode}")
            entry.update((check_performance if case["tier"] == "performance" else check_checked)(path, spec, case))
            expected = fingerprints.setdefault(case["seed"], entry["fingerprint"])
            if entry["fingerprint"] != expected:
                raise ValueError("Matched trace fingerprint differs")
            entry["valid"] = True
        except (OSError, ValueError, KeyError, subprocess.TimeoutExpired) as error:
            entry["validation_error"] = str(error)
        finally:
            entry["seconds"] = round(time.monotonic() - started, 4)
            ledger.append(entry)
            dump(output / "execution_ledger.json", ledger)
        print(case["id"], "PASS" if entry["valid"] else entry["validation_error"], flush=True)
    matches = []
    if preflight:
        for seed in spec["preflight_seeds"]:
            enabled, disabled = (next(r for r in ledger if r["seed"] == seed and r["tier"] == "performance"
                                      and r["arm"] == arm) for arm in ("online-enabled", "online-disabled"))
            matches.append({"seed": seed, "natural_pair": bool(
                enabled["valid"] and disabled["valid"] and enabled["fingerprint"] == disabled["fingerprint"]
                and enabled.get("controller_cancel") and enabled.get("reversal_unpublished")
                and enabled.get("first_terminal") == "Cancelled" and not enabled.get("first_published")
                and enabled.get("first_reason") == "explicit cancellation"
                and disabled.get("suppressed") and disabled.get("reversal_unpublished")
                and disabled.get("first_terminal") == "Completed" and disabled.get("first_published")
                and enabled.get("start_observation") == disabled.get("start_observation")
                and enabled.get("reversal_observation") == disabled.get("reversal_observation"))})
        dump(output / "natural_pairs.json", matches)
    return all(entry["valid"] for entry in ledger) and (not preflight or any(r["natural_pair"] for r in matches))


def dump(path, value):
    path.write_text(json.dumps(value, indent=2) + "\n", encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--manifest", type=Path, required=True)
    parser.add_argument("--build", type=Path)
    parser.add_argument("--output", type=Path)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--plan", action="store_true")
    mode.add_argument("--preflight", action="store_true")
    mode.add_argument("--execute", action="store_true")
    args = parser.parse_args()
    spec = json.loads(args.manifest.read_text(encoding="utf-8"))
    plan = make_plan(spec, args.preflight)
    if args.plan:
        print(json.dumps(plan, indent=2))
        return 0
    if args.build is None or args.output is None:
        parser.error("Execution requires --build and --output")
    return 0 if execute(spec, plan, args.manifest, args.build, args.output, args.preflight) else 1


if __name__ == "__main__":
    sys.exit(main())
