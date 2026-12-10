"""Prepare isolated calibration, preflight and frozen adaptation plans."""
import argparse
from itertools import permutations
import json
import math
from pathlib import Path
from statistics import median
import subprocess

from run_optional_study import ROOT, arguments, digest, dump, git, require, rows

LABEL = {"bplus": "BPlusTree", "pgm": "PGM", "official": "OfficialDynamicPGM"}
READ = (9000, 500, 500)
WRITE = (4500, 1500, 4000)
POINT = (10000, 0, 0)
RANGE = (3000, 6500, 500)


def definitions():
    return [
        ("stable", 768, 8000, False, [(1536, POINT)]),
        ("long", 768, 8000, False, [(256, WRITE), (1280, POINT)]),
        ("brief", 768, 8000, False, [(576, WRITE), (192, POINT), (768, WRITE)]),
        ("reversals", 768, 8000, False, [(256, mix) for mix in (POINT, WRITE, POINT, WRITE, POINT, WRITE)]),
        ("pressure", 2048, 16000, True, [(256, POINT), (1280, WRITE)]),
    ]


def three_definitions():
    return [
        ("stable", 768, 8000, False, [(1024, POINT)]),
        ("long", 768, 8000, False, [(256, WRITE), (768, POINT)]),
        ("brief", 768, 8000, False, [(384, WRITE), (128, READ), (512, WRITE)]),
        ("pressure", 2048, 16000, True, [(256, POINT), (768, WRITE)]),
        ("real-ranges-reversals", 768, 8000, True, [(256, mix) for mix in (POINT, RANGE, READ, RANGE)],
         "build/real_scalability_20261209/datasets/usgs.keys"),
    ]


def make_case(cell, seed, arm, tier="timed", table=None):
    name, size, rate, hot, phases = cell[:5]
    initial, target = "bplus", None
    if arm.startswith("fixed-"):
        initial = arm.removeprefix("fixed-")
        backend, control = initial, "manual"
    elif arm.startswith("edge-"):
        initial, target = arm.removeprefix("edge-").split("-")
        backend, control = "online", "manual"
    else:
        backend, control = "online", {"legacy": "legacy", "cost-binary": "cost", "cost-three": "cost-three"}[arm]
    count = sum(n for n, _ in phases)
    opts = {"backend": backend, "initial": initial, "initial-size": size, "operations": count,
            "phases": ";".join(":".join(map(str, (length, *mix))) for length, mix in phases),
            "rate": rate, "seed": seed, "profile": "full", "spin-us": 50, "window-ms": 10,
            "backend-comparison": "true", "checked-replies": str(tier == "checked").lower(),
            "key-selection": "hot" if hot else "uniform", "controller-window": 64,
            "persistent-windows": 2, "cooldown-windows": 2, "deadline-ms": 30000}
    if len(cell) == 6 and cell[5]:
        opts.update({"key-file": cell[5], "inserts-bps": 0, "deletes-bps": 0,
                     "reads-bps": 6000, "overwrites-bps": 4000})
    if backend == "online":
        opts["control"] = control
    if target:
        opts.update(target=target, **{"start-id": 193})
    if control.startswith("cost"):
        opts["cost-table"] = table.as_posix()
    generator = ("ResearchDataset" if len(cell) == 6 and cell[5] else "Research") + (
        "HotKeysV1" if len(cell) == 6 and cell[5] and hot else "UniformKeysV1" if len(cell) == 6 and cell[5]
        else "HotOwnedKeysV1" if hot else "UniformOwnedKeysV1")
    return {"id": f"{name}-{seed}-{tier}-{arm}", "cell": name, "seed": seed, "tier": tier, "arm": arm,
            "initial": LABEL[initial], "target": LABEL[target] if target else None, "generator": generator,
            "backend": {"bplus": "FixedBPlusTree", "pgm": "FixedPGM", "official": "FixedOfficialDynamicPGM",
                        "online": "OnlineAdaptiveIndex"}[backend],
            "control": "NotApplicable" if backend != "online" else {"manual": "ManualTarget",
                "legacy": "ControllerCancellationEnabled", "cost": "CostAware", "cost-three": "CostAwareThree"}[control],
            "operations": count, "scheduler_p99_limit_ns": 1_000_000, "options": opts}


