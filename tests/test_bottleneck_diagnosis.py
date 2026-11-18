"""Causal parser contract: never confuse physical goodput with pacer model."""
import sys
import unittest
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from diagnose_bottleneck import analyze, diagnose_sample

BASE = dict(windowMs=5000, wireKiBs=5200, policyKiBs=5703, freshPeers=28,
            cohort=28, configuredBurst=4, configuredDelayUs=1000,
            paceWallMs=3000, paceStallMs=1400, paceControlMs=900,
            pacePollMs=700, sourceReadMs=100, ctrlMs=1000,
            guiMs=100, txCompletionSumMs=4000, txSubmitMs=300,
            txSubmitCalls=4000, txSubmitPeakUs=350,
            txQueuePollMs=150, txQueuePollCalls=250)

class TestCausalDiagnosis(unittest.TestCase):
    def test_missing_one_report_identifies_gate(self):
        x = diagnose_sample({**BASE, "freshPeers": 27})
        self.assertIn("RECEIVER_FEEDBACK_INCOMPLETE", x["observations"])
        self.assertIn("COHORT_BURST_FOUR_CLAMP", x["observations"])
        self.assertIn("OBSERVED_RATE_NEAR_PACING_ENVELOPE", x["observations"])

    def test_no_report_is_not_misread_as_proven_link(self):
        x = diagnose_sample({**BASE, "freshPeers": 0, "wireKiBs": 200})
        self.assertIn("FEEDBACK_SAFETY_PACING", x["observations"])
        self.assertNotIn("OBSERVED_RATE_NEAR_PACING_ENVELOPE", x["observations"])

    def test_poll_overhead_and_disk_source_are_distinct(self):
        x = diagnose_sample({**BASE, "pacePollMs": 2300,
                             "sourceReadMs": 2250})
        self.assertIn("PACER_UDP_POLL_COST_SIGNIFICANT", x["observations"])
        self.assertIn("SOURCE_READ_COST_SIGNIFICANT", x["observations"])

    def test_firmware_tx_call_attribution(self):
        x = diagnose_sample({**BASE, "txSubmitMs": 2400,
                             "txQueuePollMs": 2100})
        self.assertIn("FIRMWARE_TRANSMIT_CALL_COST_SIGNIFICANT", x["observations"])
        self.assertIn("FIRMWARE_TX_QUEUE_POLL_COST_SIGNIFICANT", x["observations"])

    def test_short_firmware_lines_survive_gop_interleaving(self):
        core_keys = ("windowMs", "wireKiBs", "policyKiBs",
                     "paceWallMs", "paceStallMs", "paceControlMs", "pacePollMs",
                     "freshPeers", "cohort", "stalledPeers")
        detail_keys = ("sourceReadMs", "guiMs", "ctrlMs", "txCompletionSumMs",
                       "txSubmitMs", "txSubmitCalls", "txSubmitPeakUs",
                       "txQueuePollMs", "txQueuePollCalls")
        core = "NET_CAUSAL_5S " + " ".join(
            f"{key}={BASE.get(key, 0)}" for key in core_keys
        )
        detail = "NET_CAUSAL_DETAIL_5S delayUs=1000 burst=4 worstLossPm=0 " + " ".join(
            f"{key}={BASE[key]}" for key in detail_keys
        )
        sample = analyze(core + "\\n" + "\\x1b[01;01HGRAPHICS\\n" + detail + "\\n")
        self.assertEqual(sample["sampleCount"], 1)
        assessment = sample["samples"][0]["assessment"]
        self.assertNotEqual(assessment["confidence"], "INSUFFICIENT")
        self.assertEqual(assessment["wireKiBs"], 5200)

    def test_missing_samples_fail_to_claim_causation(self):
        self.assertEqual(analyze("normal preflight\n")["status"],
                         "NO_CAUSAL_SAMPLES")
        self.assertEqual(diagnose_sample({"wireKiBs": 120})["confidence"],
                         "INSUFFICIENT")

    def test_real_log_format(self):
        line = "NET_CAUSAL_5S " + " ".join(
            f"{key}={value}" for key, value in BASE.items()
        ) + " note=SUMS_OVERLAP_NOT_ADDITIVE\n"
        output = analyze(line)
        self.assertEqual(output["sampleCount"], 1)
        sample = output["samples"][0]
        self.assertEqual(sample["raw"]["freshPeers"], 28)
        self.assertEqual(sample["assessment"]["wireKiBs"], 5200)

if __name__ == "__main__":
    unittest.main()
