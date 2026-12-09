"""Define a matched, bounded Official Dynamic PGM benchmark campaign."""
import argparse
import json
import math
from pathlib import Path
import subprocess

from run_optional_study import ROOT, arguments, digest, dump, git, require


ARMS = {
    "fixed-bplus": ("bplus", "bplus", None, "FixedBPlusTree"),
    "fixed-pgm": ("pgm", "pgm", None, "FixedPGM"),
    "fixed-official": ("official", "official", None, "FixedOfficialDynamicPGM"),
    "forward-pgm": ("online", "bplus", "pgm", "OnlineAdaptiveIndex"),
    "reverse-pgm": ("online", "pgm", "bplus", "OnlineAdaptiveIndex"),
    "forward-official": ("online", "bplus", "official", "OnlineAdaptiveIndex"),
    "reverse-official": ("online", "official", "bplus", "OnlineAdaptiveIndex"),
}
FAMILY = {"bplus": "BPlusTree", "pgm": "PGM", "official": "OfficialDynamicPGM"}
KEYS = ("reads-bps", "ranges-bps", "inserts-bps", "overwrites-bps", "deletes-bps", "failed-deletes-bps")
MIXES = {
    "read": (8000, 1250, 200, 300, 200, 50),
    "write-hot": (1500, 500, 2000, 3900, 2000, 100),
    "overwrite-hot": (1200, 500, 100, 8000, 100, 100),
    "changing": (3500, 1500, 1000, 2900, 1000, 100),
}
COMPARISONS = [
    ["fixed-official", "fixed-pgm"], ["fixed-official", "fixed-bplus"], ["fixed-pgm", "fixed-bplus"],
    ["forward-official", "forward-pgm"], ["reverse-official", "reverse-pgm"],
    ["forward-official", "fixed-bplus"], ["forward-pgm", "fixed-bplus"],
    ["reverse-official", "fixed-official"], ["reverse-pgm", "fixed-pgm"],
    ["forward-pgm", "reverse-pgm"], ["forward-official", "reverse-official"],
]


def create_case(profile, initial_size, rate, seed, repetition, tier, arm):
    backend, initial, target, backend_label = ARMS[arm]
    selection = "hot" if profile.endswith("-hot") else "uniform"
    options = {"backend": backend, "initial": initial, "initial-size": initial_size, "operations": 1600,
               "clients": 1, "arrival": "scheduled", "rate": rate, "profile": "full",
               "backend-comparison": "true", "checked-replies": str(tier == "checked").lower(),
               "value-bytes": 32, "window-ms": 5, "spin-us": 50, "start-id": 401,
               "key-selection": selection, "seed": seed, "repetition": repetition, **dict(zip(KEYS, MIXES[profile]))}
    if target:
        options["target"] = target
    if profile == "changing":
        options["prefix-operations"] = 400
        options.update({f"prefix-{key}": value for key, value in zip(KEYS, MIXES["read"])})
    cell = f"{profile}-{initial_size}-{rate}"
    return {"id": f"{cell}-{seed}-{tier}-{arm}", "cell": cell, "seed": seed, "tier": tier, "arm": arm,
            "initial": FAMILY[initial], "target": FAMILY[target] if target else None, "backend": backend_label,
            "control": "ManualTarget" if target else "NotApplicable",
            "generator": "ResearchHotOwnedKeysV1" if selection == "hot" else "ResearchUniformOwnedKeysV1",
            "operations": 1600, "scheduler_p99_limit_ns": 1_000_000, "options": options}


