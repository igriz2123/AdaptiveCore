"""Copy and verify the two additional research campaigns in a fresh local directory."""
import argparse
import csv
import json
from pathlib import Path
import shutil

from run_optional_study import ROOT, digest, dump, require


AREAS = ("datasets", "real_preflight", "real_final", "real_analysis", "scale_preflight",
         "scale_reproduction", "scale_confirm", "scale_final", "scale_analysis")
TRACKED = ("configs/real_world_dataset_study.json", "configs/scalability_study.json",
           "docs/REAL_WORLD_DATASET_RESULTS.md", "docs/SCALABILITY_EVALUATION_RESULTS.md",
           "scripts/prepare_real_keys.py", "scripts/plan_real_dataset_study.py",
           "scripts/plan_scalability_study.py", "scripts/analyze_scalability.py",
           "scripts/run_optional_study.py", "scripts/analyze_optional_study.py")


def inventory(data):
    files = {}
    for area in AREAS:
        folder = data / area
        require(folder.is_dir(), "Missing evidence " + area)
        for p in folder.rglob("*"):
            if p.is_file():
                require(not p.is_symlink(), "Unexpected symlink")
                files[p.relative_to(ROOT).as_posix()] = p
    for p in data.iterdir():
        if p.is_file():
            files[p.relative_to(ROOT).as_posix()] = p
    for relative in TRACKED:
        files[relative] = ROOT / relative
    for profile in ("real_release", "scale_release_on"):
        for name in ("AdaptiveCoreResearchPilot.exe", "CMakeCache.txt"):
            p = data / profile / name
            files[p.relative_to(ROOT).as_posix()] = p
    return files


def study_checks(data):
    checked = 0
    for area in AREAS:
        folder = data / area
        sums = folder / "SHA256SUMS.txt"
        if not sums.exists():
            continue
        for line in sums.read_text(encoding="utf-8").splitlines():
            expected, name = line.split("  ", 1)
            path = (folder / name).resolve()
            require(path.is_relative_to(folder.resolve()) and digest(path) == expected, f"Checksum mismatch: {path}")
            checked += 1
    return checked


def main():
    args = argparse.ArgumentParser(description=__doc__)
    args.add_argument("study_root", type=Path)
    args.add_argument("destination", type=Path)
    a = args.parse_args()
    data, destination = a.study_root.resolve(), a.destination.resolve()
    require(not destination.is_relative_to(ROOT) and not destination.exists(), "Use a fresh directory outside repository")
    files = inventory(data)
    size = sum(p.stat().st_size for p in files.values())
    free = shutil.disk_usage(destination.parent).free
    require(free >= size + 128 * 2**20, f"Backup needs {size} bytes plus inventory space, {free} bytes available")
    checked = study_checks(data)
    destination.mkdir()
    count = 0
    with (destination / "SHA256_INVENTORY.csv").open("x", newline="", encoding="utf-8") as stream:
        writer = csv.writer(stream)
        writer.writerow(["path", "bytes", "sha256"])
        for name, source in sorted(files.items()):
            target = destination / name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(source, target)
            original, copy = digest(source), digest(target)
            require(original == copy and source.stat().st_size == target.stat().st_size, f"Copy verification failed: {name}")
            writer.writerow([name, source.stat().st_size, original])
            count += 1
            if count % 5000 == 0:
                print(f"Verified {count} copied files", flush=True)
    receipt = {"verified_files": count, "verified_bytes": size, "existing_study_checksums_verified": checked,
               "free_bytes_before": free, "inventory_sha256": digest(destination / "SHA256_INVENTORY.csv")}
    dump(destination / "BACKUP_VERIFICATION.json", receipt)
    print(json.dumps(receipt), flush=True)


if __name__ == "__main__":
    main()
