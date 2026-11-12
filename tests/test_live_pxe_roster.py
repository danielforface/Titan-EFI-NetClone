"""Firmware live fleet view: late READY stations remain visible during transfer."""
from pathlib import Path
import unittest
ROOT=Path(__file__).resolve().parents[1]
S=(ROOT/"NetClonePkg"/"NetCloneApp.c").read_text(encoding="utf-8")
C=(ROOT/"NetClonePkg"/"NetCloneServerGui.c").read_text(encoding="utf-8")
H=(ROOT/"NetClonePkg"/"NetCloneServerGui.h").read_text(encoding="utf-8")
class LiveRoster(unittest.TestCase):
  def test_clock_and_new_ready_queue(self):
    self.assertIn("gServerStats->DashServerTickMs=NowMs",S)
    self.assertIn("READY_QUEUED_NEXT_WAVE",S)
    self.assertIn("V.WaitingCount++",S)
    self.assertIn("if(S->AuthorizedCount!=0u && I>=S->AuthorizedCount) continue;",S)
  def test_waiters_not_admitted(self):
    self.assertIn("AlreadyAdmitted",S)
    self.assertIn("V.Fleet[Count].Stage=NC_GUI_STAGE_WAITING",S)
    self.assertIn("UINT32 WaitingCount;",H)
    self.assertIn('S->Sending?"NEXT WAVE":"RECEIVERS READY"',C)
if __name__=="__main__": unittest.main()