def cases_for(cells, seeds, checked_seeds):
    cases = []
    for profile, size, rate in cells:
        for index, seed in enumerate(seeds):
            arms = list(ARMS)
            rotate = index % len(arms)
            arms = arms[rotate:] + arms[:rotate]
            if index // len(arms) % 2:
                arms.reverse()
            for tier in ("timed", "checked") if seed in checked_seeds else ("timed",):
                cases.extend(create_case(profile, size, rate, seed, index + 1, tier, arm) for arm in arms)
    return cases


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scope", choices=("preflight", "final"), required=True)
    parser.add_argument("--exe", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--confirmation", type=Path)
    args = parser.parse_args()
    executable = args.exe.resolve()
    source_paths = sorted(str(path.relative_to(ROOT)).replace("\\", "/")
                          for path in (ROOT / "src").rglob("*") if path.is_file())
    source_files = {name: digest(ROOT / name) for name in ["CMakeLists.txt", *source_paths,
                    "scripts/run_optional_study.py", "scripts/analyze_optional_study.py",
                    "scripts/plan_official_pgm_study.py"]}
    final = args.scope == "final"
    candidates = [(profile, size, rate) for size, rate in ((4096, 8000), (2048, 6000)) for profile in MIXES]
    if final:
        require(args.confirmation, "Final plan needs confirmation receipts")
        data = [json.loads(line) for line in args.confirmation.read_text(encoding="utf-8").splitlines()]
        require(all("error" not in row for row in data), "Resolve the preflight validation failure first")
        cells = []
        for profile in MIXES:
            for cell in [candidate for candidate in candidates if candidate[0] == profile]:
                matched = [row for row in data if row["case"]["cell"] == f"{profile}-{cell[1]}-{cell[2]}"]
                timed = [row for row in matched if row["case"]["tier"] == "timed"]
                if len(matched) == 14 and sum(row["scheduler_eligible"] for row in timed) >= 6 and all(
                        row["first_terminal"] == "Completed" for row in timed if row["case"]["target"]):
                    cells.append(cell)
                    break
            else:
                raise ValueError(f"No confirmation cell passed for {profile}")
        seeds, checked_seeds = range(9600, 9620), {9600, 9605, 9610, 9615}
    else:
        cells = candidates
        seeds, checked_seeds = [9500], {9500}
    cases = cases_for(cells, seeds, checked_seeds)
    if final:
        fingerprints = {}
        for case in cases:
            identity = (case["cell"], case["seed"])
            if identity not in fingerprints:
                fingerprints[identity] = subprocess.check_output(
                    [str(executable), *arguments(case), "--trace-only", "true"],
                    cwd=ROOT, text=True, timeout=3).strip()
                require(fingerprints[identity].isdigit(), "Invalid generated fingerprint")
            case["expected_fingerprint"] = fingerprints[identity]
        n = len(cases)
        predicted = {"confirmation_ledger_sha256": digest(args.confirmation),
                     "estimated_execution_seconds": math.ceil(sum(row["wall_seconds"] for row in data) / len(data) * n * 1.5),
                     "worst_observed_job_seconds": max(row["wall_seconds"] for row in data),
                     "estimated_job_bytes": math.ceil(data[-1]["cumulative_job_bytes"] / len(data) * n * 1.5)}
        require(predicted["estimated_execution_seconds"] < 1200 and predicted["estimated_job_bytes"] < 1280 * 2**20,
                f"Estimated final campaign exceeds budget: {predicted}")
    else:
        predicted = {}
    dump(args.output, {"study": "official-dynamic-pgm", "scope": args.scope, "source_commit": git("rev-parse", "HEAD"),
                       "source_files": source_files, "executable_sha256": digest(executable),
                       "official_pgm": "ON", "expected_jobs": len(cases), "budget": {"wall_seconds": 1200 if final else 300,
                       "raw_bytes": 1280 * 2**20 if final else 160 * 2**20, "job_timeout_seconds": 10,
                       "max_job_bytes": 4 * 2**20},
                       "preflight_estimate": predicted, "comparisons": COMPARISONS,
                       "measurement": "One scheduled client and 1600 operations per job. Fixed and online arms share "
                                      "an exact fingerprint and arrival schedule. Explicit migration before operation 401.",
                       "validity": "Exact journal and final state in all jobs. Checked subset adds point, range and delete "
                                   "oracle. Exclude paired timings only when either dispatch p99 exceeds 1 ms. "
                                   "Retain every outcome-valid job including cancellations.",
                       "statistics": "Per-seed percentiles, paired means and 10,000 bootstrap resamples for "
                                     "pointwise 95% confidence intervals. Fixed official minus fixed educational, "
                                     "forward official minus forward educational and reverse official minus reverse "
                                     "educational are the principal contrasts. Other comparisons are exploratory.",
                       "cases": cases})


if __name__ == "__main__":
    main()
