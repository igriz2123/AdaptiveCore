"""Freeze a matched single-client experiment over native real-world keys."""
import argparse
import json
import math
from pathlib import Path
import subprocess

from plan_official_pgm_study import ARMS, FAMILY, KEYS
from run_optional_study import ROOT, arguments, digest, dump, git, require


PROFILES = {
    "point": (9200, 500, 0, 300, 0, 0),
    "mixed": (4500, 2000, 0, 3500, 0, 0),
    "update": (1500, 500, 0, 8000, 0, 0),
    "range": (2000, 6500, 0, 1500, 0, 0),
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("scope", choices=["preflight", "final"])
    parser.add_argument("build", type=Path)
    parser.add_argument("data", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--confirmation", type=Path)
    args = parser.parse_args()
    exe = (args.build / "AdaptiveCoreResearchPilot.exe").resolve()
    info = json.loads((args.data / "characterization.json").read_text())
    final = args.scope == "final"
    rate = 6000
    if final:
        confirmation = [json.loads(x) for x in args.confirmation.read_text().splitlines()]
        require(len(confirmation) == 112 and not any("error" in r for r in confirmation), "Incomplete preflight")
        require(all(r["first_terminal"] == "Completed" for r in confirmation if r["case"]["target"]),
                "Preflight migration failed to publish")
        require(sum(r["scheduler_eligible"] for r in confirmation if r["case"]["tier"] == "timed") >= 50,
                "Preflight dispatch quality too low")
    seeds = range(10000, 10020) if final else [9950]
    checked_seeds = {10000, 10010} if final else {9950}
    cases = []
    for dataset, keys in info["datasets"].items():
        require(digest(ROOT / keys["key_file"]) == keys["key_sha256"], "Key sample differs from preparation receipt")
        for profile, mix in PROFILES.items():
            cell = dataset + "-" + profile
            hot = profile in ("mixed", "update")
            for rep, seed in enumerate(seeds, 1):
                arms = list(ARMS)
                offset = (rep - 1) % len(arms)
                arms = arms[offset:] + arms[:offset]
                if (rep - 1) // len(arms) % 2:
                    arms.reverse()
                fingerprint = None
                for tier in ("timed", "checked") if seed in checked_seeds else ("timed",):
                    for arm in arms:
                        backend, initial, target, backend_name = ARMS[arm]
                        options = {"initial": initial, "backend": backend, "clients": 1, "initial-size": 768,
                                   "key-file": keys["key_file"], "operations": 768, "rate": rate, "seed": seed,
                                   "repetition": rep, "profile": "full", "window-ms": 5, "spin-us": 50,
                                   "start-id": 193, "backend-comparison": "true",
                                   "checked-replies": str(tier == "checked").lower(),
                                   "key-selection": "hot" if hot else "uniform", **dict(zip(KEYS, mix))}
                        if target:
                            options["target"] = target
                        if fingerprint is None:
                            fingerprint = subprocess.check_output([str(exe), *arguments({"options": options}),
                                                                   "--trace-only", "true"], cwd=ROOT,
                                                                  text=True, timeout=3).strip()
                            require(fingerprint.isdigit(), "Invalid trace fingerprint")
                        cases.append({"id": f"{cell}-{seed}-{tier}-{arm}", "cell": cell, "seed": seed,
                                      "tier": tier, "arm": arm, "initial": FAMILY[initial],
                                      "target": FAMILY[target] if target else None, "backend": backend_name,
                                      "control": "ManualTarget" if target else "NotApplicable",
                                      "generator": "ResearchDatasetHotKeysV1" if hot else "ResearchDatasetUniformKeysV1",
                                      "operations": 768, "scheduler_p99_limit_ns": 1_000_000,
                                      "expected_fingerprint": fingerprint, "options": options})
    estimates = {} if not final else {
        "seconds": math.ceil(len(cases) * 1.5 * sum(x["wall_seconds"] for x in confirmation) / len(confirmation)),
        "bytes": math.ceil(len(cases) * 1.5 * confirmation[-1]["cumulative_job_bytes"] / len(confirmation)),
        "confirmation_ledger_sha256": digest(args.confirmation),
    }
    limits = {"wall_seconds": 1600 if final else 180, "raw_bytes": (1280 if final else 256) * 2**20,
              "job_timeout_seconds": 8, "max_job_bytes": 3 * 2**20}
    require(not final or (estimates["seconds"] < limits["wall_seconds"] and estimates["bytes"] < limits["raw_bytes"]),
            f"Estimated resource use exceeds bounds: {estimates}")
    source_files = {p.relative_to(ROOT).as_posix(): digest(p) for p in (ROOT / "src").rglob("*") if p.is_file()}
    for name in ("CMakeLists.txt", "scripts/plan_real_dataset_study.py", "scripts/run_optional_study.py",
                 "scripts/prepare_real_keys.py", "scripts/analyze_optional_study.py", "tests/ResearchPilotCliTests.py"):
        source_files[name] = digest(ROOT / name)
    dump(args.output, {"study": "real-dataset-keys", "scope": args.scope, "source_commit": git("rev-parse", "HEAD"),
                       "source_files": source_files, "official_pgm": "ON", "executable_sha256": digest(exe),
                       "dataset_provenance": info, "expected_jobs": len(cases), "budget": limits, "estimates": estimates,
                       "validity": "Exact once, final state, journal, parity, cleanup, trace and dataset checksums. "
                                   "Point/range oracle in checked companion seeds. Dispatch p99 <=1 ms for both timing arms.",
                       "statistics": "Within-run nearest-rank quantiles; paired seed mean differences, "
                                     "10,000 deterministic bootstrap resamples, pointwise 95% intervals.",
                       "comparisons": [["fixed-official", "fixed-pgm"], ["fixed-official", "fixed-bplus"],
                                       ["forward-official", "forward-pgm"], ["reverse-official", "reverse-pgm"],
                                       ["forward-official", "reverse-official"]],
                       "cases": cases})


if __name__ == "__main__":
    main()
