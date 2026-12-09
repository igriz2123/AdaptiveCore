"""Materialize the bounded reverse cancellation preflight or frozen final plan."""
import argparse
import json
import math
from pathlib import Path

from run_optional_study import digest, dump


def case(size, rate, seed, tier, enabled, repetition):
    phases = "64,128,512"
    arm = "enabled" if enabled else "suppressed"
    control = "controller" if enabled else "no-cancel"
    options = {"initial": "pgm", "initial-size": size, "phases": phases, "seed": seed,
               "repetition": repetition, "clients": 1}
    if tier == "timed":
        options.update(backend="online", control=control, arrival="scheduled", rate=rate,
                       **{"spin-us": 50, "window-ms": 100, "followup-transitions": "true",
                          "controller-window": 64, "persistence": 2, "cooldown": 2})
    else:
        options.update(mode="workload", configuration="online", tier="checked", window=64, persistence=2, cooldown=2,
                       **{"reversal-cancellation": str(enabled).lower()})
    return {"id": f"n{size}-r{rate}-{seed}-{tier}-{arm}", "seed": seed, "cell": f"n{size}-r{rate}",
            "tier": tier, "arm": arm, "initial": "PGM", "control": "ControllerCancellationEnabled" if enabled
            else "ControllerReversalCancellationDisabled", "generator": "PointUpdatePointV1",
            "backend": "OnlineAdaptiveIndex", "operations": 704, "scheduler_p99_limit_ns": 1_000_000,
            "options": options}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scope", choices=("preflight", "final"), required=True)
    parser.add_argument("--source", required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--confirmation", type=Path)
    args = parser.parse_args()
    if args.scope == "final":
        if args.confirmation is None:
            parser.error("Final plan requires the confirmation ledger")
        data = [json.loads(line) for line in args.confirmation.read_text(encoding="utf-8").splitlines()]
        for size, rate in ((2048, 20000), (2048, 10000), (16384, 20000)):
            cell = [r for r in data if r["case"]["cell"] == f"n{size}-r{rate}"]
            enabled = [r for r in cell if r["case"]["tier"] == "timed" and r["case"]["arm"] == "enabled"]
            suppressed = [r for r in cell if r["case"]["tier"] == "timed" and r["case"]["arm"] == "suppressed"]
            checked = [r for r in cell if r["case"]["tier"] == "checked"]
            if (len(enabled) == len(suppressed) == 4 and len(checked) == 8
                    and all("error" not in r for r in cell)
                    and sum(bool(r.get("first_cancelled") and r.get("reversal")
                                 and r["reversal"]["ObservedCutoverCommitted"] == "false"
                                 and r["first_edge"] == ["PGM", "BPlusTree"]) for r in enabled) >= 3
                    and sum(bool(r.get("reversal") and r["reversal"]["ObservedCutoverCommitted"] == "false")
                            for r in suppressed) >= 3
                    and sum(x["scheduler_eligible"] and y["scheduler_eligible"]
                            for x, y in zip(enabled, suppressed)) >= 3):
                cells = [(size, rate)]
                break
        else:
            parser.error("No configuration met the frozen confirmation gate")
        seeds = range(9400, 9420)
    else:
        cells = [(2048, 20000), (2048, 10000), (16384, 20000)]
        seeds = range(9350, 9354)
    plan = [case(size, rate, seed, tier, enabled, index)
            for size, rate in cells for index, seed in enumerate(seeds, 1)
            for tier in ("timed", "checked")
            for enabled in ((True, False) if index % 2 else (False, True))]
    feasible = {} if args.scope == "preflight" else {
        "confirmation_ledger_sha256": digest(args.confirmation),
        "estimated_execution_seconds": math.ceil(max(r["wall_seconds"] for r in cell) * len(plan) * 1.5),
        "estimated_job_bytes": math.ceil(sum(r["cumulative_job_bytes"] - (data[data.index(r) - 1]["cumulative_job_bytes"]
                                      if data.index(r) else 0) for r in cell) * len(plan) / len(cell) * 1.5),
    }
    dump(args.output, {"study": "reverse-natural-cancellation", "scope": args.scope,
                       "source_commit": args.source, "official_pgm": "OFF", "expected_jobs": len(plan),
                       "preflight_estimate": feasible,
                       "budget": {"wall_seconds": 300, "raw_bytes": 128 * 2**20, "job_timeout_seconds": 10},
                       "gate": "At least 3 of 4 enabled first candidates cancelled naturally and 3 of 4 suppressed "
                               "decisions on unpublished candidates. At least 3 scheduler-eligible pairs, "
                               "all 16 jobs outcome-valid. Cell priority is 2048/20k, 2048/10k, 16384/20k.",
                       "measurement": "One scheduled client; [0, operation_count/rate) completion window; full "
                                      "response and service timings. Checked companions are unpaced.",
                       "validity": "All outcome-valid jobs retained. Dispatch p99 above 1 ms excludes pairs from "
                                   "the primary timing sample only; sensitivity includes all outcome-valid pairs.",
                       "statistics": "Exact binomial 95% proportion intervals, exact paired discordance test, "
                                     "seed-paired mean differences with percentile bootstrap 95% intervals. "
                                     "Primary timing endpoints are response p99 and fixed-window throughput.",
                       "cases": plan})


if __name__ == "__main__":
    main()
