"""Reduce the frozen scalability study to seed-level statistics and SVG figures."""
import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path
from statistics import mean
from xml.sax.saxutils import escape

from analyze_optional_study import paired_effect, read_job, save_csv
from run_optional_study import digest, dump, require, rows


def figure(path, title, x_label, y_label, groups):
    colors = ["#086788", "#bd5319", "#553998", "#287a33"]
    x_values = sorted({x for values in groups.values() for x, _ in values})
    y_max = max(y for values in groups.values() for _, y in values) * 1.12 or 1
    x_pos = {x: 100 + 575 * i / max(len(x_values) - 1, 1) for i, x in enumerate(x_values)}
    def y_pos(y):
        return 365 - y * 285 / y_max
    def text(x, y, label, size=14):
        return f'<text x="{x}" y="{y}" font-size="{size}">{escape(str(label))}</text>'
    svg = ['<svg xmlns="http://www.w3.org/2000/svg" width="960" height="446" viewBox="0 0 960 446">',
           '<rect width="960" height="446" fill="white"/>', '<g font-family="Arial" fill="#20313b">',
           text(42, 34, title, 22), text(42, 62, y_label), text(350, 423, x_label),
           '<path d="M 100 80 V 365 H 678" fill="none" stroke="#20313b"/>']
    for i in range(6):
        y = i * y_max / 5
        svg.extend([text(27, y_pos(y) + 4, f"{y:,.2g}"),
                    f'<path d="M 100 {y_pos(y)} H 675" stroke="#d9e0e3"/>'])
    for x in x_values:
        svg.append(text(x_pos[x] - 16, 388, f"{x:,}"))
    for n, (arm, values) in enumerate(groups.items()):
        color = colors[n]
        points = " ".join(f"{x_pos[x]},{y_pos(y)}" for x, y in sorted(values))
        svg.append(f'<polyline points="{points}" fill="none" stroke="{color}" stroke-width="2.3"/>')
        for x, y in values:
            svg.append(f'<circle cx="{x_pos[x]}" cy="{y_pos(y)}" r="4.5" fill="{color}"/>')
        svg.append(f'<path d="M 705 {104+n*26} H 728" stroke="{color}" stroke-width="3"/>')
        svg.append(text(738, 109+n*26, arm))
    path.write_text("\n".join(svg + ["</g></svg>"]) + "\n", encoding="utf-8")


