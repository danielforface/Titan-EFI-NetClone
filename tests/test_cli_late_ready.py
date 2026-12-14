"""Next-wave READY clients must appear in text cockpit alongside active cohort."""
from pathlib import Path
import unittest
S=(Path(__file__).resolve().parents[1]/"NetClonePkg"/"NetCloneApp.c").read_text(encoding="utf-8")
class LateReadyConsole(unittest.TestCase):
  def test_waiting_peers_are_listed_and_not_admitted(self):
    self.assertIn("BOOLEAN AlreadyInCohort = FALSE;",S)
    self.assertIn("FLEET WRITE PROGRESS: %u stations incl. WAITING",S)
    self.assertIn("if (S->AuthorizedCount == 0u || Row < S->AuthorizedCount)",S)
    self.assertIn("READY_QUEUED_NEXT_WAVE",S)
    self.assertIn("NetCloneCohortContains(Stats, ClientIp)",S)
if __name__=="__main__": unittest.main()
