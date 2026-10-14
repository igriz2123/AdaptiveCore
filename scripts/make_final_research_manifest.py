"""Deterministic proposed primary manifest. Never launch experiments."""
import argparse
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
G2_METRICS = ["MigrationTotalNs", "SnapshotNs", "BuildNs", "ActiveReplayNs", "CatchupWallNs",
              "ModelPrepareNs", "CandidatePgmRebuildCount", "GateWaitNs", "ReadyDwellNs",
              "CutoverNs", "ReaderDrainNs", "ReclamationNs", "TemporaryStateClearNs",
              "ReplayedMutations", "MaximumObservedSequenceLag", "MaximumPendingEntries",
              "ProcessCpuTotalMs", "ForegroundCpuTotalMs", "WorkingSetStartBytes", "WorkingSetEndBytes",
              "PeakWorkingSetBytes", "PrivateCommitStartBytes", "PrivateCommitEndBytes",
              "AchievedOpsPerSecond", "MeasurementProfile", "ConstructionStrategy"]
POINTS = {"snapshot": "First partial snapshot batch; copied entries >0 and <initial population",
          "build": "First positive construction checkpoint; BPlusTree=1, PGM=256 at N=2048; model work may remain",
          "early-replay": "8 successfully applied prefix mutations; positive lag required",
          "late-replay": "floor(0.75 * actual captured prefix mutations) applied; residual lag reported, not labelled near parity",
          "ready": "Existing ReadyToCutover hook after replay/preparation, before publication; exact parity recorded"}
WALL_PILOT_MEANS={"G2":2.250142266663412,"G4":0.09875810000812635,"G5":2.932219433316883}


def run_count(cells):
    ids = [c["cell_id"] for c in cells]
    if len(set(ids)) != len(ids): raise ValueError("Duplicate cell id")
    for c in cells:
        if c["repetitions"] <= 0 or len(c["seeds"]) != c["repetitions"] or len(set(c["seeds"])) != c["repetitions"]:
            raise ValueError("Invalid seed/repetition strategy")
    return sum(c["repetitions"] for c in cells)


