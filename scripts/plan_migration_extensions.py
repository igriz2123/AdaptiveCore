"""Plan paired migration experiments with frozen workloads and resource limits."""
import argparse
import json
import math
from pathlib import Path
import subprocess

from plan_adaptation_study import LABEL
from run_optional_study import ROOT, arguments, digest, dump, git, require


def workloads(study):
    # point, range, insert, overwrite, delete. The reversal uses explicit phases.
    common = {
        "hot": (2048, 10000, 4096, True, (1500, 0, 0, 8500, 0), "bplus", "pgm", 1),
        "uniform": (2048, 10000, 4096, False, (1500, 0, 0, 8500, 0), "bplus", "pgm", 1),
        "reverse-phase": (2048, 10000, 4096, True, (0, 0, 0, 10000, 0), "bplus", "pgm", 1),
        "reads": (2048, 10000, 4096, False, (9000, 500, 0, 500, 0), "pgm", "bplus", 1),
    }
    if study == "compression":
        common.update({
            "distinct-insert": (2048, 12000, 4096, False, (500, 0, 9500, 0, 0), "bplus", "official", 1),
            "delete": (4096, 12000, 4096, False, (500, 0, 0, 2500, 7000), "official", "bplus", 1),
            "reinsert": (2048, 12000, 4096, True, (500, 0, 3500, 3000, 3000), "official", "pgm", 1),
            "construction-pressure": (16384, 40000, 8192, True, (500, 0, 0, 9500, 0), "bplus", "pgm", 1),
        })
    else:
        common.update({
            "concurrent": (4096, 16000, 4096, True, (6500, 1000, 0, 2500, 0), "pgm", "official", 4),
            "construction-pressure": (16384, 40000, 8192, True, (500, 0, 0, 9500, 0), "bplus", "pgm", 1),
        })
    return common


def make_case(cell, spec, seed, arm, tier, study):
    size, rate, ops, hot, mix, source, target, clients = spec
    option = dict(zip(("reads-bps", "ranges-bps", "inserts-bps", "overwrites-bps", "deletes-bps"), mix))
    option.update({"backend": "online", "control": "manual", "initial": source, "target": target,
                   "initial-size": size, "operations": ops, "clients": clients, "rate": rate, "seed": seed,
                   "profile": "full", "spin-us": 50, "window-ms": 20, "backend-comparison": "true",
                   "checked-replies": str(tier == "checked").lower(), "compact-operations": "true",
                   "key-selection": "hot" if hot else "uniform", "start-id": 257,
                   "maximum-pending": 4096, "deadline-ms": 4500, "replay-batch": 64,
                   "compress-replay": str(arm in ("compressed", "combined")).lower()})
    if cell == "reverse-phase":
        option["phases"] = "1024:2000:0:8000;1024:10000:0:0;1024:2000:0:8000;1024:10000:0:0"
    if clients > 1:
        option["scalability"] = "true"
    if study == "scheduler":
        option.update({"adaptive-schedule": str(arm in ("adaptive", "combined")).lower(), "latency-target-us": 20})
        if cell == "reverse-phase":
            option["burst-arrivals"] = "true"
    return {"id": f"{cell}-{seed}-{tier}-{arm}", "cell": cell, "seed": seed, "arm": arm, "tier": tier,
            "initial": LABEL[source], "target": LABEL[target], "generator": "ResearchHotOwnedKeysV1" if hot else "ResearchUniformOwnedKeysV1",
            "backend": "OnlineAdaptiveIndex", "control": "ManualTarget",
            "operations": ops, "scheduler_p99_limit_ns": 1_000_000, "options": option}


