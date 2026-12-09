"""Focused checks for offline pressure inference and preserved outcome denominators."""
from pathlib import Path
import sys
import unittest

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1]/"scripts"))
from analyze_g5_pressure import AFTER, BACKLOG, DURING, discordance, exact_interval, holm, paired


class PressureInferenceTests(unittest.TestCase):
    def test_guard_and_fast_outcomes_remain_in_primary_denominator(self):
        high = {1: {"outcome": BACKLOG}, 2: {"outcome": BACKLOG}, 3: {"outcome": AFTER}}
        low = {1: {"outcome": DURING}, 2: {"outcome": DURING}, 3: {"outcome": AFTER}}
        result = discordance(high, low, "high_minus_low", "high", "low")
        self.assertEqual((result["n"],result["a_only"],result["b_only"],result["neither_during"]),(3,0,2,1))
        self.assertAlmostEqual(result["paired_proportion_difference"],-2/3)
        self.assertEqual(result["p"],.5)

    def test_holm_and_exact_intervals(self):
        rows = [{"p":2/(2**20)}, {"p":1.}, {"p":1.}]
        holm(rows)
        self.assertEqual([r["p_holm"] for r in rows],[6/(2**20),1.,1.])
        self.assertAlmostEqual(exact_interval(20,20)[0],.025**(1/20))
        self.assertAlmostEqual(exact_interval(0,20)[1],1-.025**(1/20))

    def test_missing_paired_metric_is_not_a_zero(self):
        a = {1: {"stage": 6.}, 2: {"stage":None}, 3: {"stage":9.}}
        b = {1: {"stage": 2.}, 2: {"stage":4.}, 3: {"stage":3.}}
        result = paired(a,b,"stage","observed_stage",("a","b"))
        self.assertEqual(result["n"],2)
        self.assertEqual(result["mean"],5.)
        self.assertLessEqual(result["ci_low"],result["mean"])
        self.assertGreaterEqual(result["ci_high"],result["mean"])


if __name__ == "__main__":
    unittest.main()