def make_manifest(proposal=None):
    p = proposal if proposal is not None else json.loads((ROOT/"configs/research_final_proposal.json").read_text())
    cells=[]
    def add(gap,family,direction,shape,rate,profile,cancel,stopping,workload,metrics,requirements,point=None):
        identity=f"{family}-{direction}-{shape}-{rate}-{profile}-{cancel}"
        cell={"cell_id":identity,"research_gap":gap,"experiment_family":family,"direction":direction,
              "workload_shape":shape,"initial_population":2048,"value_bytes":32,"offered_ops_s":rate,
              "stopping_rule":stopping,"clients":1,"timing_profile":profile,"cancellation_mode":cancel,
              "seed_strategy":"Paired seeds across direction/cancel/profile; rotate cells and alternate profile pair order",
              "seeds":list(range(2026,2046)),"repetitions":20,"workload":workload,
              "primary_metrics":metrics,"validity_coverage_requirements":requirements,
              "manual_start_operation_id":65 if gap!="G4" else None,
              "construction_strategy":"SortedBulkConstructionPlusPreparation" if direction=="bplus-to-pgm" else "IncrementalInsertConstruction",
              "execution_limits":{"maximum_pending":4096,"migration_deadline_ms":30000,"settle_ms":5000,"child_timeout_s":60}}
        if point: cell["progress_point"]={"hook":point,"definition":POINTS[point]}
        cells.append(cell)
    correctness=["Exact final state, exactly once, teardown, sequence/capture/replay consistency",
                 "Paired trace identity and numeric metadata verified", "No scheduler-invalid inclusion in numeric means"]
    g5_coverage=correctness+["At least 10 common load windows, nonzero successful mutations and captured-source lambda intervals",
                            "Nonzero replay events in at least one common interval; mu is event rate, not capacity proof",
                            "Sequence lag observed with read spans; no interpolation",
                            "At least 3 distinct active state windows for trajectory summaries; 10 for trend claims",
                            "At least 80 percent load-window observation coverage",
                            "Delivery duration within 1 percent and paired fixed control calibration",
                            "Explicit sustained/quiescent/backlog/deadline/settlement/ambiguous outcome",
                            "Coverage failure recorded and excluded from affected means; all outcome/exclusion counts retained"]
    for d in p["g2"]["directions"]:
        for profile in ("latency","convergence"):
            add("G2","direction-cost",d,"mixed",2000,profile,"CoreLimitsOnly",
                {"kind":"fixed_operation_count","operations":4000,"offered_span_s":3999/2000,"settlement":"bounded 5s then request cancel; bounded 5s cleanup"},
                p["g2"]["workload"],G2_METRICS+["FullLatencyP50P95P99" if profile=="latency" else "CommonWindowSourceLambdaMu"],correctness)
    for d in p["g4"]["directions"]:
        for point in POINTS:
            for cancel in ("ExplicitCancelEnabled","ExplicitCancelSuppressed"):
                add("G4","cancellation-mechanism",d,point,None,"mechanism",cancel,
                    {"kind":"fixed_operation_count_with_deterministic_progress_hook","operations":256,"prefix_operations":128,"paced":False,"handshake_timeout_s":10},
                    p["g4"]["prefix_and_suffix"][d],
                    ["AcceptedPrepublicationCancellation","SourceAuthoritativeAtDecision","ActualProgressLag","CoreCleanupNs","ObservedCleanupUpperBoundNs","RestartSucceeded","ExactFinalState"],
                    correctness+["Progress hook reached with actual construction/replay work; positive lag at early/late replay; Ready parity at ready hook",
                                 "Enabled run Cancelled without cutover; disabled Completed; cleanup/restart pass; separate worker-stop time unavailable"],point)
    for d in p["g5"]["directions"]:
        # Reverse low/medium cells repeat the same source-limited easy outcome.
        rates=(200,2000,20000) if d=="bplus-to-pgm" else (20000,)
        for shape,mix in p["g5"]["shapes"].items():
            for rate in rates:
                add("G5","sustained-load",d,shape,rate,"convergence","CoreLimitsOnly",
                    {"kind":"fixed_offered_load_duration","duration_s":2,"operations":rate*2,
                     "actual_offered_span_s":(rate*2-1)/rate,"continue_after_migration_completion":True,
                     "settlement":"bounded 5s then request cancel; bounded 5s cleanup",
                     "post_completion_observation":"Remainder of independent offered-load period; no early stop"},
                    mix,["ConvergenceOutcome","CapturedSourceLambda","ReplayMu","ObservedLagPendingDetached",
                         "MaximumObservedSequenceLag","MaximumPendingEntries","AchievedOpsPerSecond","MetricCoverageAndExclusions"],g5_coverage)
    counts={g:sum(c["repetitions"] for c in cells if c["research_gap"]==g) for g in ("G2","G4","G5")}
    runs=[]
    for r in range(20):
        # Counterbalance paired treatments inside blocks and rotate family order.
        # Twenty seeds cannot perfectly balance all 36 absolute cell positions.
        families=[]
        g2=[c for c in cells if c["research_gap"]=="G2"]
        pairs=[g2[:2],g2[2:]]
        if r%2:pairs=list(reversed(pairs))
        families.append([c for pair in pairs for c in (list(reversed(pair)) if r%2 else pair)])
        g4=[c for c in cells if c["research_gap"]=="G4"]
        blocks=[g4[i:i+2] for i in range(0,len(g4),2)]
        blocks=blocks[r%10:]+blocks[:r%10]
        families.append([c for block in blocks for c in (list(reversed(block)) if r%2 else block)])
        g5=[c for c in cells if c["research_gap"]=="G5"]
        families.append(g5[r%12:]+g5[:r%12])
        families=families[r%3:]+families[:r%3]
        order=[c for family in families for c in family]
        for c in order:
            runs.append({"run_id":f"{c['cell_id']}-seed{c['seeds'][r]}","cell_id":c["cell_id"],
                         "seed":c["seeds"][r],"repetition":r+1,"execution_order":len(runs)+1})
    result={"schema_version":2,"purpose":"final_specification_only","status":"proposed_not_executed_launch_gated",
            "base_checkpoint":"b4d8e93ec4276f08c55b0239228a881a9d91afde","generator":"ResearchUniformOwnedKeysV1",
            "common_window_ms":10,"latency_sample_stride":8,"full_latency_profile_stride":1,
            "cells":cells,"runs":runs,"run_counts":counts,"total_primary_runs":run_count(cells),
            "prior_proposal_runs":880,"removed_runs":{"redundant_reverse_200_and_2000":120,"g5_latency_companion":40},
            "diagnostic_only":["PGM scaling at 4096+ keys","1M forward backlog stress","400k mixed reverse pressure",
                               "800k existing write-only reverse stress","Scheduler stress/spin","Optional threshold sensitivity"],
            "launch_gates":["Do not execute from the pilot runner; separate explicit final-sweep authorization required",
                            "Recalibrate each workload/rate/shape at chosen duration in paired fixed controls",
                            "Short reverse/low-load migrations may fail trajectory coverage: retain outcomes, exclude unavailable trajectory means",
                            "Reverse replay capacity threshold remains unidentified; no near/above-capacity labels",
                            "No natural-controller benefit or universal family asymmetry claim; G4 mechanism only"],
            "repetition_rationale":{"G2":"20 provisional paired seeds: reverse timing CV about 12 percent; low forward CV is conditioned on finite-load exhaustion",
                                    "G4":"20 paired seeds: cleanup CV about 8 to 44 percent in three-seed pilots; no powered inference from pilot n=3",
                                    "G5":"20 paired seeds: early convergence versus post-quiescence outcomes vary; no effect-size precision claim"},
            "runtime_budget":{"method":"Use measured fresh-process family means from wall_budget pilots; add 25 percent planning reserve",
                              "pilot_mean_child_seconds":WALL_PILOT_MEANS,
                              "estimated_family_seconds":{g:counts[g]*WALL_PILOT_MEANS[g] for g in counts},
                              "estimated_total_seconds":sum(counts[g]*WALL_PILOT_MEANS[g] for g in counts),
                              "planning_seconds_with_reserve":1.25*sum(counts[g]*WALL_PILOT_MEANS[g] for g in counts),
                              "timeout_upper_bound_s":run_count(cells)*60,"note":"Reservation is a planning estimate, not a measured sweep; independent duration is offered-load duration, not backend drain duration"}}
    if len(runs)!=result["total_primary_runs"]:raise ValueError("Run expansion mismatch")
    return result


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output",required=True)
    args=parser.parse_args()
    with Path(args.output).open("x",encoding="utf-8") as stream:json.dump(make_manifest(),stream,indent=2)


if __name__=="__main__":main()