def plan(study, stage, build, output, confirmation):
    executable = (build / "AdaptiveCoreResearchPilot.exe").resolve()
    base = 12000 if study == "compression" else 12200
    seeds = range(base + 25, base + 45) if stage == "final" else range(base, base + 2)
    arms = ("original", "compressed") if study == "compression" else ("original", "compressed", "adaptive", "combined")
    cases = []
    for cell, spec in workloads(study).items():
        for i, seed in enumerate(seeds):
            start = i % len(arms)
            order = arms[start:] + arms[:start]
            if i // len(arms) % 2:
                order = order[::-1]
            case = make_case(cell, spec, seed, order[0], "timed", study)
            fingerprint = subprocess.check_output([str(executable), *arguments(case), "--trace-only", "true"],
                                                  cwd=ROOT, text=True, timeout=6).strip()
            require(fingerprint.isdigit(), "Trace fingerprint unavailable")
            for arm in order:
                tiers = ("timed", "checked") if i in (0, 10) and spec[-1] == 1 else ("timed",)
                for tier in tiers:
                    candidate = make_case(cell, spec, seed, arm, tier, study)
                    candidate["expected_fingerprint"] = fingerprint
                    cases.append(candidate)
    files = [p.relative_to(ROOT).as_posix() for p in (ROOT / "src").rglob("*") if p.is_file()]
    files += ["CMakeLists.txt", "tests/OnlineMigrationTests.cpp", "scripts/plan_migration_extensions.py",
              "scripts/analyze_migration_extensions.py", "scripts/run_optional_study.py",
              "tests/AdaptiveCoreDashboardTests.py", "README.md", "docs/ADAPTIVECORE_DEMO_GUIDE.md",
              "docs/RESEARCH_ARTIFACTS_AND_REPRODUCIBILITY.md"]
    if study == "scheduler":
        files += ["demo/server.py", "demo/index.html", "demo/ui.css", "demo/ui.js"]
    sources = {p: digest(ROOT / p) for p in sorted(files)}
    budget = {"wall_seconds": 1700 if stage == "final" else 250, "raw_bytes": (1000 if stage == "final" else 160) * 2**20,
              "job_timeout_seconds": 12, "max_job_bytes": 12 * 2**20, "peak_working_set_bytes": 384 * 2**20}
    estimate = {}
    if stage == "final":
        require(confirmation is not None, "Final authorization requires a valid preflight")
        preflight = [json.loads(line) for line in confirmation.read_text().splitlines()]
        expected = sum((3 if spec[-1] == 1 else 2) * len(arms) for spec in workloads(study).values())
        require(len(preflight) == expected and not any("error" in r for r in preflight), "Preflight incomplete")
        scale = len(cases) / len(preflight)
        estimate = {"wall_seconds": math.ceil(sum(r["wall_seconds"] for r in preflight) * scale * 1.6),
                    "job_bytes": math.ceil(preflight[-1]["cumulative_job_bytes"] * scale * 1.4),
                    "preflight_sha256": digest(confirmation)}
        require(estimate["wall_seconds"] < budget["wall_seconds"] and estimate["job_bytes"] < budget["raw_bytes"],
                f"Final estimate exceeds budget: {estimate}")
    dump(output, {"study": study, "scope": stage, "source_commit": git("rev-parse", "HEAD"),
                  "source_files": sources, "official_pgm": "ON", "executable_sha256": digest(executable),
                  "input_files": {}, "budget": budget, "estimate": estimate, "expected_jobs": len(cases), "cases": cases,
                  "method": "Seed-paired mean differences with pointwise 95% percentile bootstrap. Report all valid outcomes and p99 dispatch-eligible pairs.",
                  "endpoints": ["physical replay calls", "publication", "foreground response p99", "migration duration"],
                  "guards": "4096 logical mutations waiting in the pending queue, 4500 ms migration deadline, identical across arms."})


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("study", choices=("compression", "scheduler"))
    parser.add_argument("stage", choices=("preflight", "final"))
    parser.add_argument("build", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--confirmation", type=Path)
    args = parser.parse_args()
    plan(args.study, args.stage, args.build, args.output, args.confirmation)
