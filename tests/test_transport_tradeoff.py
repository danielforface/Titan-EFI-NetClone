"""Regression checks for model invariants. These are not UEFI timings."""
import unittest
from tools import transport_tradeoff as t


class TestTransportTradeoff(unittest.TestCase):
    def test_common_burst_and_isolated_burst(self):
        for case, copies in (("one_burst", 32), ("shared_burst", 896)):
            group = t.run(28, case, "group", t.SEED)
            route = t.run(28, case, "route", t.SEED)
            self.assertEqual(group["repair_deliveries"], 896)
            self.assertEqual(route["repair_deliveries"], copies)
            self.assertEqual(route["tx_wire_bytes"], group["tx_wire_bytes"])
            self.assertEqual(route["repair_tx"], 32)

    def test_single_snapshot_cannot_predict_a_later_hole(self):
        rows = [[0, 2], [1], []]
        self.assertEqual(t.plan(rows, "group")[2], 9)
        self.assertEqual(t.plan(rows, "frontier")[2], 7)
        self.assertEqual(t.plan(rows, "route")[2], 3)
        self.assertEqual(t.plan([[0], [0], []], "frontier")[2], 3)

    def test_interleaved_parity_covers_burst(self):
        self.assertEqual(t.run(28, "shared_burst", "coded8", t.SEED)["repair_tx"], 0)
        self.assertLess(t.run(28, "clean", "coded8", t.SEED)["upper_mbps"],
                        t.run(28, "clean", "route", t.SEED)["upper_mbps"])

    def test_conditional_repair_does_not_expand_egress(self):
        self.assertEqual(t.plan([[0], [1]], "on_demand"), (2, 1, 2, 1))
        self.assertEqual(t.plan([[0], [1], []], "on_demand"), (2, 2, 2, 0))
        self.assertEqual(t.plan([[0, 1], [0, 1]], "on_demand"), (2, 2, 4, 0))
        self.assertEqual(t.plan([list(range(9)), list(range(10, 19))], "on_demand"),
                         (2, 18, 18, 0))

    def test_control_and_replay_are_different_costs(self):
        self.assertEqual(t.baseline_controls(28)["ncfb_bps"], 474880)
        self.assertEqual(t.baseline_controls(28)["progress_increment_bps"], 53760)
        self.assertEqual(t.memory(8192)["hold_credit_records"], 3584)
        self.assertLess(t.memory(8192)["hold_credit_ms"], 50)
