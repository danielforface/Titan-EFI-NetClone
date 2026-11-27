"""Regression gates for UDP4 receive-buffer ownership and repair-storm bounds.

An actual OVMF run is still required; source-level assertions here protect the
C-side ownership and congestion decisions that caused GitHub Actions #78 to fail.
"""
from pathlib import Path
import unittest

SRC = (Path(__file__).resolve().parents[1] / "NetClonePkg" / "NetCloneApp.c").read_text(encoding="utf-8")
START = SRC.index("STATIC VOID NetCloneServerServeNacks(")
END = SRC.index("\nSTATIC ", START + 30)
NACK = SRC[START:END]


class TestNackOwnership(unittest.TestCase):
    def test_keep_client_address_before_firmware_rx_recycle(self):
        self.assertLess(
            NACK.index("ClientIp = Rx->UdpSession.SourceAddress;"),
            NACK.index("gBS->SignalEvent(Rx->RecycleSignal)"),
        )
        self.assertNotIn("EFI_IPv4_ADDRESS ClientIp = Rx->UdpSession.SourceAddress", NACK)

    def test_nack_processing_is_finite_per_send(self):
        self.assertIn("NcRepairCanContinue((UINT32)Processed,", NACK)
        self.assertIn("ControlBudgetStartUs=NetCloneGetTimeUs()", NACK)

    def test_shared_repair_requires_cache_quorum_and_unicast_fallback(self):
        self.assertIn("NetCloneCohortContains(Stats, ClientIp)", NACK)
        self.assertLess(NACK.index("Cache->Valid[Slot]"),NACK.index("NcGroupRepairObserve("))
        self.assertIn("Action==NC_GROUP_REPAIR_MULTICAST",NACK)
        self.assertIn("NcGroupRepairCommit(&gNcGroupRepair,Want,NowMs",NACK)
        self.assertIn("if(!RetxOk)",NACK)
        self.assertIn("ClientIp,(UINT16)NETCLONE_UDP_PORT",NACK)
        self.assertIn("GroupSuppressed",NACK)

    def test_slow_start_must_precede_auto_tuning(self):
        self.assertIn("UINTN FinalDelay = NC_GOV_START_DELAY_US;", SRC)
        self.assertIn("if (SuggestedDelay > FinalDelay)", SRC)
        self.assertIn("if (FinalDelay < NC_GOV_START_DELAY_US)", SRC)


if __name__ == "__main__":
    unittest.main()
