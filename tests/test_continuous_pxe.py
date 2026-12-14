"""Continuous PXE event-loop regression contracts."""
import unittest
from pathlib import Path
SRC=(Path(__file__).resolve().parents[1]/"NetClonePkg"/"NetCloneApp.c").read_text(encoding="utf-8")
class ContinuousPxeTests(unittest.TestCase):
    def test_shared_pxe_service_idle_and_sending(self):
        self.assertIn("STATIC EFI_STATUS NetCloneServicePxeOnce(",SRC)
        self.assertEqual(SRC.count("// DHCP packet ready?"),1)
        self.assertIn("NetCloneServicePxeOnce(&PxeService, TickMs)",SRC)
        self.assertIn("NetCloneServerPumpBootDuringSend();",SRC)
        self.assertIn("Ctx->InPump",SRC)
    def test_frozen_cohort_and_new_queue(self):
        self.assertIn("NetCloneCohortContains(gServerStats, Rx->UdpSession.SourceAddress)",SRC)
        self.assertIn("READY_QUEUED_NEXT_WAVE",SRC)
        self.assertIn("PxeService.AdmissionClosed = TRUE;",SRC)
        self.assertIn("PxeService.AdmissionClosed = FALSE;",SRC)
    def test_real_clock(self):
        self.assertIn("TickMs = (UINT32)(NetCloneGetTimeUs() / 1000ull);",SRC)
        self.assertNotIn("    TickMs++;",SRC)
if __name__=="__main__": unittest.main()
