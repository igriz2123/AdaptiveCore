"""Inventory, verify and optionally copy the frozen AdaptiveCore evidence locally."""
import argparse
from collections import Counter
import csv
import hashlib
import json
from pathlib import Path
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[1]
PRIMARY = Path("build/primary_sweep_fe6e238")
MATCHED = Path("build/matched_followup_eval")
PRESSURE = Path("build/g5_eval")
PREFLIGHT = Path("build/g5_pressure_20261209")
GATE = Path("build/launch_gate_20261026_fe6e238")
DECK_NAME = Path("specification/AdaptiveCore_First_Review.pptx")
LITERATURE = Path("AdaptiveCore_Literature_Audit_Report.docx")


def load(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def relative(value):
    path = Path(value.replace("\\", "/"))
    if path.is_absolute() or path.anchor or ".." in path.parts:
        raise ValueError(f"Unsafe inventory path {value}")
    return path


def add_manifest(checks, family, base, rows):
    for filename, expected in rows.items():
        checks.append((family, base/relative(filename), expected))


def existing_checks(root):
    checks = []
    for family, base, file, column in (
        ("primary raw",PRIMARY,PRIMARY/"raw_artifact_inventory_verified.csv","relative_path"),
        ("matched raw",MATCHED/"full",MATCHED/"analysis/raw_checksums.csv","file"),
        ("pressure raw",PRESSURE/"full",PRESSURE/"analysis/raw_checksums.csv","path"),
    ):
        with (root/file).open(encoding="utf-8", newline="") as stream:
            add_manifest(checks,family,base,{r[column]:r["sha256"] for r in csv.DictReader(stream)})
    for family, base, file in (
        ("primary aggregation",PRIMARY,PRIMARY/"aggregation_artifact_checksums.json"),
        ("primary analysis",PRIMARY/"analysis_20261026",PRIMARY/"analysis_20261026/analysis_checksums.json"),
        ("pressure calibration",PREFLIGHT,PREFLIGHT/"calibration_checksums.json"),
    ):
        add_manifest(checks,family,base,load(root/file))
    for base,index_key in ((MATCHED,"sha256"),(PRESSURE,"files")):
        data = load(root/base/"analysis/output_checksums.json")
        add_manifest(checks,f"{base.name} analysis",base/"analysis",data[index_key])
        add_manifest(checks,f"{base.name} analysis sources",Path(),data["sources"] | data.get("interpretation",{}))
    protected = load(root/PREFLIGHT/"protected_before.json")
    add_manifest(checks,"prior protected files",Path(),{p:r["sha256"] for p,r in protected.items()})
    historical_gate = load(root/PRIMARY/"frozen_state_preflight.json")
    checks.append(("historical launcher",GATE/"launch_frozen.py",historical_gate["launcher_sha256"]))
    for label, base, metadata, keys, executable_paths in (
        ("primary",PRIMARY,"launch_metadata.json",("manifest_sha256","binary_sha256"),
         [Path("build/AdaptiveCoreResearchPilot.exe")]),
        ("matched",MATCHED/"full","launch.json",("manifest_sha256",),
         [MATCHED/"release/AdaptiveCorePerformanceExperiment.exe", MATCHED/"release/AdaptiveCoreMatchedExperiment.exe"]),
        ("pressure",PRESSURE/"full","launch.json",("manifest_sha256","executable_sha256"),
         [PRESSURE/"release/AdaptiveCoreResearchPilot.exe"]),
    ):
        data=load(root/base/metadata)
        manifest=base/("frozen_manifest.json" if label=="primary" else "manifest.json")
        checks.append((f"{label} launch provenance",manifest,data[keys[0]]))
        expected = ([data[keys[1]]] if len(keys)==2 else
                    [data["executables"][name]["sha256"] for name in ("performance","checked")])
        checks.extend((f"{label} launch provenance",p,h) for p,h in zip(executable_paths,expected))
    return protected, checks


def inventory(root, deck):
    protected, checks = existing_checks(root)
    tracked = {relative(p) for p in subprocess.check_output(
        ["git","ls-files","-z"],cwd=root).decode("utf-8").split("\0") if p}
    names = tracked | {relative(p) for p in protected} | {p for _,p,_ in checks}
    for base in (PRIMARY,GATE,MATCHED/"full",MATCHED/"analysis",MATCHED/"preflight",PRESSURE/"full",
                 PRESSURE/"analysis",PRESSURE/"calibration"):
        names.update(p.relative_to(root) for p in (root/base).rglob("*") if p.is_file())
    for base in (MATCHED,PRESSURE,PREFLIGHT,Path("build/matched_followup_20261209"),
                 Path("build/official_migration_20261208")):
        names.update(p.relative_to(root) for p in (root/base).iterdir() if p.is_file())
    for base in (MATCHED/"release",PRESSURE/"release",PREFLIGHT/"debug",PREFLIGHT/"release",
                 *(Path("build/official_migration_20261208")/m for m in
                   ("debug_off","debug_on","release_off","release_on"))):
        for pattern in ("CMakeCache.txt","ctest*.log","Testing/Temporary/LastTest.log","*MigrationBackendTests.exe",
                        "OfficialDynamicPGMIndexTests.exe"):
            names.update(p.relative_to(root) for p in (root/base).glob(pattern) if p.is_file())
    names.update((Path("build/CMakeCache.txt"),LITERATURE))
    sources = {name:root/name for name in names}
    sources[DECK_NAME]=deck
    rows = {}
    missing = []
    for name,path in sorted(sources.items()):
        if not path.is_file():
            missing.append(name.as_posix())
            continue
        rows[name] = {"path":name.as_posix(),"bytes":path.stat().st_size,"sha256":digest(path),
                      "git_status":"tracked" if name in tracked else "local-only"}
    checks.append(("approved specification",DECK_NAME,"6360b094f736b29fae7a6c21ceb065780caa512dfd351e8f5c22881f3ac8c23f"))
    mismatches = [{"family":f,"path":p.as_posix(),"expected":h,"actual":rows.get(p,{}).get("sha256")}
                  for f,p,h in checks if rows.get(p,{}).get("sha256") != h]
    return sources, rows, {"files":len(rows),"bytes":sum(x["bytes"] for x in rows.values()),
                          "by_git_status":dict(Counter(x["git_status"] for x in rows.values())),
                          "existing_check_counts":dict(Counter(f for f,_,_ in checks)),
                          "missing":missing,"mismatches":mismatches}


def save_inventory(directory, rows, summary):
    directory.mkdir(parents=True,exist_ok=True)
    with (directory/"SHA256_INVENTORY.csv").open("x",encoding="utf-8",newline="") as f:
        writer=csv.DictWriter(f,fieldnames=("path","bytes","sha256","git_status"))
        writer.writeheader()
        writer.writerows(rows.values())
    (directory/"INVENTORY_SUMMARY.json").write_text(json.dumps(summary,indent=2)+"\n",encoding="utf-8")


def verify_backup(destination):
    with (destination/"SHA256_INVENTORY.csv").open(encoding="utf-8",newline="") as f:
        rows=list(csv.DictReader(f))
    paths={relative(row["path"]) for row in rows}
    if len(paths)!=len(rows):
        raise ValueError("Duplicate backup inventory paths")
    receipt = destination/"BACKUP_VERIFICATION.json"
    if receipt.exists() and load(receipt)["inventory_sha256"] != digest(destination/"SHA256_INVENTORY.csv"):
        raise ValueError("Backup inventory differs from its verification receipt")
    for row in rows:
        path=destination/relative(row["path"])
        if not path.is_file() or path.stat().st_size!=int(row["bytes"]) or digest(path)!=row["sha256"]:
            raise ValueError(f"Backup verification failed for {path}")
    print(f"Verified {len(rows)} files and {sum(int(r['bytes']) for r in rows)} bytes.",flush=True)


def backup(root, destination, sources, rows, summary):
    if destination.is_relative_to(root) or destination.exists():
        raise ValueError("Use a fresh local destination outside the repository")
    free=shutil.disk_usage(destination.parent).free
    summary["destination_free_bytes_before_copy"]=free
    if free < summary["bytes"]+64*2**20:
        raise OSError(f"Need {summary['bytes']} payload bytes plus 64 MiB filesystem headroom. Available {free}.")
    destination.mkdir()
    for name in rows:
        target=destination/name
        target.parent.mkdir(parents=True,exist_ok=True)
        shutil.copy2(sources[name],target)
    bundle=Path("provenance/AdaptiveCore.bundle")
    path=destination/bundle
    path.parent.mkdir()
    subprocess.run(["git","bundle","create",str(path),"HEAD","--branches","--tags"],cwd=root,check=True)
    subprocess.run(["git","bundle","verify",str(path)],cwd=root,check=True)
    packaged = {**rows,bundle:{"path":bundle.as_posix(),"bytes":path.stat().st_size,
                              "sha256":digest(path),"git_status":"backup-generated"}}
    packaged_summary = {**summary, "files":len(packaged), "bytes":sum(x["bytes"] for x in packaged.values()),
                        "by_git_status":dict(Counter(x["git_status"] for x in packaged.values()))}
    save_inventory(destination,packaged,packaged_summary)
    verify_backup(destination)
    (destination/"BACKUP_VERIFICATION.json").write_text(json.dumps({
        "verified_payload_files":len(packaged),"verified_payload_bytes":sum(x["bytes"] for x in packaged.values()),
        "inventory_sha256":digest(destination/"SHA256_INVENTORY.csv"),
        "source_checkout":subprocess.check_output(["git","rev-parse","HEAD"],cwd=root,text=True).strip(),
        "issues":[]},indent=2)+"\n",encoding="utf-8")


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--deck",type=Path)
    parser.add_argument("--inventory-output",type=Path)
    parser.add_argument("--destination",type=Path)
    parser.add_argument("--verify-backup",type=Path)
    args=parser.parse_args()
    if args.verify_backup:
        verify_backup(args.verify_backup.resolve())
        return
    if not args.deck or not args.inventory_output:
        parser.error("Inventory requires --deck and --inventory-output")
    sources,rows,result=inventory(ROOT,args.deck.resolve())
    save_inventory(args.inventory_output.resolve(),rows,result)
    print(json.dumps(result,indent=2),flush=True)
    if result["missing"] or result["mismatches"]:
        raise SystemExit("Resolve missing files or existing checksum mismatches before backup")
    if args.destination:
        backup(ROOT,args.destination.resolve(),sources,rows,result)


if __name__=="__main__":
    main()
