"""Write small calibration/pilot plans only; never run children or a final matrix."""
import argparse
import json
from pathlib import Path
from run_research_pilots import WORKLOAD, EXECUTION


def plans():
    common = {"schema_version": 1, "purpose": "pilot", "defaults": {"workload": WORKLOAD, "execution": EXECUTION}}
    def plan(cases, purpose="pilot"):
        return {**common, "purpose": purpose, "cases": cases}
    calibration = []
    variants = [("bare", {"profile": "bare", "sample-stride": 1, "arrival": "direct"}),
                ("latency", {"profile": "latency", "sample-stride": 1, "arrival": "direct"}),
                ("full", {"profile": "full", "sample-stride": 1, "arrival": "direct"}),
                *[(f"sample-{stride}", {"profile": "convergence", "sample-stride": stride, "arrival": "direct"}) for stride in (8, 32, 128)]]
    for rep in range(3):
        for name, execution in variants[rep:] + variants[:rep]:
            calibration.append({"name": f"rep{rep+1}-{name}", "workload": {"operations": 120000},
                                "execution": {**execution, "backend": "bplus", "repetition": rep+1}})
    g2 = [{"name": f"direction-{initial}", "workload": {"operations": 4000, "rate": 10000},
           "execution": {"initial": initial, "profile": "full", "sample-stride": 1}}
          for initial in ("bplus", "pgm")]
    mutation = {"reads-bps": 500, "inserts-bps": 500, "overwrites-bps": 8500, "deletes-bps": 500,
                "operations": 4000}
    g5 = [{"name": f"load-{rate}-{initial}", "workload": {**mutation, "rate": rate},
           "execution": {"initial": initial, "sample-stride": 8}} for rate in (1000, 10000, 100000) for initial in ("bplus", "pgm")]
    shapes = [{"name": name, "workload": {**mutation, "rate": 10000, **mix}, "execution": {"sample-stride": 8}}
              for name, mix in (("overwrites", {}), ("new-inserts", {"inserts-bps": 5000, "overwrites-bps": 3500, "deletes-bps": 1000}),
                                ("deletes", {"inserts-bps": 4500, "overwrites-bps": 500, "deletes-bps": 4500}))]
    g4 = [{"name": f"{initial}-{point}-cancel-{enabled}", "workload": {**mutation, "operations": 256},
           "execution": {"initial": initial, "reversal": point, "cancel": enabled}}
          for point in ("snapshot", "build", "early-replay", "late-replay", "ready")
          for initial in ("bplus", "pgm") for enabled in (True, False)]
    for case in g4:
        prefix = {"prefix-operations": 128, "prefix-ranges-bps": 0, "prefix-failed-deletes-bps": 0}
        if case["execution"]["initial"] == "bplus":
            prefix.update({"prefix-reads-bps": 8000, "prefix-inserts-bps": 0, "prefix-overwrites-bps": 2000, "prefix-deletes-bps": 0})
        else:
            prefix.update({"prefix-reads-bps": 500, "prefix-inserts-bps": 500, "prefix-overwrites-bps": 8500, "prefix-deletes-bps": 500})
            case["workload"].update({"reads-bps": 9000, "inserts-bps": 0, "overwrites-bps": 1000, "deletes-bps": 0})
        case["workload"].update(prefix)
    scales = [{"name": f"scale-{size}-{initial}", "workload": {**mutation, "initial-size": size, "rate": 10000},
               "execution": {"initial": initial, "sample-stride": 8}} for size in (1024, 2048) for initial in ("bplus", "pgm")]
    arrivals = [{"name": f"fixed-{backend}-{rate}", "workload": {**mutation, "rate": rate},
                 "execution": {"backend": backend, "sample-stride": 8}} for rate in (1000, 10000, 100000) for backend in ("bplus", "pgm")]
    arrivals += [{"name": "fixed-bplus-spin-100", "workload": {**mutation, "rate": 10000},
                  "execution": {"backend": "bplus", "spin-us": 100, "sample-stride": 8}},
                 {"name": "four-client-arrival", "workload": {**mutation, "rate": 10000, "clients": 4},
                  "execution": {"sample-stride": 8}}]
    return {"profiles.json": plan(calibration, "calibration"), "g2.json": plan(g2), "g5.json": plan(g5),
            "shapes.json": plan(shapes), "g4.json": plan(g4), "scales.json": plan(scales),
            "arrivals.json": plan(arrivals, "calibration")}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, help="Fresh directory")
    args = parser.parse_args()
    root = Path(args.output)
    root.mkdir(parents=True, exist_ok=False)
    for name, plan in plans().items():
        (root / name).write_text(json.dumps(plan, indent=2))


if __name__ == "__main__":
    main()
