"""Plan admission, calibration and paired shadow experiments."""
import argparse
import json
from collections import defaultdict
import math
from pathlib import Path
import subprocess

from plan_adaptation_study import POINT, WRITE, make_case
from run_optional_study import ROOT, arguments, digest, dump, git, require, rows

ARMS = ("legacy", "cost-three", "admission", "fixed-bplus", "fixed-official", "edge-bplus-pgm")
BENEFIT = Path("configs/three_cost_calibration.txt")
TABLE = Path("configs/admission_calibration.txt")


def episodes():
    return [
        ("low", 768, 8000, False, [(256, WRITE), (1792, POINT)]),
        ("short", 768, 12000, False, [(256, WRITE), (256, POINT), (1536, WRITE)]),
        ("burst", 768, 16000, True, [(256, WRITE), (512, POINT), (1280, WRITE)]),
        ("pressure", 16384, 40000, True, [(8192, (500, 0, 9500))]),
        ("sustained", 768, 30000, False, [(256, WRITE), (24576, POINT)]),
    ]


def fit(ledger, output):
    groups = defaultdict(list)
    labels = {"BPlusTree": "bplus", "PGM": "pgm", "OfficialDynamicPGM": "official"}
    for line in ledger.read_text().splitlines():
        receipt = json.loads(line)
        require("error" not in receipt, "Calibration validity failure")
        case = receipt["case"]
        path = ledger.parent / "jobs" / case["id"]
        m, = rows(path / "performance_migrations.csv")
        require(m["State"] == "Completed", "Calibration needs complete stages")
        edge = (labels[m["SourceFamily"]], labels[m["MigrationTargetFamily"]], case["options"]["initial-size"])
        # Blank preparation means this adapter has no separately timed prepare stage.
        groups[edge].append(tuple(int(m[key] or 0) for key in ("SnapshotNs", "BuildNs", "ModelPrepareNs")))
    with output.open("x", encoding="utf-8") as f:
        f.write("# Source target entries snapshot_ns construction_ns preparation_ns reserved_bytes_per_entry\n")
        for edge, values in sorted(groups.items()):
            f.write(" ".join(map(str, (*edge, *map(max, zip(*values)), 320))) + "\n")


def plan(stage, build, output, confirmation):
    exe = (build / "AdaptiveCoreResearchPilot.exe").resolve()
    cases = []
    if stage == "calibration":
        edges = ["edge-bplus-pgm", "edge-bplus-official", "edge-pgm-bplus", "edge-pgm-official",
                 "edge-official-bplus", "edge-official-pgm"]
        episodes_to_run = [(f"fit-{n}", n, 2000, False, [(1024, POINT)]) for n in (768, 16384)]
        arms, seeds = edges, range(13100, 13103)
    else:
        episodes_to_run, arms = episodes(), ARMS
        seeds = range(13150, 13152) if stage == "preflight" else range(13200, 13220)
    for cell in episodes_to_run:
        for i, seed in enumerate(seeds):
            order = list(arms[i % len(arms):]) + list(arms[:i % len(arms)])
            if (i // len(arms)) % 2:
                order.reverse()
            fingerprint = None
            for arm in order:
                case = make_case(cell, seed, "cost-three" if arm == "admission" else arm, "timed", BENEFIT)
                name = cell[0]
                opts = case["options"]
                opts.update({"compact-operations": "true", "window-ms": 25, "deadline-ms": 4500,
                             "maximum-pending": 4096})
                if arm == "admission":
                    case.update(arm=arm, id=f"{name}-{seed}-timed-{arm}", control="FeasibilityAware")
                    opts.update({"control": "admission", "admission-table": TABLE.as_posix()})
                if arm in ("cost-three", "admission"):
                    opts["horizon-ops"] = 24576 if name == "sustained" else 4096
                if arm.startswith("edge-") and stage != "calibration":
                    opts["start-id"] = 257
                if name == "burst":
                    opts["burst-arrivals"] = "true"
                if fingerprint is None:
                    fingerprint = subprocess.check_output([str(exe), *arguments(case), "--trace-only", "true"],
                                                          cwd=ROOT, text=True, timeout=6).strip()
                    require(fingerprint.isdigit(), "No trace fingerprint")
                case["expected_fingerprint"] = fingerprint
                cases.append(case)
    files = [p.relative_to(ROOT).as_posix() for p in (ROOT / "src").rglob("*") if p.is_file()]
    files += ["CMakeLists.txt", "tests/OnlineMigrationControllerTests.cpp", "scripts/run_optional_study.py",
              "scripts/study_feasibility_admission.py", "scripts/analyze_feasibility_admission.py"]
    budget = {"wall_seconds": 1000 if stage == "final" else 240, "raw_bytes": (875 if stage == "final" else 110) * 2**20,
              "job_timeout_seconds": 12, "max_job_bytes": 12 * 2**20, "peak_working_set_bytes": 384 * 2**20}
    estimate = {}
    if stage == "final":
        require(confirmation is not None, "Preflight is required")
        receipts = [json.loads(line) for line in confirmation.read_text().splitlines()]
        require(len(receipts) == 60 and not any("error" in x for x in receipts), "Preflight failed")
        factor = len(cases) / len(receipts)
        estimate = {"seconds": math.ceil(sum(x["wall_seconds"] for x in receipts) * factor * 1.5),
                    "bytes": math.ceil(receipts[-1]["cumulative_job_bytes"] * factor * 1.4),
                    "preflight_sha256": digest(confirmation)}
        require(estimate["seconds"] < budget["wall_seconds"] and estimate["bytes"] < budget["raw_bytes"], str(estimate))
    inputs = (BENEFIT, TABLE) if stage != "calibration" else ()
    dump(output, {"study": "feasibility-admission", "scope": stage if stage != "calibration" else "preflight",
                  "source_commit": git("rev-parse", "HEAD"), "official_pgm": "ON", "executable_sha256": digest(exe),
                  "source_files": {f: digest(ROOT / f) for f in files}, "input_files": {f.as_posix(): digest(f) for f in inputs},
                  "budget": budget, "estimate": estimate, "expected_jobs": len(cases), "cases": cases,
                  "comparisons": [["admission", arm] for arm in ARMS if arm != "admission"],
                  "primary": ["backlog guard terminations", "publication", "whole-trace cumulative response"],
                  "timing": "All valid results, dispatch p99 <= 1 ms timing sensitivity, paired percentile bootstrap.",
                  "shadow": "Forced BPlusTree to PGM at request 257. Match episode, seed and direction. Rate prediction is the last fully observed window at observation 256."})


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("stage", choices=("calibration", "fit", "preflight", "final"))
    p.add_argument("build_or_ledger", type=Path)
    p.add_argument("output", type=Path)
    p.add_argument("--confirmation", type=Path)
    args = p.parse_args()
    if args.stage == "fit":
        fit(args.build_or_ledger, args.output)
    else:
        plan(args.stage, args.build_or_ledger, args.output, args.confirmation)
