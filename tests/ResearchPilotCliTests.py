import importlib.util
import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import run_research_pilots as pilots
EXECUTABLE = sys.argv.pop()


class ResearchPilotCliTests(unittest.TestCase):
    def test_metadata_sampled_windows_and_reversal(self):
        plan = {"schema_version": 1, "purpose": "pilot",
                "defaults": {"workload": {"initial-size": 128, "operations": 256, "rate": 100000}},
                "cases": [{"name": "sampled", "execution": {"sample-stride": 8}},
                          {"name": "reversal", "workload": {"prefix-operations": 128, "prefix-reads-bps": 8000, "prefix-inserts-bps": 0, "prefix-overwrites-bps": 2000, "prefix-deletes-bps": 0},
                           "execution": {"reversal": "late-replay", "cancel": True}}]}
        with tempfile.TemporaryDirectory() as directory:
            manifest = pilots.execute_plan(EXECUTABLE, Path(directory) / "pilots", plan, "test-label")
            self.assertTrue(all(x["validated"] for x in manifest))
            self.assertNotEqual(manifest[0]["fingerprint"], manifest[1]["fingerprint"])
            result = pilots.verify(Path(directory) / "pilots/001-sampled", manifest[0]["workload"])
            self.assertEqual(result["run"]["AdmissionTimestampsComplete"], "false")
            self.assertEqual(result["windows"][0]["AdmittedCount"], "")
            self.assertEqual(sum(int(w["CompletedCount"]) for w in result["windows"]), 256)
            self.assertLess(int(result["latencies"]["ServiceLatency"]["SampleCount"]), 256)
            self.assertEqual(result["run"]["PerformanceSchemaVersion"],"3")

    def test_final_sweep_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            with self.assertRaises(ValueError):
                pilots.execute_plan(EXECUTABLE, Path(directory) / "never", {"schema_version": 1, "purpose": "final", "cases": [{}]}, "test")
            self.assertFalse((Path(directory) / "never").exists())


if __name__ == "__main__":
    unittest.main()
