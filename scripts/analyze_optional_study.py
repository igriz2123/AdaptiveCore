"""Summarize independent seed blocks and generate vector figures without extra dependencies."""
import argparse
from collections import Counter, defaultdict
import csv
from html import escape
import itertools
import json
import math
from pathlib import Path
import random
from statistics import mean, median, quantiles

from run_optional_study import digest, dump, require, rows


def optional_number(row, field, scale=1):
    value = row.get(field)
    return float(value) / scale if value else None


def save_csv(path, records):
    fields = list(dict.fromkeys(key for record in records for key in record))
    with path.open("x", encoding="utf-8", newline="") as stream:
        writer = csv.DictWriter(stream, fields)
        writer.writeheader()
        writer.writerows(records)


def percentages(source):
    values = sorted(source)
    return {f"p{p}": values[math.ceil(p / 100 * len(values)) - 1] for p in (50, 95, 99)}


def interval_binomial(success, size):
    def bound(target, increasing):
        lo, hi = 0., 1.
        for _ in range(56):
            mid = (lo + hi) / 2
            probability = sum(math.comb(size, k) * mid**k * (1 - mid)**(size-k)
                              for k in (range(success, size+1) if increasing else range(success+1)))
            if (probability < target) == increasing:
                lo = mid
            else:
                hi = mid
        return (lo + hi) / 2
    return (bound(.025, True) if success else 0, bound(.025, False) if success < size else 1)


def paired_effect(differences):
    if not differences:
        return {"pairs": 0}
    result = {"pairs": len(differences), "mean_difference": mean(differences), "median_difference": median(differences)}
    if len(differences) > 1:
        rng = random.Random(10941)
        samples = [math.fsum(rng.choices(differences, k=len(differences))) / len(differences) for _ in range(10000)]
        cuts = quantiles(samples, n=40, method="inclusive")
        def sign_p():
            positive = sum(x > 0 for x in differences)
            negative = sum(x < 0 for x in differences)
            size = positive + negative
            return min(1., 2 * sum(math.comb(size, i) for i in range(min(positive, negative) + 1)) / 2**size)
        result.update(ci95_low=cuts[0], ci95_high=cuts[-1], exact_sign_p=sign_p())
    return result


def read_job(raw, receipt):
    case = receipt["case"]
    path = raw / "jobs" / case["id"]
    row = {"id": case["id"], "cell": case["cell"], "arm": case["arm"], "seed": case["seed"],
           "timing_eligible": receipt["scheduler_eligible"], "dispatch_p99_ms": receipt["dispatch_p99_ns"] / 1e6}
    operations = rows(path / "performance_operations.csv")
    for kind, source in (("response", "ResponseLatencyNs"), ("service", "ServiceLatencyNs")):
        for percentile, value in percentages(int(op[source]) for op in operations).items():
            row[f"{kind}_{percentile}_ms"] = value / 1e6
        by_kind = defaultdict(list)
        for op in operations:
            if op.get("OperationKind"):
                by_kind[op["OperationKind"]].append(int(op[source]))
        for operation, values in by_kind.items():
            for percentile, value in percentages(values).items():
                row[f"{operation}_{kind}_{percentile}_ms"] = value / 1e6
    row.update(scheduled_window_ops_s=receipt["scheduled_window_ops_s"], drain_ops_s=receipt["drain_ops_s"])
    run, = rows(path / "performance_run.csv")
    proof_path = path / "backend_comparison.csv"
    proof = rows(proof_path)[0] if proof_path.is_file() else {}
    row.update(process_cpu_ms=optional_number(run, "ProcessCpuTotalMs"),
               foreground_cpu_ms=optional_number(run, "ForegroundCpuTotalMs"),
               process_peak_mib=optional_number(run, "PeakWorkingSetBytes", 2**20),
               process_end_private_mib=optional_number(run, "PrivateCommitEndBytes", 2**20),
               backend_initial_model_mib=optional_number(proof, "InitialBackendModelBytes", 2**20),
               backend_final_model_mib=optional_number(proof, "FinalBackendModelBytes", 2**20),
               backend_final_index_structure_mib=optional_number(proof, "FinalBackendIndexStructureBytes", 2**20),
               fixed_pgm_foreground_rebuilds=optional_number(run, "FixedPgmForegroundRebuilds"))
    migration = rows(path / "performance_migrations.csv")
    transitions = rows(path / "followup_transitions.csv")
    row.update(outcome=receipt["first_terminal"], first_controller_cancel=receipt["first_cancelled"],
               first_published=receipt["first_published"], reversal_observed=bool(receipt["reversal"]),
               reversal_state=(receipt["reversal"] or {}).get("ObservedMigrationState"),
               restart_attempts=max(0, receipt["transitions"] - 1),
               restart_publications=sum(event["CutoverCommitted"] == "true" for event in transitions[1:]))
    if migration:
        event = migration[0]
        first = transitions[0]
        first_cancelled = row["first_controller_cancel"]
        for field in ("SnapshotNs", "BuildNs", "ActiveReplayNs", "CatchupWallNs", "ModelPrepareNs", "CutoverNs",
                      "MigrationTotalNs", "GateWaitNs", "ReaderDrainNs", "ReclamationNs"):
            row[field[:-2] + "_ms"] = optional_number(event, field, 1e6)
        if event["State"] == "Completed":
            deadline = case["operations"] * 10**9 // int(case["options"]["rate"])
            cutoff = int(event["PublicationObservedUpperBoundNs"])
            lower = int(event["ReadyObservedNs"])
            row["convergence"] = ("DURING_OFFER" if cutoff and cutoff < deadline else
                                  "AFTER_OFFER" if lower >= deadline else "BOUNDARY_UNRESOLVED")
            last_write = int(run["LastSuccessfulMutationReturnNs"])
            row["write_convergence"] = ("NO_WRITES" if not last_write else
                                        "DURING_WRITES" if cutoff and cutoff < last_write else
                                        "AFTER_WRITES" if lower >= last_write else "BOUNDARY_UNRESOLVED")
        elif event["State"] == "Cancelled":
            row["convergence"] = "CANCELLED"
            row["write_convergence"] = "CANCELLED"
        row.update(first_reason=event["Reason"], max_lag=optional_number(event, "MaximumObservedSequenceLag"),
                   max_pending=optional_number(event, "MaximumPendingEntries"),
                   applied=optional_number(event, "ReplayedMutations"),
                   candidate_rebuilds=optional_number(event, "CandidatePgmRebuildCount"),
                   cleanup_ms=optional_number(first, "CancellationToTerminalCleanupNs", 1e6) if first_cancelled else None,
                   discarded_construction=optional_number(first, "DiscardedConstructionCheckpointEntries") if first_cancelled else None,
                   discarded_replay=optional_number(first, "DiscardedAppliedReplayMutations") if first_cancelled else None)
    return row


