"""Feedback must report all RAM backpressure sources and only accepted NACKs."""
from pathlib import Path
import unittest
SOURCE=(Path(__file__).resolve().parents[1]/"NetClonePkg"/"NetCloneApp.c").read_text(encoding="utf-8")
class Backpressure(unittest.TestCase):
  def test_staging_reorder_and_tank_are_all_bounded_in_feedback(self):
    self.assertIn("NetCloneTankUsedBytes(&Tank)",SOURCE)
    self.assertIn("Backlogged * 100u / NETCLONE_RX_REORDER_WINDOW",SOURCE)
    self.assertIn("DiskBufPct",SOURCE)
    self.assertIn("AsyncDisk.InFlight",SOURCE)
    self.assertIn("LastFeedbackSentUs >= 200000ull",SOURCE)
  def test_nacks_count_successful_uefi_sends_only(self):
    start=SOURCE.index("STATIC VOID NetCloneClientSendNack(")
    end=SOURCE.index("STATIC VOID NetCloneClientSendSelectiveNacks(",start)
    body=SOURCE[start:end]
    self.assertIn("if (!EFI_ERROR(Tx))",body)
    self.assertIn("gNetCloneClientNackSendFailures++",body)
if __name__=="__main__": unittest.main()
