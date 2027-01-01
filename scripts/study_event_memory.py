"""Plan matched memory profiling experiments without replaying historical studies."""
import argparse
from collections import defaultdict
import json
import math
from pathlib import Path
import subprocess

from plan_migration_extensions import make_case
from run_optional_study import ROOT, arguments, digest, dump, git, require, rows


# One trace per direction. Larger fixtures and the client tiers are allocated
# across these cells instead of taking their Cartesian product.
CELLS = {
    "native-build": (4096, 8000, "bplus", "pgm", 1, 10, False),
    "retired-native": (16384, 12000, "pgm", "bplus", 1, 0, False),
    "large-official": (65536, 12000, "bplus", "official", 2, 15, False),
    "large-cancel": (65536, 26000, "official", "bplus", 4, 80, True),
    "native-to-official": (4096, 12000, "pgm", "official", 1, 70, False),
    "official-to-native": (16384, 24000, "official", "pgm", 8, 75, False),
}
TABLE = ROOT / "configs/event_memory_calibration.txt"
ARMS = ("off", "periodic", "events", "budget-tight", "budget-roomy", "fixed-source")
FIXED = {"bplus": "FixedBPlusTree", "pgm": "FixedPGM", "official": "FixedOfficialDynamicPGM"}


def fit(raw):
    results = defaultdict(list)
    for line in (raw / "ledger.jsonl").read_text().splitlines():
        entry = json.loads(line)
        require("error" not in entry, "Calibration contains an invalid outcome")
        case = entry["case"]
        job = raw / "jobs" / case["id"]
        memory, = rows(job / "event_migration_memory.csv")
        n, rate, source, target, _, writes, _ = CELLS[case["cell"]]
        # Bound the measured component envelope with a 10% engineering margin.
        base = max(int(memory["SnapshotPeakBytes"]) + int(memory["CandidatePeakBytes"]) + int(memory["CandidateModelPeakBytes"]),
                   int(memory["RetiredPeakBytes"]))
        event, = rows(job / "performance_migrations.csv")
        pre_replay_s = (int(event["SnapshotNs"]) + int(event["BuildNs"])) / 1e9
        forecast_log = math.ceil(rate * writes / 100 * pre_replay_s * 1.5) * 192
        results[case["cell"]].append((source, target, n, base, forecast_log))
    require(len(results) == len(CELLS) and all(len(v) == 2 for v in results.values()), "Incomplete calibration")
    with TABLE.open("x", encoding="utf-8", newline="\n") as table:
        print("# source target entries peak_bytes_per_entry", file=table)
        for cell, trials in results.items():
            src, dst, n, _, _ = trials[0]
            print(src, dst, n, math.ceil(1.10 * max(t[3] for t in trials) / n), file=table)
    return {cell: max(t[4] for t in trials) for cell, trials in results.items()}


