"""Validate and summarize bounded pre-sweep evidence; no child execution."""
import argparse
import hashlib
import json
from pathlib import Path
import statistics
import sys

sys.dont_write_bytecode=True
from research_telemetry import read_csv, assess_directory, convergence_outcome
from run_research_pilots import verify


def summarize(root):
    root=Path(root)
    results=[]
    for path in sorted(root.glob("*/execution_manifest.json")):
        for entry in json.loads(path.read_text()):
            if not entry.get("validated") or entry["exit_status"]!=0:raise ValueError("Unvalidated pilot")
            directory=path.parent/entry["name"]
            data=verify(directory,entry["workload"])
            item={"category":path.parent.name,"name":entry["name"],"workload":entry["workload"],
                  "execution":entry["execution"],"child_wall_seconds":entry.get("child_wall_seconds")}
            if "reversal" in data:item["reversal"]=data["reversal"]
            else:
                item["run"]=data["run"]
                item["latencies"]=data["latencies"]
                item["migrations"]=read_csv(directory/"performance_migrations.csv")
                item["outcomes"]=[convergence_outcome(data["run"],m) for m in item["migrations"]]
                item["telemetry"]=assess_directory(directory,(entry["execution"]["window-ms"],))["windows"]
            results.append(item)
    budget={}
    timed=[x for x in results if x["category"]=="wall_budget"]
    for family,label,runs in (("G2","g2-latency",80),("G4","g4-cleanup",400),("G5","g5-convergence",240)):
        values=[x["child_wall_seconds"] for x in timed if label in x["name"]]
        budget[family]={"pilot_n":len(values),"child_seconds_mean":statistics.mean(values),
                       "child_seconds_sd":statistics.stdev(values),"proposed_runs":runs,
                       "estimated_family_seconds":statistics.mean(values)*runs}
    seconds=sum(x["estimated_family_seconds"] for x in budget.values())
    files=[Path("build/AdaptiveCoreResearchPilot.exe"),Path("build/AdaptiveCorePerformanceExperiment.exe"),
           *Path("src").rglob("*.cpp"),*Path("src").rglob("*.h"),*Path("configs/pre_sweep_pilots").glob("*.json")]
    hashes={str(p):hashlib.sha256(p.read_bytes()).hexdigest() for p in sorted(files)}
    return {"pilot_count":len(results),"runs":results,"runtime_budget":budget,"estimated_total_seconds":seconds,
            "planning_seconds_with_25_percent_reserve":seconds*1.25,"hashes":hashes,
            "budget_limitations":"Only three fresh-process timings per representative family; not all cells profiled. CPU contention/PGM growth/settlement may increase actual elapsed time. No final sweep executed."}


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root");parser.add_argument("--output",required=True)
    args=parser.parse_args()
    result=summarize(args.root)
    with Path(args.output).open("x",encoding="utf-8") as stream:json.dump(result,stream,indent=2)


if __name__=="__main__":main()
