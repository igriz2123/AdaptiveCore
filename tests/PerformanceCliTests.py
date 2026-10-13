import csv
import importlib.util
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("cases", ROOT / "scripts/run_performance_cases.py")
cases = importlib.util.module_from_spec(spec)
spec.loader.exec_module(cases)
EXECUTABLE = sys.argv.pop()


class PerformanceCliTests(unittest.TestCase):
    def test_scheduled_schema_and_timestamp_arithmetic(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "performance output with spaces"
            arguments = ["--backend", "online", "--arrival", "scheduled", "--rate", "5000", "--clients", "4",
                         "--initial-size", "8", "--phases", "8,8,8", "--manual-start-id", "1", "--window-ms", "1",
                         "--source-label", 'label,"quoted"']
            manifest = cases.execute_plan(EXECUTABLE, root, [{"name": "scheduled", "arguments": arguments}])
            self.assertEqual(manifest[0]["exit_status"], 0)
            result = root / "001-scheduled"
            data = cases.read_result(result)
            self.assertEqual(data["run"]["ExecutionMode"], "Performance")
            self.assertEqual(data["run"]["ConcurrentReadResultsChecked"], "false")
            with (result / "performance_operations.csv").open(newline="") as stream:
                operations = list(csv.DictReader(stream))
            self.assertEqual([int(row["OperationId"]) for row in operations], list(range(1, 25)))
            for row in operations:
                self.assertEqual(int(row["ResponseLatencyNs"]), int(row["QueueDelayNs"]) + int(row["ServiceLatencyNs"]))
                self.assertGreaterEqual(int(row["SchedulerLatenessNs"]), 0)
            completed = subprocess.run([EXECUTABLE, *arguments, "--output", str(result)], capture_output=True)
            self.assertNotEqual(completed.returncode, 0)

    def test_disabled_samples_and_failure_propagation(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            arguments = ["--initial-size", "8", "--phases", "8,8,8", "--arrival", "direct", "--latency", "false", "--telemetry", "false"]
            cases.execute_plan(EXECUTABLE, root / "direct", [{"name": "direct", "arguments": arguments}])
            data = cases.read_result(root / "direct/001-direct")
            self.assertEqual(data["latencies"]["ServiceLatency"]["MeanNs"], "")
            with self.assertRaises(RuntimeError):
                cases.execute_plan(EXECUTABLE, root / "failed", [{"name": "invalid", "arguments": ["--rate", "-1", "--arrival", "scheduled"]}])
            manifest = json.loads((root / "failed/execution_manifest.json").read_text())
            self.assertNotEqual(manifest[0]["exit_status"], 0)


if __name__ == "__main__":
    unittest.main()
