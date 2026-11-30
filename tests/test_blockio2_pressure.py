"""BlockIo2 reports measured queue occupancy, not fake in-flight pressure."""
from pathlib import Path
import re
import unittest

SOURCE=(Path(__file__).resolve().parents[1]/"NetClonePkg"/"NetCloneApp.c").read_text(encoding="utf-8")

class BlockIo2PressureRegression(unittest.TestCase):
    def test_inflight_does_not_fabricate_mild_congestion(self):
        self.assertNotIn("UsedPct = NcGovMax(UsedPct, 65u)", SOURCE)
        self.assertIn("NetCloneTankUsedBytes(&Tank)", SOURCE)
        self.assertIn("DiskOffset * 100ull", SOURCE)
        self.assertIn("ReorderOccupied * 100u", SOURCE)

    def test_real_disk_wait_still_signals_severe_pressure(self):
        self.assertRegex(SOURCE, re.compile(
            r"NetCloneClientSendFeedback\(Udp4, ExpectedSeq, 95u,"
        ))
        self.assertIn("NetCloneAsyncDiskWaitForCommit", SOURCE)

    def test_no_changes_to_critical_fail_closed_policy(self):
        self.assertIn("Tank.CriticalOverflow != 0", SOURCE)
        self.assertIn("NetCloneCohortFullyFlushed", SOURCE)
        self.assertIn("NETCLONE_REAL_STREAM_STALL_ABORT_US", SOURCE)

if __name__ == "__main__":
    unittest.main()
