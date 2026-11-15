"""A lifetime contract for firmware-owned UDP4 receive tokens."""
from pathlib import Path
import unittest
APP=(Path(__file__).resolve().parents[1]/"NetClonePkg"/"NetCloneApp.c").read_text(encoding="utf-8")
class UdpRxTeardown(unittest.TestCase):
 def test_shutdown_cancels_every_pending_token_before_free(self):
  self.assertIn("NetCloneRxRingQuiesce(",APP)
  self.assertIn("Udp4->Cancel(Udp4,&RxRing[I].Token)",APP)
  self.assertIn("RxRing[I].Ctx.Done",APP)
  self.assertIn("RX_TEARDOWN_OK",APP)
  self.assertIn("RX_TEARDOWN_LIFETIME_RETAINED",APP)
 def test_no_early_free_in_success_path(self):
  exit_body=APP[APP.index(" ExitRun:"):APP.index(" return Status;",APP.index(" ExitRun:"))]
  self.assertLess(exit_body.index("NetCloneRxRingQuiesce(Udp4,RxRing"),
                  exit_body.index("FreePages(Tank.AllocBase"))
  self.assertLess(exit_body.index("NetCloneRxRingQuiesce(Udp4,RxRing"),
                  exit_body.index("FreePool(RxRing)"))
  self.assertIn("if (RxRing != NULL && RxSafeToFree)",exit_body)
 def test_pump_stop_before_cancel(self):
  part=APP[APP.index(" ExitRun:"):APP.index("  // Never hide a scheduled-versus-committed discrepancy.",APP.index(" ExitRun:"))]
  self.assertLess(part.index("SetTimer(PumpEvent, TimerCancel"),
                  part.index("NetCloneRxRingQuiesce(Udp4,RxRing"))
 def test_shared_rx_slot_layout_not_two_local_copies(self):
  self.assertEqual(APP.count("} NETCLONE_RX_SLOT;"),1)
  self.assertNotIn("NETCLONE_RX_SLOT_LOCAL",APP)
if __name__=="__main__":
 unittest.main()
