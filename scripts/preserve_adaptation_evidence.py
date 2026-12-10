"""Create and verify a separate local copy of the adaptation study evidence."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import csv
import json
from pathlib import Path
import shutil

from run_optional_study import ROOT, digest, dump, require


def verify_payloads(records):
    def check(record):
        path, expected = record
        return None if path.is_file() and digest(path) == expected else str(path)

    with ThreadPoolExecutor(max_workers=4) as workers:
        return [issue for issue in workers.map(check, records) if issue is not None]


def verify_historical(workspace_manifest, backups, output):
    workspace = json.loads(workspace_manifest.read_text(encoding="utf-8"))
    issues = verify_payloads([(ROOT / name, expected) for name, expected in workspace.items()])
    receipt = {"workspace_files": len(workspace), "backups": [], "issues": issues}
    for backup in backups:
        inventory = backup / "SHA256_INVENTORY.csv"
        prior = json.loads((backup / "BACKUP_VERIFICATION.json").read_text(encoding="utf-8"))
        inventory_hash = digest(inventory)
        if inventory_hash != prior["inventory_sha256"]:
            issues.append(str(inventory))
        with inventory.open(encoding="utf-8-sig", newline="") as stream:
            rows = list(csv.DictReader(stream))
        issues.extend(verify_payloads([(backup / row["path"], row["sha256"]) for row in rows]))
        receipt["backups"].append({"path": str(backup), "files": len(rows), "inventory_sha256": inventory_hash})
    dump(output, receipt)
    print(json.dumps(receipt), flush=True)
    require(not issues, "Historical verification found a mismatch")


def package(root, destination, extras=(), builds=None):
    require(root.is_relative_to(ROOT) and not destination.is_relative_to(ROOT) and not destination.exists(),
            "Use an isolated study source and a fresh external destination")
    files = {}
    verified = 0
    for area in sorted(root.iterdir()):
        if area.is_file():
            files[area.relative_to(ROOT).as_posix()] = area
        elif (area / "SHA256SUMS.txt").exists():
            for line in (area / "SHA256SUMS.txt").read_text(encoding="utf-8").splitlines():
                expected, name = line.split("  ", 1)
                path = (area / name).resolve()
                require(path.is_relative_to(area.resolve()) and digest(path) == expected, f"Invalid original: {path}")
                verified += 1
            for path in area.rglob("*"):
                if path.is_file():
                    files[path.relative_to(ROOT).as_posix()] = path
    default_builds = ("binary_release_off", "binary_debug_off", "three_release_on", "three_release_off",
                      "three_debug_on", "three_debug_off")
    for area in default_builds if builds is None else builds:
        names = ["CMakeCache.txt", "ctest.log"]
        if area in ("binary_release_off", "three_release_on"):
            names.append("AdaptiveCoreResearchPilot.exe")
        if builds is not None:
            names += ["dashboard_ctest.log", "dashboard_recheck.log", "dashboard_final_ctest.log", "AdaptiveCoreDemo.exe",
                      "AdaptiveCoreResearchPilot.exe"]
        for name in names:
            path = root / area / name
            if path.is_file():
                files[path.relative_to(ROOT).as_posix()] = path
    default_extras = ("configs/binary_cost_calibration.txt", "configs/binary_adaptation_study.json",
                 "configs/three_cost_calibration.txt", "configs/three_adaptation_study.json",
                 "docs/COST_AWARE_MIGRATION_CONTROLLER.md", "docs/COST_AWARE_MIGRATION_RESULTS.md",
                 "docs/THREE_BACKEND_ADAPTATION.md", "docs/THREE_BACKEND_ADAPTATION_RESULTS.md",
                 "docs/figures/three_adaptation_cumulative_response_ms.svg",
                 "docs/figures/three_adaptation_scheduled_window_ops_s.svg",
                 "scripts/plan_adaptation_study.py", "scripts/analyze_adaptation_study.py",
                 "scripts/analyze_optional_study.py", "scripts/run_optional_study.py",
                 "scripts/run_matched_followup.py", "scripts/run_performance_cases.py",
                 "scripts/preserve_adaptation_evidence.py",
                 "build/real_scalability_20261209/datasets/usgs.keys",
                 "build/real_scalability_20261209/datasets/characterization.json")
    for extra in default_extras if not extras else extras:
        path = (ROOT / extra).resolve()
        require(path.is_relative_to(ROOT) and path.is_file(), f"Missing or out-of-scope evidence: {extra}")
        files[path.relative_to(ROOT).as_posix()] = path
    total = sum(path.stat().st_size for path in files.values())
    free = shutil.disk_usage(destination.parent).free
    require(free >= total + 64 * 2**20, "Insufficient free space for local evidence copy")
    destination.mkdir()
    index = destination / "SHA256_INVENTORY.csv"
    with index.open("x", encoding="utf-8", newline="") as stream:
        writer = csv.writer(stream)
        writer.writerow(["path", "bytes", "sha256"])
        for i, (name, source) in enumerate(files.items(), 1):
            target = destination / name
            target.parent.mkdir(exist_ok=True, parents=True)
            shutil.copy2(source, target)
            expected = digest(source)
            require(digest(target) == expected, f"Copy verification failed: {name}")
            writer.writerow([name, source.stat().st_size, expected])
            if i % 3000 == 0:
                print(f"Verified {i} copies", flush=True)
    receipt = {"files": len(files), "bytes": total, "verified_original_checksums": verified,
               "inventory_sha256": digest(index), "free_bytes_before": free}
    dump(destination / "BACKUP_VERIFICATION.json", receipt)
    print(json.dumps(receipt), flush=True)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    modes = p.add_subparsers(dest="mode", required=True)
    copy = modes.add_parser("copy")
    copy.add_argument("root", type=Path)
    copy.add_argument("destination", type=Path)
    copy.add_argument("--include", action="append", default=[])
    copy.add_argument("--build", action="append")
    historical = modes.add_parser("verify-historical")
    historical.add_argument("workspace_manifest", type=Path)
    historical.add_argument("output", type=Path)
    historical.add_argument("backups", type=Path, nargs="+")
    a = p.parse_args()
    if a.mode == "copy":
        package(a.root.resolve(), a.destination.resolve(), a.include, a.build)
    else:
        verify_historical(a.workspace_manifest, a.backups, a.output)