def calibrate(raw, output, supplemental=None):
    ledger = [(directory, json.loads(line)) for directory in ([raw, supplemental] if supplemental else [raw])
              for line in (directory / "ledger.jsonl").read_text().splitlines()]
    require(ledger and all("error" not in r for _, r in ledger), "Incomplete calibration")
    service, edges = {}, {}
    with output.open("x", encoding="utf-8", newline="\n") as f:
        f.write("# Service rows use ns, uncertainty half-width in ns, and sample counts.\n"
                "# Edge rows use ns/entry, ns/entry, ns/mutation, overhead ns, reserved bytes/entry.\n")
        for directory, r in ledger:
            case = r["case"]
            opts = case["options"]
            path = directory / "jobs" / case["id"]
            arm, n = case["arm"], opts["initial-size"]
            if arm.startswith("fixed-"):
                kind = 2 if "readonly" in case["cell"] else int("write" in case["cell"])
                group = service.setdefault((arm.removeprefix("fixed-"), kind, n), [])
                ops = rows(path / "performance_operations.csv")
                values = []
                for category in ("point", "range", "overwrite", "delete"):
                    ns = [int(op["ServiceLatencyNs"]) for op in ops if op["OperationKind"] == category]
                    values.append((sum(ns) / len(ns) if ns else 0, len(ns)))
                group.append(values)
            else:
                event, = rows(path / "performance_migrations.csv")
                require(event["State"] == "Completed", "Transition calibration requires publication")
                def value(field):
                    return float(event[field] or 0)
                snapshot_build = value("SnapshotNs") + value("BuildNs")
                prep = value("ModelPrepareNs")
                replay = value("ActiveReplayNs")
                applied = value("ReplayedMutations")
                residual = max(0, value("MigrationTotalNs") - snapshot_build - prep - replay)
                edges.setdefault((opts["initial"], opts["target"], n), []).append(
                    (snapshot_build / n, prep / n, replay / applied if applied else None, residual))
        for (family, kind, n), measurements in sorted(service.items()):
            out = []
            for i in range(4):
                vals = [row[i][0] for row in measurements if row[i][1]]
                center = median(vals) if vals else 0
                spread = max((abs(v - center) for v in vals), default=0)
                out.extend((center, max(spread, center * .1), sum(row[i][1] for row in measurements)))
            f.write("service " + " ".join(map(str, (family, kind, n, *out))) + "\n")
        for (source, target, n), measurements in sorted(edges.items()):
            replay = [m[2] for m in measurements if m[2] is not None]
            if not replay:
                continue  # Absent evidence does not become free replay.
            estimates = (max(m[0] for m in measurements), max(m[1] for m in measurements),
                         max(replay), max(m[3] for m in measurements), 320)
            f.write("edge " + " ".join(map(str, (source, target, n, *estimates))) + "\n")


