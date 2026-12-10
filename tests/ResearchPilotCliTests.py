import importlib.util
import csv
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import run_research_pilots as pilots
EXECUTABLE = sys.argv.pop()


class ResearchPilotCliTests(unittest.TestCase):
    def test_scalability_preserves_trace_and_checks_sequence(self):
        with tempfile.TemporaryDirectory() as directory:
            args = [EXECUTABLE, "--scalability", "true", "--backend-comparison", "true",
                    "--backend", "online", "--initial", "bplus", "--target", "pgm", "--start-id", "65",
                    "--initial-size", "128", "--operations", "128", "--rate", "20000", "--profile", "full",
                    "--reads-bps", "5000", "--inserts-bps", "0", "--overwrites-bps", "5000",
                    "--deletes-bps", "0", "--key-selection", "hot"]
            fingerprints = set()
            for count in (1, 2, 4, 8):
                path = Path(directory) / str(count)
                subprocess.run([*args, "--clients", str(count), "--output", str(path)], timeout=10,
                               check=True, capture_output=True, text=True)
                run = pilots.one_csv(path / "performance_run.csv")
                fingerprints.add(run["TraceFingerprint"])
                self.assertEqual(run["ExpectedActiveMutationSequence"], "192")
                self.assertEqual(run["FinalActiveMutationSequence"], "192")
                self.assertEqual(pilots.one_csv(path / "backend_comparison.csv")["FinalActiveFamily"], "PGM")
                with (path / "performance_operations.csv").open(newline="") as stream:
                    operations = list(csv.DictReader(stream))
                self.assertEqual([int(op["Client"]) for op in operations], [i % count for i in range(128)])
                self.assertEqual(sorted(int(op["LogicalMutationSequence"]) for op in operations
                                        if op["LogicalMutationSequence"]), list(range(129, 193)))
            self.assertEqual(len(fingerprints), 1)

    def test_fixed_official_concurrent_hot_overwrites(self):
        with tempfile.TemporaryDirectory() as directory:
            args = [EXECUTABLE, "--scalability", "true", "--backend-comparison", "true", "--backend", "official",
                    "--initial", "official", "--initial-size", "16384", "--operations", "3072", "--clients", "8",
                    "--rate", "128000", "--profile", "full", "--key-selection", "hot", "--seed", "10190",
                    "--reads-bps", "1700", "--ranges-bps", "300", "--inserts-bps", "0", "--overwrites-bps", "8000",
                    "--deletes-bps", "0", "--spin-us", "50"]
            for repetition in range(3):
                path = Path(directory) / str(repetition)
                result = subprocess.run([*args, "--output", str(path)], timeout=12, capture_output=True, text=True)
                if "OfficialDynamicPGM backend unavailable" in result.stderr:
                    self.assertNotEqual(result.returncode, 0)
                    self.assertFalse(path.exists())
                    return
                self.assertEqual(result.returncode, 0, result.stderr)
                record = pilots.one_csv(path / "performance_run.csv")
                self.assertEqual(record["ExactFinalState"], "true")
                self.assertEqual(record["ExactOnce"], "true")

    def test_native_dataset_keys_and_rejections(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            keys = root / "sample.keys"
            args = [EXECUTABLE, "--key-file", str(keys), "--initial-size", "4", "--operations", "32",
                    "--reads-bps", "3000", "--ranges-bps", "3000", "--inserts-bps", "0",
                    "--overwrites-bps", "4000", "--deletes-bps", "0", "--hit-bps", "5000",
                    "--backend", "pgm", "--backend-comparison", "true", "--checked-replies", "true",
                    "--profile", "full"]
            keys.write_text("-2147483648\n-1000\n90000\n2147483647\n", encoding="ascii")
            output = root / "checked"
            subprocess.run([*args, "--output", str(output)], check=True, capture_output=True, text=True, timeout=10)
            self.assertEqual(pilots.one_csv(output / "backend_comparison.csv")["ReplyMismatches"], "0")
            self.assertEqual(pilots.one_csv(output / "performance_run.csv")["TraceGenerator"],
                             "ResearchDatasetUniformKeysV1")
            for contents in ("1\n2\n2\n4\n", "1\n3\n2\n4\n", "1\n2\n3\n2147483648\n", "1\n2\n3\n"):
                keys.write_text(contents, encoding="ascii")
                result = subprocess.run([*args, "--trace-only", "true"], capture_output=True, text=True, timeout=10)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("Dataset key", result.stderr)

    def test_checked_backend_comparison(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            args = [EXECUTABLE, "--initial-size", "128", "--operations", "128", "--rate", "8000",
                    "--backend-comparison", "true", "--checked-replies", "true", "--profile", "full",
                    "--key-selection", "hot", "--ranges-bps", "1000", "--reads-bps", "1000"]
            fingerprint = subprocess.check_output([*args, "--trace-only", "true"], text=True).strip()
            arms = [("pgm", "pgm", "bplus", "PGM"), ("online", "bplus", "pgm", "PGM")]
            fixed = root / "official-fixed"
            result = subprocess.run([*args, "--backend", "official", "--output", str(fixed)],
                                    capture_output=True, text=True, timeout=10)
            if result.returncode == 0:
                proof = pilots.one_csv(fixed / "backend_comparison.csv")
                self.assertEqual(proof["FinalActiveFamily"], "OfficialDynamicPGM")
                self.assertEqual(proof["ReplyMismatches"], "0")
                self.assertGreater(int(proof["FinalBackendIndexStructureBytes"]), 0)
                arms += [("online", "bplus", "official", "OfficialDynamicPGM"),
                         ("online", "official", "bplus", "BPlusTree")]
            else:
                self.assertIn("OfficialDynamicPGM backend unavailable", result.stderr)
                self.assertFalse(fixed.exists())
            for number, (arm, initial, target, final) in enumerate(arms):
                path = root / str(number)
                subprocess.run([*args, "--backend", arm, "--initial", initial, "--target", target,
                                "--output", str(path)], check=True, capture_output=True, text=True, timeout=10)
                proof = pilots.one_csv(path / "backend_comparison.csv")
                self.assertEqual(proof["CheckedReplies"], "true")
                self.assertEqual(proof["ReplyMismatches"], "0")
                self.assertEqual(proof["FinalActiveFamily"], final)
                self.assertEqual(pilots.one_csv(path / "performance_run.csv")["TraceFingerprint"], fingerprint)
                with (path / "performance_operations.csv").open(newline="") as stream:
                    kinds = {row["OperationKind"] for row in csv.DictReader(stream)}
                self.assertTrue({"point", "range", "overwrite", "delete"} <= kinds)
                if arm == "online" and target == "official":
                    migration = pilots.one_csv(path / "performance_migrations.csv")
                    self.assertEqual(migration["CandidatePgmRebuildCount"], "")
                    self.assertEqual(migration["ModelPrepareNs"], "")

    def test_pressure_checks_authority_and_terminal_cleanup(self):
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / "pressure"
            plan = {"schema_version": 1, "purpose": "calibration",
                    "defaults": {"workload": {"initial-size": 64, "operations": 128, "rate": 10000},
                                 "execution": {"pressure-validation": True}},
                    "cases": [{"name": "forward"}, {"name": "reverse", "execution": {"initial": "pgm"}}]}
            ledger = pilots.execute_plan(EXECUTABLE, output, plan, "test")
            self.assertEqual(ledger[0]["fingerprint"], ledger[1]["fingerprint"])
            for entry, target in zip(ledger, ("PGM", "BPlusTree")):
                run = output / entry["name"]
                proof = pilots.one_csv(run / "pressure_validation.csv")
                self.assertEqual(proof["Valid"], "true")
                self.assertEqual(proof["CutoverCommitted"], "true")
                self.assertEqual(proof["FinalActiveFamily"], target)
                self.assertEqual(proof["OldIndexReclaimed"], "true")
                self.assertEqual(proof["RemainingLog"], "0")
                with (run / "performance_migrations.csv").open(newline="") as stream:
                    header = next(csv.reader(stream))
                    self.assertEqual(len(header), len(set(header)))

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