def plan(stage, build, manifest, raw_calibration, confirmation):
    exe = (build / "AdaptiveCoreResearchPilot.exe").resolve()
    log_forecast = {}
    if stage != "calibration":
        require(raw_calibration is not None, "Calibration evidence is required")
        log_forecast = json.loads((raw_calibration.parent / "memory_log_forecasts.json").read_text())
        calibrated = {(parts[0], parts[1], int(parts[2])): float(parts[3])
                      for line in TABLE.read_text().splitlines() if line and not line.startswith("#")
                      for parts in (line.split(),)}
    arms = ("events",) if stage == "calibration" else ARMS
    seeds = {"calibration": range(14000, 14002), "preflight": range(14010, 14011),
             "final": range(14025, 14045)}[stage]
    cases = []
    for cell, (size, rate, source, target, clients, writes, stop) in CELLS.items():
        for i, seed in enumerate(seeds):
            order = arms[i % len(arms):] + arms[:i % len(arms)]
            finger = None
            if i // len(arms) % 2:
                order = order[::-1]
            for arm in order:
                operations = 1024 if source == "pgm" else 2048
                spec = (size, rate, operations, True, (9000 - writes * 100, 1000, 0, writes * 100, 0), source, target, clients)
                case = make_case(cell, spec, seed, arm, "timed", "compression")
                opts = case["options"]
                opts["scalability"] = "true"
                if arm == "periodic":
                    opts["memory-observations"] = "true"
                if arm in ("events", "budget-tight", "budget-roomy"):
                    opts["event-memory"] = "true"
                    opts["event-memory-threshold"] = size * 64
                opts["compress-replay"] = "true"
                if stop and arm != "fixed-source" and stage != "calibration":
                    opts["cancel-after-snapshot"] = "true"
                if arm.startswith("budget-"):
                    forecast = size * calibrated[source, target, size] + log_forecast[cell]
                    budget = math.ceil(forecast * (0.72 if arm == "budget-tight" else 1.4))
                    opts.update({"event-memory-table": TABLE.relative_to(ROOT).as_posix(),
                                 "event-memory-budget": budget, "controlled-log-bytes": log_forecast[cell]})
                if arm == "fixed-source":
                    opts["backend"] = source
                    case["backend"] = FIXED[source]
                    case["control"] = "NotApplicable"
                if finger is None:
                    finger = subprocess.check_output([str(exe), *arguments(case), "--trace-only", "true"],
                                                     cwd=ROOT, text=True, timeout=8).strip()
                    require(finger.isdigit(), "No trace fingerprint")
                case["expected_fingerprint"] = finger
                cases.append(case)
    limit = {"wall_seconds": 2400 if stage == "final" else 360, "raw_bytes": (1250 if stage == "final" else 120) * 2**20,
             "job_timeout_seconds": 18, "max_job_bytes": 10 * 2**20, "peak_working_set_bytes": 384 * 2**20}
    estimate = {}
    if stage == "final":
        require(confirmation, "Preflight ledger required")
        good = [json.loads(line) for line in confirmation.read_text().splitlines()]
        require(len(good) == len(CELLS) * len(ARMS) and not any("error" in r for r in good), "Preflight did not validate")
        scale = len(cases) / len(good)
        estimate = {"seconds": math.ceil(1.5 * scale * sum(r["wall_seconds"] for r in good)),
                    "bytes": math.ceil(1.4 * scale * good[-1]["cumulative_job_bytes"]), "preflight_sha256": digest(confirmation)}
        require(estimate["seconds"] < limit["wall_seconds"] and estimate["bytes"] < limit["raw_bytes"], str(estimate))
    source = [f.relative_to(ROOT).as_posix() for f in (ROOT / "src").rglob("*") if f.is_file()]
    source += git("diff", "--name-only", "HEAD").splitlines()
    source += ["scripts/study_event_memory.py", "scripts/analyze_event_memory.py", "scripts/run_optional_study.py"]
    dump(manifest, {"study": "event-memory", "scope": "preflight" if stage == "calibration" else stage,
                    "phase": stage, "source_commit": git("rev-parse", "HEAD"),
                    "source_files": {p: digest(ROOT / p) for p in sorted(set(source))},
                    "input_files": {} if stage == "calibration" else {TABLE.relative_to(ROOT).as_posix(): digest(TABLE)},
                    "calibration_log_bytes": log_forecast, "official_pgm": "ON", "executable_sha256": digest(exe),
                    "expected_jobs": len(cases), "cases": cases, "budget": limit, "estimate": estimate,
                    "endpoints": ["event vs periodic retained bytes", "controlled budget classifications", "response p99", "process CPU"],
                    "analysis": "All outcome-valid jobs. Timing sensitivity uses paired seeds and dispatch p99 <= 1ms in both arms. Pointwise paired percentile bootstrap."})


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("stage", choices=("calibration", "fit", "preflight", "final"))
    p.add_argument("build_or_calibration", type=Path)
    p.add_argument("manifest_or_forecasts", type=Path)
    p.add_argument("--calibration", type=Path)
    p.add_argument("--confirmation", type=Path)
    a = p.parse_args()
    if a.stage == "fit":
        dump(a.manifest_or_forecasts, fit(a.build_or_calibration))
    else:
        plan(a.stage, a.build_or_calibration, a.manifest_or_forecasts, a.calibration, a.confirmation)
