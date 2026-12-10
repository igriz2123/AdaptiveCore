"""Freeze matched performance and independent detector-only experiments."""
import argparse
import json
import math
from pathlib import Path
import subprocess

from plan_adaptation_study import POINT, READ, WRITE, make_case
from run_optional_study import ROOT, arguments, digest, dump, git, require

WINDOW = 64
MAX_DELAY = 512
ARMS = ("legacy", "cost-binary", "cost-three", "drift", "fixed-bplus", "fixed-official", "fixed-pgm")
SWEEP = ((1500, 900), (2000, 1200), (2500, 1500))
TABLE = Path("configs/three_cost_calibration.txt")


def workloads():
    gradual = [(128, (10000 - delta, 0, delta)) for delta in range(500, 4001, 500)]
    return {
        "stable": ([(1536, READ)], [], 0),
        "abrupt": ([(384, WRITE), (1152, POINT)], [385], 0),
        "gradual": ([(384, POINT), *gradual, (640, (6000, 0, 4000))], [385], 0),
        "brief": ([(512, POINT), (128, WRITE), (896, POINT)], [513, 641], 0),
        "sustained": ([(512, WRITE), (32768, POINT)], [513], 0),
        "reversals": ([(512, mix) for mix in (POINT, WRITE, POINT, WRITE, POINT)], [513, 1025, 1537, 2049], 0),
        "skew": ([(1536, POINT)], [513], 513),
    }


def case(name, definition, seed, arm, tier, sensitivity):
    phases, changes, switch_at = definition
    cell = (name, 768, 48000 if name == "sustained" else 8000, False, phases)
    item = make_case(cell, seed, "cost-three" if arm == "drift" else arm, tier, TABLE)
    item["arm"] = arm
    item["id"] = f"{name}-{seed}-{tier}-{arm}"
    opts = item["options"]
    opts.update({"compact-operations": "true", "window-ms": 50 if name == "sustained" else 10,
                 "deadline-ms": 10000, "maximum-pending": 4096})
    if switch_at:
        opts["switch-key-at"] = switch_at
    if arm.startswith("cost") or arm == "drift":
        opts["horizon-ops"] = 32768 if name == "sustained" else 4096
    if arm == "drift":
        item["control"] = "DriftAware"
        opts.update(control="drift", **{"drift-enter-bps": sensitivity[0], "drift-exit-bps": sensitivity[1]})
    return item


def plan(stage, build, output, confirmation):
    exe = (build / "AdaptiveCoreResearchPilot.exe").resolve()
    definitions = workloads()
    seeds = range(11000, 11003) if stage == "calibration" else range(11050, 11052) if stage == "preflight" else range(11100, 11120)
    threshold = (1500, 900)
    cases, detector, fingerprints = [], [], {}
    for name, definition in definitions.items():
        for i, seed in enumerate(seeds):
            base = case(name, definition, seed, "legacy", "timed", threshold)
            opts = {key: base["options"][key] for key in ("initial-size", "operations", "phases", "rate", "seed", "key-selection")}
            if definition[2]:
                opts["switch-key-at"] = definition[2]
            fingerprints[name, seed] = subprocess.check_output(
                [str(exe), *arguments({"options": opts}), "--trace-only", "true"], cwd=ROOT, text=True, timeout=6).strip()
            require(fingerprints[name, seed].isdigit(), "Invalid trace fingerprint")
            for enter, leave in SWEEP if stage == "calibration" else (threshold,):
                detector.append({"id": f"{name}-{seed}-{enter}", "cell": name, "seed": seed,
                                 "changes": definition[1],
                                 "options": {**opts, "detect-only": "true", "drift-enter-bps": enter, "drift-exit-bps": leave}})
            if stage == "calibration":
                continue
            arms = ARMS[i % len(ARMS):] + ARMS[:i % len(ARMS)]
            if i // len(ARMS) % 2:
                arms = tuple(reversed(arms))
            for arm in arms:
                for tier in ("timed", "checked") if i in (0, 10) else ("timed",):
                    item = case(name, definition, seed, arm, tier, threshold)
                    item["expected_fingerprint"] = fingerprints[name, seed]
                    cases.append(item)
    sources = {p.relative_to(ROOT).as_posix(): digest(p) for p in (ROOT / "src").rglob("*") if p.is_file()}
    for name in ("CMakeLists.txt", "tests/OnlineMigrationControllerTests.cpp", "scripts/plan_drift_study.py",
                 "scripts/analyze_drift_study.py", "scripts/run_optional_study.py", "scripts/plan_adaptation_study.py",
                 "scripts/analyze_adaptation_study.py"):
        sources[name] = digest(ROOT / name)
    budget = {"wall_seconds": 1400 if stage == "final" else 240,
              "raw_bytes": (1184 if stage == "final" else 140) * 2**20,
              "job_timeout_seconds": 12, "max_job_bytes": 12 * 2**20, "peak_working_set_bytes": 384 * 2**20}
    estimate = {}
    if stage == "final":
        require(confirmation is not None, "Final requires preflight")
        ledger = [json.loads(line) for line in confirmation.read_text().splitlines()]
        require(len(ledger) == len(definitions) * len(ARMS) * 3 and all("error" not in row for row in ledger),
                "Incomplete preflight")
        estimate = {"seconds": math.ceil(1.5 * sum(r["wall_seconds"] for r in ledger) * len(cases) / len(ledger)),
                    "raw_bytes": math.ceil(1.4 * ledger[-1]["cumulative_job_bytes"] * len(cases) / len(ledger)),
                    "preflight_sha256": digest(confirmation)}
        require(estimate["seconds"] < budget["wall_seconds"] and estimate["raw_bytes"] < budget["raw_bytes"],
                f"Projected study exceeds bounds: {estimate}")
    dump(output, {"study": "workload-drift", "scope": stage, "source_commit": git("rev-parse", "HEAD"),
                  "source_files": sources, "executable_sha256": digest(exe), "official_pgm": "ON",
                  "budget": budget, "estimate": estimate, "expected_jobs": len(cases),
                  "detector_budget": {"wall_seconds": 90, "raw_bytes": 8 * 2**20, "job_timeout_seconds": 6,
                                      "peak_working_set_bytes": 384 * 2**20},
                  "input_files": {TABLE.as_posix(): digest(ROOT / TABLE)}, "cases": cases, "detector_cases": detector,
                  "detector_rule": {"window": WINDOW, "max_delay_operations": MAX_DELAY,
                                    "matching": "Greedy earliest unassigned alarm at or after the first changed request and before the next change, up to max delay inclusive."},
                  "comparisons": [[a, b] for a, b in [("drift", "cost-three"), ("cost-three", "cost-binary"),
                                                       *[("drift", arm) for arm in ARMS if arm not in ("drift", "cost-three")]]],
                  "primary": "Drift minus cost-three cumulative response and fixed-window throughput. Paired 95% bootstrap. All valid outcomes plus prespecified p99 scheduler gate."})


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("stage", choices=("calibration", "preflight", "final"))
    parser.add_argument("build", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--confirmation", type=Path)
    args = parser.parse_args()
    plan(args.stage, args.build, args.output, args.confirmation)