def chart(path, title, xlabel, entries):
    """Horizontal paired estimates with bootstrap intervals in an editable SVG."""
    require(entries, "No entries for plot")
    width, left, right = 900, 352, 840
    height = 120 + 39 * len(entries)
    lo = min(0, *(row["ci95_low"] for row in entries))
    hi = max(0, *(row["ci95_high"] for row in entries))
    span = hi - lo or 1
    lo, hi = lo - span * .08, hi + span * .08
    def x(value):
        return left + (value - lo) / (hi - lo) * (right - left)
    def text_at(x_pos, y, value, anchor="start", size=14):
        return (f'<text x="{x_pos}" y="{y}" text-anchor="{anchor}" font-family="Arial,sans-serif" '
                f'font-size="{size}" fill="#172636">{escape(str(value))}</text>')
    svg = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" viewBox="0 0 {width} {height}" role="img">',
           '<rect width="100%" height="100%" fill="white"/>', text_at(24, 33, title, size=21)]
    y_end = height - 55
    svg.append(f'<path d="M {x(0)} 52 V {y_end}" stroke="#697685" stroke-dasharray="4 4"/>')
    for index, row in enumerate(entries):
        y = 68 + index * 39
        svg.append(text_at(left - 14, y + 5, f"{row['label']} (n={row['pairs']})", "end", 13))
        svg.append(f'<path d="M {x(row["ci95_low"])} {y} H {x(row["ci95_high"])}" stroke="#146669" stroke-width="3"/>')
        svg.append(f'<circle cx="{x(row["mean_difference"])}" cy="{y}" r="5" fill="#146669"/>')
    for index in range(6):
        tick = lo + (hi - lo) * index / 5
        svg.append(text_at(x(tick), y_end + 18, f"{tick:.3g}", "middle", 12))
    svg.append(text_at((left + right) / 2, height - 12, xlabel, "middle"))
    svg.append("</svg>")
    path.write_text("\n".join(svg) + "\n", encoding="utf-8")


