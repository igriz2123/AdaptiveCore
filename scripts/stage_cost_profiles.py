"""Fit directional stage profiles on confirmation seeds and validate on frozen held-out jobs."""
import argparse
from collections import defaultdict
import json
from pathlib import Path
from statistics import median

from analyze_optional_study import paired_effect, save_csv
from run_optional_study import digest, dump, require, rows


FIELDS = ("SnapshotNs", "BuildNs", "ActiveReplayNs", "CatchupWallNs", "ModelPrepareNs",
          "CutoverNs", "ReaderDrainNs", "ReclamationNs", "MigrationTotalNs")


def measured(run):
    ledger = [json.loads(line) for line in (run / "ledger.jsonl").read_text().splitlines()]
    manifest = json.loads((run / "manifest.json").read_text())
    require(len(ledger) == manifest["expected_jobs"] and not any("error" in r for r in ledger), "Invalid input")
    for receipt in ledger:
        case = receipt["case"]
        migration, = rows(run / "jobs" / case["id"] / "performance_migrations.csv")
        require(migration["State"] == "Completed", f"Unpublished stage profile: {case['id']}")
        yield case, {field: int(migration[field]) if migration.get(field) else None for field in FIELDS}


def fit(raw, table):
    groups = defaultdict(list)
    for case, measures in measured(raw):
        groups[case["cell"], case["options"]["initial-size"]].append(measures)
    require(len(groups) == 6 and all(len(group) == 2 for group in groups.values()), "Six two-seed profiles required")
    with table.open("x", encoding="utf-8", newline="\n") as stream:
        stream.write("# source target entries " + " ".join(FIELDS) + "\n")
        for (edge, entries), group in sorted(groups.items()):
            values = [median([m[f] for m in group]) if all(m[f] is not None for m in group) else None for f in FIELDS]
            stream.write(f"{edge.replace('-', ' ')} {entries} " + " ".join(str(v) if v is not None else "NA" for v in values) + "\n")


def validate(raw, table, output):
    output.mkdir(exist_ok=False)
    profiles = {}
    for line in table.read_text().splitlines():
        if line.startswith("#"):
            continue
        source, target, size, *values = line.split()
        profiles[f"{source}-{target}", int(size)] = dict(zip(FIELDS, (None if v == "NA" else float(v) for v in values)))
    errors, groups = [], defaultdict(list)
    for case, observed in measured(raw):
        edge = case["cell"]
        predicted = profiles[edge, case["options"]["initial-size"]]
        for field in FIELDS:
            if predicted[field] is None or observed[field] is None:
                errors.append({"edge": edge, "seed": case["seed"], "stage": field, "coverage": "unavailable"})
                continue
            error = (predicted[field] - observed[field]) / 1e6
            errors.append({"edge": edge, "seed": case["seed"], "stage": field, "coverage": "observed",
                           "error_ms": error, "observed_ns": observed[field], "predicted_ns": predicted[field]})
            groups[edge, field].append(error)
    save_csv(output / "per_job.csv", errors)
    save_csv(output / "heldout_errors.csv", [{"edge": edge, "stage": field,
             "median_absolute_error_ms": median(abs(x) for x in sample), **paired_effect(sample)}
             for (edge, field), sample in groups.items()])
    dump(output / "provenance.json", {"manifest": digest(raw / "manifest.json"), "profile": digest(table),
                                      "raw_inventory": digest(raw / "SHA256SUMS.txt")})
    with (output / "SHA256SUMS.txt").open("x", encoding="utf-8") as stream:
        for path in sorted(output.iterdir()):
            if path.name != "SHA256SUMS.txt":
                stream.write(f"{digest(path)}  {path.name}\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("raw", type=Path)
    parser.add_argument("table", type=Path)
    parser.add_argument("--validate-to", type=Path)
    args = parser.parse_args()
    if args.validate_to:
        validate(args.raw, args.table, args.validate_to)
    else:
        fit(args.raw, args.table)
