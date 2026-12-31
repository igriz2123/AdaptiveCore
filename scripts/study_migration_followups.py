"""Freeze focused replay, scheduling, stage prediction and contention studies."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import subprocess

from plan_migration_extensions import make_case, workloads
from plan_adaptation_study import LABEL
from run_optional_study import ROOT, arguments, digest, dump, git, require


def design(study):
    if study == "selective":
        full = workloads("compression")
        cells = {name: full[name] for name in ("hot", "uniform", "distinct-insert", "delete", "reinsert")}
        return cells, ("original", "compressed", "selective"), 13300
    if study == "scheduling":
        full = workloads("scheduler")
        cells = {name: full[name] for name in ("concurrent", "reverse-phase", "construction-pressure")}
        return cells, ("original", "measure", "fixed", "adaptive"), 13400
    if study == "stages":
        pairs = [(a, b) for a in LABEL for b in LABEL if a != b]
        cells = {f"{a}-{b}": (768, 6000, 2048, False, (8000, 0, 0, 2000, 0), a, b, 1) for a, b in pairs}
        return cells, ("original",), 13500
    cells = {f"{load}{c}": (4096, 6000 * (c if load == "growing" else 1), 2048, True,
                             (6500, 1000, 0, 2500, 0), "bplus", "official", c)
             for load in ("fixed", "growing") for c in (1, 2, 4, 8)}
    return cells, ("original",), 13600


def configure(study, case, arm):
    opts = case["options"]
    if study == "selective" and arm == "selective":
        opts["selective-replay"] = "true"
    if study == "scheduling":
        if arm == "original":
            opts.pop("latency-target-us")
        if arm in ("measure", "fixed"):
            opts["scheduling-observer"] = arm
    if study == "memory":
        opts["memory-observations"] = "true"
        opts["latency-target-us"] = 20
        opts["scalability"] = "true"
    return case


def plan(study, stage, build, output, confirmation):
    exe = (build / "AdaptiveCoreResearchPilot.exe").resolve()
    cells, arms, base = design(study)
    cases = []
    for cell, spec in cells.items():
        for i, seed in enumerate(range(base + 25, base + 45) if stage == "final" else range(base, base + 2)):
            order = arms[i % len(arms):] + arms[:i % len(arms)]
            if (i // len(arms)) % 2:
                order = order[::-1]
            fp = None
            for arm in order:
                case = make_case(cell, spec, seed, arm, "timed", "scheduler" if study == "scheduling" else "compression")
                configure(study, case, arm)
                if fp is None:
                    fp = subprocess.check_output([str(exe), *arguments(case), "--trace-only", "true"],
                                                 cwd=ROOT, text=True, timeout=6).strip()
                    require(fp.isdigit(), "Trace fingerprint unavailable")
                case["expected_fingerprint"] = fp
                cases.append(case)
    paths = [p.relative_to(ROOT).as_posix() for p in (ROOT / "src").rglob("*") if p.is_file()]
    modified = git("diff", "--name-only", "HEAD").splitlines()
    paths += modified + ["scripts/study_migration_followups.py", "scripts/analyze_migration_followups.py",
                         "scripts/plan_migration_extensions.py", "scripts/run_optional_study.py",
                         "scripts/analyze_migration_extensions.py", "configs/admission_calibration.txt"]
    max_mb = {"selective": 560, "scheduling": 640, "stages": 210, "memory": 300}[study]
    limits = {"wall_seconds": 1000 if stage == "final" else 200, "raw_bytes": (max_mb if stage == "final" else 75) * 2**20,
              "job_timeout_seconds": 12, "max_job_bytes": 12 * 2**20, "peak_working_set_bytes": 384 * 2**20}
    estimate = {}
    inputs = {}
    if study == "stages":
        paths += ["scripts/stage_cost_profiles.py"]
        if stage == "final":
            table = "configs/stage_migration_calibration.txt"
            inputs[table] = digest(ROOT / table)
    if stage == "final":
        require(confirmation is not None, "A confirmation ledger is required")
        rows = [json.loads(line) for line in confirmation.read_text().splitlines()]
        require(len(rows) == 2 * len(cells) * len(arms) and not any("error" in r for r in rows), "Preflight invalid")
        factor = len(cases) / len(rows)
        estimate = {"seconds": math.ceil(1.5 * factor * sum(r["wall_seconds"] for r in rows)),
                    "bytes": math.ceil(1.4 * factor * rows[-1]["cumulative_job_bytes"]),
                    "preflight_sha256": digest(confirmation)}
        require(estimate["seconds"] < limits["wall_seconds"] and estimate["bytes"] < limits["raw_bytes"], str(estimate))
    comparisons = {"selective": [("selective", "original"), ("selective", "compressed")],
                   "scheduling": [("measure", "original"), ("fixed", "measure"), ("adaptive", "measure")]}
    dump(output, {"study": study, "scope": stage, "source_commit": git("rev-parse", "HEAD"),
                  "source_files": {p: digest(ROOT / p) for p in sorted(set(paths))},
                  "official_pgm": "ON", "executable_sha256": digest(exe), "input_files": inputs,
                  "expected_jobs": len(cases), "cases": cases, "budget": limits, "estimate": estimate,
                  "comparisons": comparisons.get(study, []),
                  "endpoints": {"selective": ["physical replay calls", "active replay ms"],
                                "scheduling": ["response p99", "migration time", "published"],
                                "stages": ["held-out stage prediction errors"],
                                "memory": ["component estimates", "wait p99", "process working set"]}[study],
                  "analysis": "Paired seed blocks, 95% pointwise percentile bootstrap. Dispatch p99 gate of 1ms for timing comparisons. Keep all outcome-valid observations."})


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("study", choices=("selective", "scheduling", "stages", "memory"))
    p.add_argument("stage", choices=("preflight", "final"))
    p.add_argument("build", type=Path)
    p.add_argument("output", type=Path)
    p.add_argument("--confirmation", type=Path)
    a = p.parse_args()
    plan(a.study, a.stage, a.build, a.output, a.confirmation)