def analyze(raw, output):
    manifest = json.loads((raw / "manifest.json").read_text())
    ledger = [json.loads(line) for line in (raw / "ledger.jsonl").read_text().splitlines()]
    require([r["case"] for r in ledger] == manifest["cases"][:len(ledger)], "Manifest order differs")
    output.mkdir(parents=True, exist_ok=False)
    validity, jobs, clients = [], [], []
    for i, case in enumerate(manifest["cases"]):
        r = ledger[i] if i < len(ledger) else {"error": "unattempted"}
        valid = "error" not in r
        validity.append({"id": case["id"], "tier": case["tier"], "valid": valid,
                         "eligible": r.get("scheduler_eligible"), "reason": r.get("error"),
                         "fingerprint": r.get("fingerprint")})
        if not valid or case["tier"] != "timed":
            continue
        result = read_job(raw, r)
        options = case["options"]
        deadline = options["operations"] * 10**9 // options["rate"]
        path = raw / "jobs" / case["id"]
        ops = rows(path / "performance_operations.csv")
        counts = Counter(int(op["Client"]) for op in ops if int(op["CompletionNs"]) < deadline)
        for client in range(options["clients"]):
            clients.append({"id": case["id"], "client": client, "completed_in_window": counts[client],
                            "fixed_window_ops_s": counts[client] * 1e9 / deadline})
        waits = sorted(int(op["QueueWaitNs"]) for op in ops)
        result.update(axis=case["axis"], size=options["initial-size"], clients=options["clients"],
                      offered=options["rate"], profile=case["profile"],
                      queue_p99_ms=waits[(99 * len(waits) + 99)//100 - 1] / 1e6,
                      slowest_client_ops_s=min(counts[i] for i in range(options["clients"])) * 1e9 / deadline,
                      fastest_client_ops_s=max(counts[i] for i in range(options["clients"])) * 1e9 / deadline)
        jobs.append(result)
    save_csv(output / "validity.csv", validity)
    save_csv(output / "per_job.csv", jobs)
    save_csv(output / "per_client.csv", clients)
    grouped = defaultdict(list)
    for row in jobs:
        grouped[row["axis"], row["arm"], row["size"], row["clients"], row["offered"]].append(row)
    stats, outcomes, effects = [], [], []
    metric_names = list(dict.fromkeys(k for row in jobs for k, v in row.items()
                                     if type(v) in (float, int) and k not in {"size", "clients", "offered", "seed"}))
    for (axis, arm, size, count, rate), group in grouped.items():
        identity = dict(axis=axis, arm=arm, size=size, clients=count, offered=rate)
        for key in ("outcome", "convergence", "write_convergence", "first_reason"):
            for outcome, n in Counter(str(row.get(key, "")) for row in group).items():
                outcomes.append({**identity, "metric": key, "outcome": outcome, "count": n, "total": len(group)})
        for population in ("all", "eligible"):
            sample = [r for r in group if population == "all" or r["timing_eligible"]]
            for key in metric_names:
                values = [r[key] for r in sample if r.get(key) is not None]
                if values:
                    stats.append({**identity, "population": population, "metric": key,
                                  "n": len(values), "mean": mean(values)})
        if axis == "fixed-load" and count > 1:
            controls = [(r, "one-client") for r in grouped[axis, arm, size, 1, rate]]
        elif axis == "size" and size > 4096:
            controls = [(r, "4096-keys") for r in grouped[axis, arm, 4096, count, rate]]
        elif arm in {"forward-official", "reverse-official"}:
            base = "fixed-bplus" if arm.startswith("forward") else "fixed-official"
            controls = [(r, base) for r in grouped[axis, base, size, count, rate]]
        else:
            continue
        base_map = {r["seed"]: (r, label) for r, label in controls}
        for population in ("all", "eligible"):
            paired = [(r, *base_map[r["seed"]]) for r in group if r["seed"] in base_map and
                      (population == "all" or r["timing_eligible"] and base_map[r["seed"]][0]["timing_eligible"])]
            if not paired:
                continue
            for metric in metric_names:
                deltas = [a[metric] - b[metric] for a, b, _ in paired
                          if a.get(metric) is not None and b.get(metric) is not None]
                if deltas:
                    effects.append({**identity, "reference": paired[0][2], "population": population,
                                    "metric": metric, **paired_effect(deltas)})
            if axis == "fixed-load" and count > 1:
                ratios = [a["scheduled_window_ops_s"] / b["scheduled_window_ops_s"] for a, b, _ in paired
                          if b["scheduled_window_ops_s"] > 0]
                for name, samples in (("achieved_rate_ratio", ratios), ("achieved_rate_ratio_per_client",
                                                                       [r / count for r in ratios])):
                    effects.append({**identity, "reference": "one-client", "population": population,
                                    "metric": name, **paired_effect(samples)})
    save_csv(output / "statistics.csv", stats)
    save_csv(output / "outcomes.csv", outcomes)
    save_csv(output / "paired_effects.csv", effects)
    for axis, key, name, x, y in [
        ("fixed-load", "scheduled_window_ops_s", "equal_offer_throughput", "Clients", "Ops/s"),
        ("growing-load", "scheduled_window_ops_s", "growing_offer_throughput", "Clients", "Ops/s"),
        ("fixed-load", "response_p99_ms", "equal_offer_tail", "Clients", "Response p99 (ms)"),
        ("growing-load", "response_p99_ms", "growing_offer_tail", "Clients", "Response p99 (ms)"),
        ("size", "MigrationTotal_ms", "migration_size", "Initial keys (geometric steps)", "Migration (ms)"),
        ("size", "process_peak_mib", "memory_size", "Initial keys (geometric steps)", "Peak working set (MiB)")]:
        series = defaultdict(list)
        for row in stats:
            if row["axis"] == axis and row["metric"] == key and row["population"] == "eligible":
                series[row["arm"]].append((row["size"] if axis == "size" else row["clients"], row["mean"]))
        if series:
            figure(output / f"{name}.svg", name.replace("_", " ").capitalize(), x, y, series)
    dump(output / "provenance.json", {"manifest_sha256": digest(raw / "manifest.json"), "analyzer_sha256": digest(Path(__file__)),
                                     "raw_sha256_index": digest(raw / "SHA256SUMS.txt"), "timed_jobs": len(jobs),
                                     "outcome_valid": sum(r["valid"] for r in validity)})
    with (output / "SHA256SUMS.txt").open("x", encoding="utf-8") as index:
        for p in sorted(output.iterdir()):
            if p.name != "SHA256SUMS.txt":
                index.write(f"{digest(p)}  {p.name}\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("raw", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    analyze(args.raw, args.output)
