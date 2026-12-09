import copy
import json
import sys
import unittest
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1]/"scripts"))
import research_telemetry as telemetry
import make_final_research_manifest as manifest
import g5_pressure as pressure


def observation(end, lag=4, nominal=5, stage="CatchingUp"):
    return {"StatusReadStartNs": str(end-1), "StatusReadEndNs": str(end),
            "StatusNominalEndNs": str(nominal), "MigrationStage": stage,
            "SourceSequence": "10", "CandidateSequence": str(10-lag), "SequenceLag": str(lag),
            "PendingEntries": "0", "DetachedUnappliedEntries": str(lag), "ObservedMigrationOrdinal": "1"}


class TelemetryTests(unittest.TestCase):
    def test_pressure_plan_bounds_pairing_and_rotation(self):
        path = Path(__file__).resolve().parents[1] / "configs/g5_pressure_study.json"
        design = json.loads(path.read_bytes())
        full = pressure.plan(design)
        self.assertEqual(len(full), 320)
        self.assertEqual(len({r["name"] for r in full}), 320)
        self.assertEqual(len(pressure.plan(design, True)), 8)
        self.assertNotEqual(full[0]["cell_id"], full[16]["cell_id"])
        paired = [r for r in full[:16] if r["cell_id"] == full[0]["cell_id"]]
        self.assertEqual(len(paired), 4)
        self.assertTrue(all(r["workload"] == paired[0]["workload"] for r in paired))
        bad = copy.deepcopy(design)
        bad["endpoints"][0]["rate"] = 160000
        with self.assertRaises(ValueError):
            pressure.plan(bad)

    def test_fixed_windows_irregular_observations(self):
        base = [{"IntervalStartNs": str(i*5), "IntervalEndNs": str((i+1)*5),
                 **{k:"1" for k in telemetry.COUNTS}} for i in range(6)]
        reads = [observation(12,4,5),observation(13,3,10),observation(20,0,15)]
        rows = telemetry.fixed_windows(base,reads,10)
        self.assertEqual([r["ObservationCount"] for r in rows],[0,2,1])
        self.assertIsNone(rows[0]["SequenceLag"])
        self.assertEqual(rows[1]["SequenceLag"],"3")
        self.assertEqual(rows[1]["MaximumObservedLagInWindow"],4)
        self.assertEqual(rows[-1]["CumulativeSuccessfulMutations"],6)
        self.assertEqual(rows[0]["LambdaMutationsPerSecond"],200000000)
        with self.assertRaises(ValueError): telemetry.fixed_windows(base,reads,7)
        with self.assertRaises(ValueError): telemetry.bucket_observations(list(reversed(reads)),10,30)
        base[0]["CapturedSourceMutations"]="" # Native not-applicable must stay harmless.
        self.assertEqual(telemetry.fixed_windows(base,reads,10)[0]["CapturedSourceMutations"],1)
        partial=[{"IntervalStartNs":"0","IntervalEndNs":"2",**{k:"1" for k in telemetry.COUNTS}}]
        self.assertEqual(telemetry.fixed_windows(partial,[observation(1)],10,5)[0]["IntervalEndNs"],2)

    def test_outcomes_sustained_vs_quiescent(self):
        run={"LastSuccessfulMutationReturnNs":"100", "LastScheduledArrivalNs":"110", "FinalActiveMutationSequence":"20", "TelemetryWindowNs":"10"}
        m={"State":"Completed","CutoverSequence":"15","ReadyObservedNs":"40","PublicationObservedUpperBoundNs":"50"}
        self.assertEqual(telemetry.convergence_outcome(run,m),"CONVERGED_DURING_LOAD")
        m.update(ReadyObservedNs="101",PublicationObservedUpperBoundNs="102",CutoverSequence="20")
        self.assertEqual(telemetry.convergence_outcome(run,m),"CONVERGED_AFTER_QUIESCENCE")
        m["ReadyObservedNs"]="99"
        self.assertEqual(telemetry.convergence_outcome(run,m),"AMBIGUOUS_PUBLICATION_LOAD_BOUNDARY")
        m.update(State="Cancelled",Reason="delta backlog limit")
        self.assertEqual(telemetry.convergence_outcome(run,m),"BACKLOG_LIMIT_CANCELLED")
        m["Reason"]="migration deadline"
        self.assertEqual(telemetry.convergence_outcome(run,m),"TIMEOUT_CANCELLED")
        run.update(ControlMode="ManualTarget",SettlementNs="5001000000",SettleTimeoutMs="5000")
        m["Reason"]="explicit cancellation"
        self.assertEqual(telemetry.convergence_outcome(run,m),"SETTLEMENT_TIMEOUT_CANCELLED_INFERRED")
        m["State"]="CatchingUp"
        self.assertEqual(telemetry.convergence_outcome(run,m,[observation(99)]),"LOAD_ENDED_WITH_POSITIVE_LAG")
        self.assertEqual(telemetry.convergence_outcome(run,m,[observation(50)]),"NO_TERMINAL_OUTCOME")
        m.update(State="Completed",CutoverSequence="15",ReadyObservedNs="40",PublicationObservedUpperBoundNs="50")
        run["LastScheduledArrivalNs"]="45"
        self.assertEqual(telemetry.convergence_outcome(run,m),"CONVERGED_DURING_OFFERED_BACKLOG_DRAIN")

    def test_coverage_exclusions(self):
        run={"LastSuccessfulMutationReturnNs":"100", "LastScheduledArrivalNs":"110", "LastDispatchNs":"110", "ArrivalMode":"ScheduledOpenLoop", "ExactFinalState":"true","ExactOnce":"true","TeardownComplete":"true"}
        rows=[{"IntervalEndNs":i*10,"ActiveObservationCount":1,"ActiveLagObservationCount":1,"ObservationCount":1,"CapturedSourceMutations":1,"SuccessfulMutations":1,"ReplayApplications":1,"SequenceLag":"2"} for i in range(1,11)]
        self.assertTrue(telemetry.coverage(run,{},rows,"CONVERGED_DURING_LOAD")["valid_g5_trajectory"])
        broken=copy.deepcopy(rows)
        for w in broken: w["ObservationCount"]=0;w["ActiveObservationCount"]=0;w["ActiveLagObservationCount"]=0;w["SequenceLag"]=None
        result=telemetry.coverage(run,{},broken,"CONVERGED_DURING_LOAD")
        self.assertFalse(result["valid_g5_trajectory"])
        self.assertIn("NO_ACTIVE_SEQUENCE_LAG_OBSERVATION",result["exclusion_reasons"])
        run["LastDispatchNs"]="200"
        self.assertIn("SCHEDULER_DELIVERY_INVALID",telemetry.coverage(run,{},rows,"CONVERGED_DURING_LOAD")["exclusion_reasons"])

    def test_deterministic_manifest_counts_and_stopping(self):
        a,b=manifest.make_manifest(),manifest.make_manifest()
        self.assertEqual(a,b)
        saved=json.loads((Path(__file__).resolve().parents[1]/"configs/research_final_manifest.json").read_text())
        self.assertEqual(a,saved)
        self.assertEqual(a["run_counts"],{"G2":80,"G4":400,"G5":240})
        self.assertEqual(manifest.run_count(a["cells"]),720)
        self.assertEqual(len(a["runs"]),720)
        self.assertEqual(len({r["run_id"] for r in a["runs"]}),720)
        first=[r for r in a["runs"] if r["repetition"]==1 and r["cell_id"].startswith("direction-cost")]
        second=[r for r in a["runs"] if r["repetition"]==2 and r["cell_id"].startswith("direction-cost")]
        self.assertIn("-latency-",first[0]["cell_id"])
        self.assertIn("-convergence-",second[0]["cell_id"])
        for c in a["cells"]:
            if c["research_gap"]=="G5":
                self.assertEqual(c["stopping_rule"]["operations"],c["offered_ops_s"]*2)
                self.assertTrue(c["stopping_rule"]["continue_after_migration_completion"])
        bad=copy.deepcopy(a["cells"]);bad[0]["seeds"].pop()
        with self.assertRaises(ValueError):manifest.run_count(bad)


if __name__ == "__main__": unittest.main()
