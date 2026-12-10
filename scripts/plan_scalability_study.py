"""Preflight and freeze a focused AdaptiveCore scaling design."""
import argparse
import json
import math
from pathlib import Path
import subprocess

from plan_official_pgm_study import ARMS, FAMILY, KEYS
from run_optional_study import ROOT, arguments, digest, dump, git, require


MIXES = {
    "read": (8500, 1000, 0, 500, 0, 0),
    "mixed": (5000, 1000, 0, 4000, 0, 0),
    "write-hot": (1700, 300, 0, 8000, 0, 0),
}
PRIMARY = ("fixed-bplus", "fixed-official", "forward-official", "reverse-official")
CLIENTS = (1, 2, 4, 8)
SIZE_STEPS = (4096, 16384, 65536, 262144, 1048576)
CHECKED_SEEDS = (10200, 10204, 10208)


def cells():
    return ([("fixed-load", 16384, count, 16000, "mixed", PRIMARY) for count in CLIENTS]
            + [("growing-load", 16384, count, 16000 * count, "write-hot", PRIMARY) for count in CLIENTS]
            + [("size", size, 4, 20000, "read", PRIMARY) for size in SIZE_STEPS]
            + [("educational-reference", 4096, 1, 16000, "mixed", ("fixed-bplus", "fixed-pgm"))])


def make_case(cell, seed, repetition, arm, checked=False):
    axis, size, clients, rate, profile, _ = cell
    hot = profile.endswith("hot")
    backend, initial, target, label = ARMS[arm]
    name = f"{axis}-{size}-{clients}-{rate}"
    tier = "checked" if checked else "timed"
    options = {"scalability": "true", "backend-comparison": "true", "checked-replies": str(checked).lower(),
               "initial": initial, "backend": backend, "clients": clients, "initial-size": size, "seed": seed,
               "operations": 3072, "rate": rate, "repetition": repetition, "profile": "full", "window-ms": 5,
               "spin-us": 50, "start-id": 769, "key-selection": "hot" if hot else "uniform", **dict(zip(KEYS, MIXES[profile]))}
    if target:
        options["target"] = target
    return {"id": f"{name}-{seed}-{tier}-{arm}", "cell": name, "seed": seed, "tier": tier, "arm": arm,
            "axis": axis, "profile": profile, "initial": FAMILY[initial], "target": FAMILY[target] if target else None,
            "control": "ManualTarget" if target else "NotApplicable", "backend": label,
            "generator": "ResearchHotOwnedKeysV1" if hot else "ResearchUniformOwnedKeysV1", "operations": 3072,
            "scheduler_p99_limit_ns": 1_000_000, "options": options}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("scope", choices=("preflight", "final"))
    parser.add_argument("build", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--confirmation", type=Path)
    args = parser.parse_args()
    final = args.scope == "final"
    exe = (args.build / "AdaptiveCoreResearchPilot.exe").resolve()
    choices = cells()
    excluded = []
    if final:
        confirmation = [json.loads(line) for line in args.confirmation.read_text().splitlines()]
        accepted = []
        for cell in choices:
            exemplar = make_case(cell, 10190, 1, cell[-1][0])
            selected = [r for r in confirmation if r["case"]["cell"] == exemplar["cell"]]
            require(len(selected) == len(cell[-1]), "Preflight did not attempt every requested arm")
            errors = {r["case"]["arm"]: r["error"] for r in selected if "error" in r}
            for error in errors.values():
                require(error in ("watchdog", "live peak working-set guard", "recorded peak working-set guard"),
                        f"Investigate preflight correctness or harness failure before freezing: {error}")
            if errors or (cell[0] == "size" and cell[1] > 262144):
                excluded.append({"cell": exemplar["cell"], "errors": errors,
                                 "reason": "resource guard" if errors else "million-key feasibility probe only"})
            else:
                accepted.append(cell)
        require(all(c in accepted for c in choices if c[0] in ("fixed-load", "growing-load")),
                "Required client count did not complete resource screening")
        require(sum(c[0] == "size" for c in accepted) >= 3, "Too few comparable population sizes")
        choices = accepted
    seeds = range(10200, 10210) if final else (10190,)
    cases = []
    fingerprints = {}
    for cell in choices:
        axis, size, clients, rate, profile, arms = cell
        for repetition, seed in enumerate(seeds, 1):
            offset = (repetition - 1) % len(arms)
            available = arms[offset:] + arms[:offset]
            if (repetition - 1) // len(arms) % 2:
                available = available[::-1]
            checks = final and clients == 1 and seed in CHECKED_SEEDS
            for checked in (False, True) if checks else (False,):
                for arm in available:
                    case = make_case(cell, seed, repetition, arm, checked)
                    if final:
                        key = (size, profile, seed)
                        if key not in fingerprints:
                            fingerprints[key] = subprocess.check_output(
                                [str(exe), *arguments(case), "--trace-only", "true"],
                                cwd=ROOT, timeout=8, text=True).strip()
                        require(fingerprints[key].isdigit(), "Trace fingerprint not available")
                        case["expected_fingerprint"] = fingerprints[key]
                    cases.append(case)
    limits = {"wall_seconds": 1800 if final else 300, "raw_bytes": (1792 if final else 256) * 2**20,
              "job_timeout_seconds": 12, "max_job_bytes": 16 * 2**20, "peak_working_set_bytes": 700 * 2**20}
    estimate = {}
    if final:
        preflight_seconds = {r["case"]["cell"]: max(
            x["wall_seconds"] for x in confirmation if x["case"]["cell"] == r["case"]["cell"]) for r in confirmation}
        estimate = {"seconds_with_margin": math.ceil(1.25 * sum(preflight_seconds[c["cell"]] for c in cases)),
                    "bytes_with_margin": math.ceil(len(cases) * confirmation[-1]["cumulative_job_bytes"] / len(confirmation) * 1.5),
                    "confirmation_sha256": digest(args.confirmation)}
        require(estimate["seconds_with_margin"] < limits["wall_seconds"] and
                estimate["bytes_with_margin"] < limits["raw_bytes"], f"Estimated resources exceed budget: {estimate}")
    sources = {p.relative_to(ROOT).as_posix(): digest(p) for p in (ROOT / "src").rglob("*") if p.is_file()}
    for name in ("CMakeLists.txt", "scripts/run_optional_study.py", "scripts/plan_scalability_study.py",
                 "scripts/analyze_scalability.py", "tests/ResearchPilotCliTests.py"):
        sources[name] = digest(ROOT / name)
    dump(args.output, {"study": "scalability", "scope": args.scope, "source_commit": git("rev-parse", "HEAD"),
                       "source_files": sources, "official_pgm": "ON", "executable_sha256": digest(exe),
                       "expected_jobs": len(cases), "excluded_cells": excluded, "budget": limits, "estimate": estimate,
                       "measurement": "Fixed aggregate rate versus growing offer per worker are separate axes. "
                                      "Stable 3072-operation traces across workers and rates within each axis. "
                                      "Round-robin lanes; trigger immediately before dispatch of request 769.",
                       "validation": "Sequence-tagged writes, exact state, cutover parity and reclamation. Timed "
                                     "and one-client reply companions are separate. Multiclient reply-oracle companion "
                                     "uses bounded histories from MultiClientMigrationTests.",
                       "analysis": "Pair each seed against one client at equal rate, report achieved-rate ratio "
                                   "only for comparable fixed-offer arms. Bootstrap seed-level differences and ratios "
                                   "with 10000 resamples. Gate both arms on dispatch p99 <=1ms, retain all valid outcomes.",
                       "cases": cases})


if __name__ == "__main__":
    main()