def plan(args):
    exe = (args.build / "AdaptiveCoreResearchPilot.exe").resolve()
    three = args.study == "three"
    families = tuple(LABEL) if three else ("bplus", "pgm")
    cells = three_definitions() if three else definitions()
    if args.scope in ("calibration", "readonly"):
        cases = []
        for size in (768, 2048):
            for seed in (10600, 10601, 10602) if three else (10400, 10401, 10402):
                flavors = (("readonly", (9200, 800, 0)),) if args.scope == "readonly" else (("read", READ), ("write", WRITE))
                if three and args.scope == "calibration":
                    flavors += (("readonly", (9200, 800, 0)),)
                for flavor, mix in flavors:
                    cell = (f"cal-{size}-{flavor}", size, 8000, False, [(1024, mix)])
                    cases.extend(make_case(cell, seed, f"fixed-{family}") for family in families)
                    if flavor == "write":
                        cases.extend(make_case(cell, seed, f"edge-{source}-{target}")
                                     for source, target in permutations(families, 2))
    else:
        require(args.table and args.table.is_file(), "Missing calibrated table")
        base = 10700 if three else 10500
        seeds = range(base, base + 20) if args.scope == "final" else (base - 50, base - 49)
        cases = []
        arms = ["legacy", "cost-binary", "fixed-bplus", "fixed-pgm"]
        if three:
            arms = ["legacy", "cost-binary", "cost-three", "fixed-bplus", "fixed-official", "fixed-pgm"]
        for cell in cells:
            for i, seed in enumerate(seeds):
                start = i % len(arms)
                ordered = arms[start:] + arms[:start]
                if (i // len(arms)) % 2:
                    ordered.reverse()
                for tier in ("timed", "checked") if i in (0, 5, 10, 15) else ("timed",):
                    cases.extend(make_case(cell, seed, arm, tier, args.table) for arm in ordered)
    raw_limit = (960 if args.scope == "final" else 160) if three else (720 if args.scope == "final" else 160)
    limits = {"wall_seconds": 280 if args.scope != "final" else 850, "raw_bytes": raw_limit * 2**20,
              "job_timeout_seconds": 12, "max_job_bytes": 8 * 2**20, "peak_working_set_bytes": 384 * 2**20}
    estimates = {}
    if args.scope == "final":
        require(args.confirmation, "Final plan requires preflight")
        ledger = [json.loads(line) for line in args.confirmation.read_text().splitlines()]
        require(len(ledger) == len(cells) * len(arms) * 3 and all("error" not in r for r in ledger),
                "Preflight did not pass")
        estimates = {"seconds": math.ceil(1.5 * sum(r["wall_seconds"] for r in ledger) / len(ledger) * len(cases)),
                     "job_bytes": math.ceil(1.4 * ledger[-1]["cumulative_job_bytes"] / len(ledger) * len(cases)),
                     "preflight_ledger_sha256": digest(args.confirmation)}
        require(estimates["seconds"] < limits["wall_seconds"] and estimates["job_bytes"] < limits["raw_bytes"],
                f"Estimated resources exceed bounds: {estimates}")
    fingerprints = {}
    for c in cases:
        key = (c["cell"], c["seed"])
        if key not in fingerprints:
            fingerprints[key] = subprocess.check_output([str(exe), *arguments(c), "--trace-only", "true"],
                                                        cwd=ROOT, text=True, timeout=4).strip()
        require(fingerprints[key].isdigit(), "Invalid trace fingerprint")
        c["expected_fingerprint"] = fingerprints[key]
    sources = {p.relative_to(ROOT).as_posix(): digest(p) for p in (ROOT / "src").rglob("*") if p.is_file()}
    for path in ("CMakeLists.txt", "scripts/run_optional_study.py", "scripts/plan_adaptation_study.py",
                 "scripts/analyze_adaptation_study.py", "scripts/analyze_optional_study.py",
                 "tests/OnlineMigrationControllerTests.cpp"):
        sources[path] = digest(ROOT / path)
    inputs = {c["options"]["key-file"] for c in cases if "key-file" in c["options"]}
    if args.table:
        inputs.add(args.table.as_posix())
    comparisons = ([["cost-three", other] for other in ("cost-binary", "legacy", "fixed-bplus", "fixed-official", "fixed-pgm")]
                   if three else [["cost-binary", other] for other in ("legacy", "fixed-bplus", "fixed-pgm")])
    primary = "Three-backend minus cost binary" if three else "Cost binary minus legacy"
    dump(args.output, {"study": "three-backend-cost-aware" if three else "binary-cost-aware",
                       "scope": args.scope if args.scope in ("final", "preflight") else "preflight",
                       "source_commit": git("rev-parse", "HEAD"), "source_files": sources, "official_pgm": "ON" if three else "OFF",
                       "executable_sha256": digest(exe), "budget": limits, "estimate": estimates,
                       "input_files": {path: digest(ROOT / path) for path in sorted(inputs)},
                       "expected_jobs": len(cases), "comparisons": comparisons,
                       "primary": primary + " paired cumulative response time and window throughput. "
                                  "95% pointwise percentile bootstrap over matched seeds; dispatch p99 <=1 ms.",
                       "validity": "Retain every outcome-valid run. Check exact once, final state and ordered mutation "
                                   "journal, authoritative family, parity and reclamation; check replies on companion seeds.",
                       "cases": cases})


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("scope", choices=("calibration", "readonly", "preflight", "final", "fit"))
    parser.add_argument("build", type=Path, help="Build directory, or calibration output in fit mode")
    parser.add_argument("output", type=Path)
    parser.add_argument("--table", type=Path)
    parser.add_argument("--confirmation", type=Path)
    parser.add_argument("--supplemental", type=Path)
    parser.add_argument("--study", choices=("binary", "three"), default="binary")
    args = parser.parse_args()
    if args.scope == "fit":
        calibrate(args.build, args.output, args.supplemental)
    else:
        plan(args)
