"""Run independent detector replay and score alarms against frozen boundaries."""
import argparse
from collections import defaultdict
import json
from pathlib import Path
from statistics import mean
import time

from analyze_optional_study import paired_effect, save_csv
from run_optional_study import ROOT, arguments, digest, dump, git, monitored_run, require, rows


def match(alarms, changes, max_delay):
    unmatched = set(alarms)
    delays = []
    for i, change in enumerate(changes):
        end = min(change + max_delay + 1, changes[i + 1] if i + 1 < len(changes) else float("inf"))
        hits = [alarm for alarm in unmatched if change <= alarm < end]
        if hits:
            first = min(hits)
            delays.append(first - change)
            unmatched.remove(first)
    return delays, len(unmatched), len(changes) - len(delays)


def replay(manifest, build, output):
    spec = json.loads(manifest.read_text(encoding="utf-8"))
    exe = (build / "AdaptiveCoreResearchPilot.exe").resolve()
    require(digest(exe) == spec["executable_sha256"], "Detector executable mismatch")
    require(git("rev-parse", "HEAD") == spec["source_commit"] and
            all(digest(ROOT / name) == sha for name, sha in spec["source_files"].items()), "Detector source mismatch")
    output.mkdir(parents=True, exist_ok=False)
    budget = spec["detector_budget"]
    started, raw = time.monotonic(), 0
    records, groups = [], defaultdict(list)
    with (output / "ledger.jsonl").open("x", encoding="utf-8") as ledger:
        for case in spec["detector_cases"]:
            path = output / (case["id"] + ".csv")
            require(time.monotonic() - started + budget["job_timeout_seconds"] < budget["wall_seconds"] and
                    raw + 256 * 1024 <= budget["raw_bytes"], "Detector replay budget exhausted")
            before = time.monotonic()
            with path.open("x", encoding="utf-8") as stream:
                code = monitored_run([str(exe), *arguments(case)], stream, budget)
            raw += path.stat().st_size
            ledger.write(json.dumps({"case": case, "exit": code, "sha256": digest(path),
                                     "wall_seconds": time.monotonic() - before}) + "\n")
            ledger.flush()
            require(code == 0, f"Detector replay failed: {case['id']}")
            windows = rows(path)
            step = spec["detector_rule"]["window"]
            require([int(r["Operation"]) for r in windows] == list(range(step, case["options"]["operations"] + 1, step)),
                    "Detector replay lost observations")
            for arm, label, ns in (("fixed", "FixedAlarm", "FixedNs"), ("drift", "DriftAlarm", "DriftNs")):
                alarms = [int(r["Operation"]) for r in windows if r[label] == "true"]
                delays, false, missed = match(alarms, case["changes"], spec["detector_rule"]["max_delay_operations"])
                entered = case["options"]["drift-enter-bps"]
                result = {"cell": case["cell"], "seed": case["seed"], "enter_bps": entered, "arm": arm,
                          "hits": len(delays), "false": false, "missed": missed, "delays_ops": ":".join(map(str, delays)),
                          "delay_ops": mean(delays) if delays else None,
                          "compute_ns_per_op": sum(int(r[ns]) for r in windows) / (len(windows) * step)}
                records.append(result)
                groups[case["cell"], entered, arm].append(result)
    aggregate, pairs = [], []
    for (cell, entered, arm), group in groups.items():
        hits, false, missed = (sum(r[m] for r in group) for m in ("hits", "false", "missed"))
        delays = [int(d) for r in group for d in r["delays_ops"].split(":") if d]
        aggregate.append({"cell": cell, "enter_bps": entered, "arm": arm, "seeds": len(group), "hits": hits,
                          "false": false, "missed": missed, "precision": hits / (hits + false) if hits + false else None,
                          "recall": hits / (hits + missed) if hits + missed else None,
                          "mean_delay_ops": mean(delays) if delays else None,
                          "mean_compute_ns_per_op": mean(r["compute_ns_per_op"] for r in group)})
        if arm == "drift":
            fixed = {r["seed"]: r for r in groups[cell, entered, "fixed"]}
            for metric in ("false", "missed", "hits", "compute_ns_per_op", "delay_ops"):
                diffs = [r[metric] - fixed[r["seed"]][metric] for r in group
                         if r[metric] is not None and fixed[r["seed"]][metric] is not None]
                if diffs:
                    pairs.append({"cell": cell, "enter_bps": entered, "metric": metric, **paired_effect(diffs)})
    save_csv(output / "per_trace.csv", records)
    save_csv(output / "detection_summary.csv", aggregate)
    save_csv(output / "paired_detection.csv", pairs)
    dump(output / "execution.json", {"jobs": len(spec["detector_cases"]), "wall_seconds": time.monotonic() - started,
                                    "raw_bytes": raw, "manifest_sha256": digest(manifest)})
    with (output / "SHA256SUMS.txt").open("x", encoding="utf-8") as inventory:
        for path in sorted(output.iterdir()):
            if path.name != "SHA256SUMS.txt":
                inventory.write(f"{digest(path)}  {path.name}\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("manifest", "build", "output"):
        parser.add_argument(arg, type=Path)
    a = parser.parse_args()
    replay(a.manifest, a.build, a.output)