def analyze(raw, output):
    manifest = json.loads((raw / "manifest.json").read_text(encoding="utf-8"))
    receipts = [json.loads(line) for line in (raw / "ledger.jsonl").read_text(encoding="utf-8").splitlines()]
    require([r["case"] for r in receipts] == manifest["cases"][:len(receipts)], "Executed cases differ from manifest")
    output.mkdir(parents=True, exist_ok=False)
    save_csv(output / "validity.csv", [
        {"id": c["id"], "tier": c["tier"], "seed": c["seed"], "arm": c["arm"],
         "outcome_valid": i < len(receipts) and "error" not in receipts[i],
         "timing_eligible": receipts[i].get("scheduler_eligible") if i < len(receipts) else None,
         "fingerprint": receipts[i].get("fingerprint") if i < len(receipts) else None,
         "reason": receipts[i].get("error", "") if i < len(receipts) else "unattempted"}
        for i, c in enumerate(manifest["cases"])])
    jobs = [read_job(raw, receipt) for receipt in receipts
            if "error" not in receipt and receipt["case"]["tier"] == "timed"]
    if not jobs:
        return
    save_csv(output / "per_job.csv", jobs)
    groups = defaultdict(list)
    for job in jobs:
        groups[job["cell"], job["arm"]].append(job)
    summary, outcomes = [], []
    metrics = list(dict.fromkeys(key for job in jobs for key, value in job.items()
                                 if type(value) in (int, float) and key != "seed"))
    for (cell, arm), group in groups.items():
        for metric in metrics:
            for population, sample in (("all", group), ("eligible", [job for job in group if job["timing_eligible"]])):
                values = [r[metric] for r in sample if r.get(metric) is not None]
                if values:
                    summary.append({"cell": cell, "arm": arm, "population": population,
                                    "metric": metric, "n": len(values), "mean": mean(values), "median": median(values)})
        for outcome in ("first_controller_cancel", "first_published", "reversal_observed"):
            k = sum(job[outcome] for job in group)
            lo, hi = interval_binomial(k, len(group))
            outcomes.append({"cell": cell, "arm": arm, "outcome": outcome, "k": k, "n": len(group),
                             "fraction": k/len(group), "ci95_low": lo, "ci95_high": hi})
        for field in ("outcome", "convergence", "write_convergence", "reversal_state", "restart_publications"):
            for value, count in Counter(job.get(field) for job in group).items():
                outcomes.append({"cell": cell, "arm": arm, "outcome": f"{field}={value}", "k": count, "n": len(group)})
    save_csv(output / "arm_statistics.csv", summary)
    save_csv(output / "outcomes.csv", outcomes)
    comparisons = manifest.get("comparisons", [["enabled", "suppressed"]])
    estimates, discordance = [], []
    for cell, (first, second) in itertools.product(dict.fromkeys(job["cell"] for job in jobs), comparisons):
        a = {r["seed"]: r for r in groups[cell, first]}
        b = {r["seed"]: r for r in groups[cell, second]}
        pairs = [(a[seed], b[seed]) for seed in sorted(a.keys() & b.keys())]
        if not pairs:
            continue
        flags = [int(x["first_controller_cancel"]) - int(y["first_controller_cancel"]) for x, y in pairs]
        discordance.append({"cell": cell, "first": first, "second": second,
                            "first_only": flags.count(1), "second_only": flags.count(-1), **paired_effect(flags)})
        for population, sample in (("all", pairs), ("eligible", [(x, y) for x, y in pairs
                                     if x["timing_eligible"] and y["timing_eligible"]])):
            for metric in metrics:
                differences = [x[metric] - y[metric] for x, y in sample
                               if x.get(metric) is not None and y.get(metric) is not None]
                if differences:
                    estimates.append({"cell": cell, "first": first, "second": second,
                                      "population": population, "metric": metric, **paired_effect(differences)})
    save_csv(output / "paired_effects.csv", estimates)
    save_csv(output / "paired_cancellation.csv", discordance)
    for metric, label in (("response_p99_ms", "Foreground response p99 (ms)"),
                          ("scheduled_window_ops_s", "Fixed-window throughput (ops/s)"),
                          ("Build_ms", "Candidate construction (ms)"),
                          ("process_cpu_ms", "Process CPU (ms)"),
                          ("process_peak_mib", "Process peak working set (MiB)")):
        points = [{**row, "label": f"{row['cell']} · {row['first']} − {row['second']}"}
                  for row in estimates if row["metric"] == metric and row["population"] == "eligible"
                  and "ci95_low" in row]
        for start in range(0, len(points), 12):
            suffix = "" if not start else f"_{start // 12 + 1}"
            chart(output / f"{metric}{suffix}.svg", label,
                  "Paired mean difference (95% pointwise bootstrap interval)", points[start:start + 12])
    dump(output / "provenance.json", {"manifest_sha256": digest(raw / "manifest.json"),
         "raw_inventory_sha256": digest(raw / "SHA256SUMS.txt"), "analysis_sha256": digest(Path(__file__)),
         "timed_jobs": len(jobs), "outcome_valid_jobs": sum("error" not in r for r in receipts)})
    with (output / "SHA256SUMS.txt").open("x", encoding="utf-8") as sums:
        for path in sorted(output.iterdir()):
            if path.name != "SHA256SUMS.txt":
                sums.write(f"{digest(path)}  {path.name}\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("raw", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    analyze(args.raw, args.output)
