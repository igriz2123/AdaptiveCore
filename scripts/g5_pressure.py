"""Plan, run, or audit a bounded G5 pressure study using the research pilot."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import time

sys.dont_write_bytecode = True
from research_telemetry import ACTIVE, convergence_outcome, coverage, fixed_windows, read_csv
from run_research_pilots import execute_plan

ROOT = Path(__file__).resolve().parents[1]
FAMILIES = {"bplus": "BPlusTree", "pgm": "PGM"}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def check_cells(spec, calibration):
    cells = spec["calibration_cells"] if calibration else spec["endpoints"]
    seeds = spec["calibration_seeds"] if calibration else spec["seeds"]
    require(spec["schema_version"] == 1 and cells and 1 <= len(seeds) <= 20 and len(set(seeds)) == len(seeds),
            "Invalid design or seeds")
    require(not set(spec["calibration_seeds"]) & set(spec["seeds"]), "Calibration and final seeds overlap")
    identifiers = [cell["id"] for cell in cells]
    require(len(identifiers) == len(set(identifiers)), "Duplicate cell identifiers")
    for cell in cells:
        weights = spec["shapes"][cell["shape"]]
        sources = cell["sources"]
        require(sources and len(set(sources)) == len(sources) and set(sources) <= FAMILIES.keys(), "Invalid source families")
        require(1 <= cell["size"] <= 65536 and 1000 <= cell["rate"] <= 80000 and 1 <= cell["seconds"] <= 4,
                "Cell exceeds rate, size, or time envelope")
        operations = cell["rate"] * cell["seconds"]
        require(len(weights) == 4 and min(weights) >= 0 and sum(weights) == 10000 and
                operations <= spec["limits"]["max_operations"] <= 320000 and
                cell["size"] + (operations*weights[1]+9999)//10000 <= spec["limits"]["max_logical_entries"] <= 110000 and
                cell["size"] - (operations*max(0, weights[3]-weights[1])+9999)//10000 >= 2,
                "Trace exceeds growth limit or can exhaust the live set")
    l = spec["limits"]
    require(1 <= l["max_pending"] <= 4096 and 1 <= l["deadline_ms"] <= 6000 and 1 <= l["settle_ms"] <= 2000
            and 1 <= l["child_seconds"] <= 20 and 1 <= l["total_seconds"] <= 7200
            and 32 <= l["peak_working_set_mib"] <= 256 and 0 < l["raw_disk_mib"] <= 4096,
            "Invalid safety envelope")
    return cells, seeds


def plan(spec, calibration=False):
    cells, seeds = check_cells(spec, calibration)
    l = spec["limits"]
    cases = []
    for repetition, seed in enumerate(seeds, 1):
        ordered = cells[(repetition-1)%len(cells):]+cells[:(repetition-1)%len(cells)]
        for cell in ordered:
            read, insert, overwrite, delete = spec["shapes"][cell["shape"]]
            configurations = [(source, backend) for source in cell["sources"] for backend in (source, "online")]
            offset = (repetition-1)%len(configurations)
            for source, backend in configurations[offset:] + configurations[:offset]:
                name = f"{cell['id']}-{source}-{backend}-s{seed}"
                require(all(c.isascii() and (c.isalnum() or c == "-") for c in name), "Unsafe cell identifier")
                cases.append({"name":name,"cell_id":cell["id"], "workload": {
                    "initial-size":cell["size"], "operations":cell["rate"]*cell["seconds"],"clients":1,"rate":cell["rate"],
                    "reads-bps":read,"inserts-bps":insert,"overwrites-bps":overwrite,"deletes-bps":delete,"seed":seed},
                    "execution":{"initial":source,"backend":backend,"start-id":cell["rate"]//10+1,
                    "window-ms":1,"spin-us":50,"sample-stride":32,"maximum-pending":l["max_pending"],
                    "deadline-ms":l["deadline_ms"],"settle-ms":l["settle_ms"],"repetition":repetition,
                    "pressure-validation":True}})
    require(len(cases)<= (12 if calibration else 480), "Run count exceeds budget")
    if not calibration:
        require(len(cases)==spec["expected_runs"], "Manifest run count mismatch")
    return cases


def summarize(directory, role, spec):
    runs = read_csv(directory/"performance_run.csv")
    require(len(runs)==1, "Expected one research run")
    run = runs[0]
    ms = lambda ns: int(ns)/1e6 if ns else None
    latency = {r["Definition"]:r for r in read_csv(directory/"performance_latency.csv")}
    obs = read_csv(directory/"performance_observations.csv")
    migrations = read_csv(directory/"performance_migrations.csv")
    base = read_csv(directory/"performance_windows.csv")
    proof = read_csv(directory/"pressure_validation.csv")
    require(len(migrations)==len(proof)==(role=="online"), "Unexpected migration or proof count")
    whole_rate = float(run["AchievedOpsPerSecond"])
    scheduled = int(run["LastScheduledArrivalNs"])
    lateness = ms(latency["SchedulerLateness"]["P99Ns"])
    scheduler_ok = scheduled > 0 and abs(int(run["LastDispatchNs"])-scheduled)/scheduled <= .01 and lateness <= 2.
    offered_ns = round(1e9*int(run["Operations"])/float(run["OfferedOpsPerSecond"]))
    full = [w for w in base if int(w["IntervalEndNs"])<=offered_ns and w["PartialInterval"]=="false"]
    require(bool(full), "No full bins in offered horizon")
    whole = sum(int(w["IntervalEndNs"])-int(w["IntervalStartNs"]) for w in full)/1e9
    result = {"fingerprint":run["TraceFingerprint"], "outcome_valid":True, "scheduler_ok":scheduler_ok,
        "scheduler_p99_ms":lateness,"offered_ops_s":float(run["OfferedOpsPerSecond"]), "achieved_ops_s":whole_rate,
        "offered_window_achieved_ops_s":sum(int(w["CompletedCount"]) for w in full)/whole,
        "offered_window_lambda":sum(int(w["SuccessfulMutations"]) for w in full)/whole,
        "peak_working_set_mib":float(run["PeakWorkingSetBytes"])/2**20 if run["PeakWorkingSetBytes"] else None,
        "end_private_commit_mib":float(run["PrivateCommitEndBytes"])/2**20 if run["PrivateCommitEndBytes"] else None,
        "whole_cpu_ms":float(run["ProcessCpuTotalMs"]) if run["ProcessCpuTotalMs"] else None,
        "latency_ns":{k:{p:int(v[p]) if v[p] else None for p in ("SampleCount","P50Ns","P95Ns","P99Ns")}
                       for k,v in latency.items()}}
    if not migrations:
        return result
    m, = migrations
    evidence, = proof
    require(evidence["Valid"]=="true" and evidence["TraceFingerprint"]==run["TraceFingerprint"]
            and evidence["State"]==m["State"] and all(evidence[f]=="0" for f in
                  ("RemainingPending","RemainingDetached","RemainingLog","RemainingPreserved"))
            and evidence["RetiredGenerationPresent"]=="false", "Missing terminal integrity evidence")
    if m["State"]=="Completed":
        require(evidence["CutoverCommitted"]==evidence["OldIndexReclaimed"]=="true" and
                evidence["FinalActiveFamily"]==m["MigrationTargetFamily"], "Wrong published generation")
    else:
        require(m["State"]=="Cancelled" and evidence["CutoverCommitted"]=="false" and
                evidence["FinalActiveFamily"]==m["SourceFamily"], "Source authority lost")
    replay = read_csv(directory/"performance_replay.csv")
    first_seq = int(m["SnapshotSequence"])+1
    require([int(r["MutationSequence"]) for r in replay] == list(range(first_seq,first_seq+int(m["ReplayedMutations"]))),
            "Replay trace is discontinuous or incomplete")
    outcome = convergence_outcome(run,m,obs)
    bins = fixed_windows(base,obs,1_000_000)
    cov = coverage(run,m,bins,outcome)
    # Use common complete event bins bounded by the actual offered horizon and
    # the observed active period. An event-only replay bin is not proof of saturation.
    active = [w for w in bins if w["IntervalEndNs"]<=offered_ns and
              w["IntervalEndNs"]-w["IntervalStartNs"]==1_000_000 and w["ActiveLagObservationCount"]]
    reactive = [w for w in active if w["MigrationStage"]=="CatchingUp" and w["ReplayApplications"]]
    supplied = [w for w in reactive if int(w["SequenceLag"])>0]
    catchup_observations = [o for o in obs if o["MigrationStage"]=="CatchingUp"]
    ready = int(m["ReadyObservedNs"])
    zero_reads = [int(o["StatusReadEndNs"]) for o in catchup_observations if o["SequenceLag"]=="0"]
    post_write_zero_reads = [t for t in zero_reads if int(run["LastSuccessfulMutationReturnNs"]) < t < ready]
    ratio = lambda windows,key: sum(w[key] for w in windows)*1000/len(windows) if windows else None
    result.update(outcome=outcome,state=m["State"],reason=m["Reason"], final_active_family=evidence["FinalActiveFamily"],
        trajectory_ok=scheduler_ok and cov["valid_g5_trajectory"], trajectory_reasons=cov["exclusion_reasons"],
        catchup_observations=len(catchup_observations), replay_active_windows=len(reactive),
        positive_lag_replay_windows=len(supplied), replay_exposure_ok=scheduler_ok and len(supplied)>=3,
        active_windows=len(active), active_lambda=ratio(active,"SuccessfulMutations"),
        active_captured_lambda=ratio(active,"CapturedSourceMutations"), active_mu=ratio(active,"ReplayApplications"),
        positive_lag_lambda=ratio(supplied,"SuccessfulMutations"), positive_lag_mu=ratio(supplied,"ReplayApplications"),
        captured=int(m["CapturedMutations"]),applied=int(m["ReplayedMutations"]),max_lag=int(m["MaximumObservedSequenceLag"]),
        max_pending=int(m["MaximumPendingEntries"]),
        post_write_zero_to_ready_lower_ms=ms(ready-post_write_zero_reads[0]) if post_write_zero_reads else None,
        stages_ms={key:ms(m[key]) for key in ("MigrationTotalNs","SnapshotNs","BuildNs","CatchupWallNs","ModelPrepareNs",
            "ActiveReplayNs","CutoverNs")})
    if m["State"]=="Cancelled":
        result["stages_ms"]["CutoverNs"]=None
    if not scheduler_ok:
        result["trajectory_reasons"].append("PRESSURE_SCHEDULER_GATE")
    return result


def execute(spec, manifest, cases, args):
    build = args.build.resolve()
    cache = (build/"CMakeCache.txt").read_text(encoding="utf-8")
    require("CMAKE_BUILD_TYPE:STRING=Release" in cache and "ADAPTIVECORE_ENABLE_OFFICIAL_PGM:BOOL=OFF" in cache,
            "Use Release with official PGM disabled")
    head = subprocess.check_output(["git","rev-parse","HEAD"],cwd=ROOT,text=True).strip()
    dirty = subprocess.check_output(["git","--no-optional-locks","status","--porcelain"],cwd=ROOT,text=True)
    dirty = any(line != "?? AdaptiveCore_Literature_Audit_Report.docx" for line in dirty.splitlines())
    if args.execute:
        relative = manifest.resolve().relative_to(ROOT).as_posix()
        committed = subprocess.check_output(["git","show",f"{head}:{relative}"],cwd=ROOT)
        require(not dirty and json.loads(committed)==spec, "Use a clean commit and its frozen manifest")
        require(subprocess.run(["git","merge-base","--is-ancestor",spec["source_checkpoint"],head],
                               cwd=ROOT,check=False).returncode==0, "Baseline checkpoint is outside build history")
    exe = build/("AdaptiveCoreResearchPilot.exe" if sys.platform=="win32" else "AdaptiveCoreResearchPilot")
    limit = spec["limits"]
    output = args.output.resolve()
    require(output.is_relative_to(ROOT/"build"), "Use an isolated output under build")
    output.mkdir(parents=True,exist_ok=False)
    (output/"manifest.json").write_bytes(manifest.read_bytes())
    (output/"build_cache.txt").write_text(cache,encoding="utf-8")
    digest = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
    (output/"launch.json").write_text(json.dumps({"head":head,"dirty":bool(dirty),
        "manifest_sha256":digest(manifest),"executable":str(exe),"executable_sha256":digest(exe)},indent=2))
    started = time.monotonic()
    results = []
    fingerprints = {}
    output_bytes = 0
    for index, case in enumerate(cases,1):
        record = {"index":index, **case}
        results.append(record)
        child = output/f"{index:03d}-{case['name']}"
        if time.monotonic()-started >= limit["total_seconds"]:
            record.update(attempted=False, error="Total wall budget exhausted")
            continue
        single = {"schema_version":1,"purpose":"calibration" if args.calibrate else "pilot","cases":[case]}
        record.update(attempted=True, outcome_valid=False)
        try:
            entry, = execute_plan(exe,child,single,head+("-working-tree" if dirty else ""),
                                  limit["child_seconds"],order_offset=index-1)
            directory = child/entry["name"]
            require(int(read_csv(directory/"performance_run.csv")[0]["ExecutionOrder"])==index, "Run order differs")
            summary = summarize(directory,case["execution"]["backend"],spec)
            key=(case["cell_id"],case["workload"]["seed"])
            require(summary["fingerprint"]==fingerprints.setdefault(key,summary["fingerprint"]), "Matched fingerprint differs")
            record.update(summary)
        except (OSError,ValueError,RuntimeError,KeyError) as e:
            record["error"]=str(e)
            attempt = child/"execution_manifest.json"
            if attempt.exists():
                entry, = json.loads(attempt.read_bytes())
                record["exit_status"] = entry["exit_status"]
        finally:
            (output/"ledger.json").write_text(json.dumps(results,indent=2)+"\n",encoding="utf-8")
        peak = record.get("peak_working_set_mib")
        output_bytes += sum(p.stat().st_size for p in child.rglob("*") if p.is_file())
        if (peak is not None and peak>limit["peak_working_set_mib"]) or output_bytes>limit["raw_disk_mib"]*2**20:
            results.extend({"index":i,**c,"attempted":False,"error":"Memory/disk budget guard after completed child"}
                           for i,c in enumerate(cases[index:],index+1))
            break
    (output/"ledger.json").write_text(json.dumps(results,indent=2)+"\n",encoding="utf-8")
    return all(r.get("outcome_valid") for r in results)


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--manifest",type=Path,required=True)
    parser.add_argument("--build",type=Path)
    parser.add_argument("--output",type=Path)
    mode=parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--plan",action="store_true")
    mode.add_argument("--calibrate",action="store_true")
    mode.add_argument("--execute",action="store_true")
    args=parser.parse_args()
    spec=json.loads(args.manifest.read_bytes())
    cases=plan(spec,args.calibrate)
    if args.plan:
        print(json.dumps(cases,indent=2))
        return 0
    if args.build is None or args.output is None:
        parser.error("Execution requires --build and --output")
    return 0 if execute(spec,args.manifest,cases,args) else 1


if __name__=="__main__":
    sys.exit(main())
