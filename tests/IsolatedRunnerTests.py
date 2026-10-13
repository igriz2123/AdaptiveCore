import importlib.util
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
sys.dont_write_bytecode = True

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("runner", ROOT / "scripts/run_isolated_experiments.py")
runner = importlib.util.module_from_spec(spec)
spec.loader.exec_module(runner)
EXECUTABLE = sys.argv.pop() if len(sys.argv) > 1 else None


class RunnerTests(unittest.TestCase):
    def test_balanced_order(self):
        items = ("A", "B", "C", "D")
        orders = [runner.rotating_order(items, index) for index in range(4)]
        self.assertEqual(orders[1], ["B", "C", "D", "A"])
        for position in range(4):
            self.assertEqual({order[position] for order in orders}, set(items))
        self.assertEqual(orders[0], runner.rotating_order(items, 4))

    def test_failure_and_no_overwrite(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            with self.assertRaises(runner.ChildRunError) as error:
                runner.execute_child([sys.executable, "-c", "import sys; sys.exit(7)"], root / "failed")
            self.assertEqual(error.exception.code, 7)
            with self.assertRaises(runner.ChildRunError) as timeout:
                runner.execute_child([sys.executable, "-c", "import time; time.sleep(10)"], root / "timeout", 0.1)
            self.assertEqual(timeout.exception.code, 124)
            with self.assertRaises(FileExistsError):
                runner.execute_child([sys.executable, "-c", "pass"], root / "failed")
            with patch.object(runner, "execute_child", side_effect=runner.ChildRunError(9, "test")):
                with self.assertRaises(runner.ChildRunError):
                    runner.run_batch(EXECUTABLE, root / "batch", ("bplus",), ("instrumented",), 1, [])
            self.assertEqual(json.loads((root / "batch/execution_manifest.json").read_text())["runs"][0]["exit_status"], 9)

    def test_real_children(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp) / "isolated results with spaces"
            args = ["--initial-size", "8", "--phases", "8,8,8", "--run-id", 'quoted,"run"', "--source-label", "test"]
            result = runner.run_batch(EXECUTABLE, root, ("bplus", "pgm"), ("instrumented",), 1, args)
            self.assertEqual([run["exit_status"] for run in result["runs"]], [0, 0])
            with self.assertRaises(FileExistsError):
                runner.run_batch(EXECUTABLE, root, ("bplus",), ("instrumented",), 1, args)
            with self.assertRaises(runner.ChildRunError):
                runner.run_batch(EXECUTABLE, Path(temp) / "bad-child", ("invalid",), ("instrumented",), 1, args)
            completed = subprocess.run([EXECUTABLE, "--tier", "instrumented", "--output", str(Path(temp) / "multi")], capture_output=True)
            self.assertNotEqual(completed.returncode, 0)


if __name__ == "__main__":
    unittest.main()
