"""Fail-closed replay-window integration and progress-aware watchdog contract."""
from pathlib import Path
import unittest

ROOT=Path(__file__).resolve().parents[1]
S=(ROOT/"NetClonePkg"/"NetCloneApp.c").read_text(encoding="utf-8")
W=(ROOT/"NetClonePkg"/"NetCloneReplayWindow.h").read_text(encoding="utf-8")

class TestReplayWindowIntegration(unittest.TestCase):
    def test_guard_is_called_before_allocating_next_tx_token(self):
        a=S.rindex("STATIC EFI_STATUS NetCloneUdp4SendPacket(")
        b=S.index("STATIC EFI_STATUS",a+30)
        tx=S[a:b]
        self.assertLess(tx.index("NcTxPipeGuardReplay(Service,*InOutSeq)"),
                        tx.index("NcTxPipeSubmit(gNcActiveTxPipe"))

    def test_guard_holds_cache_and_services_control(self):
        a=S.index("STATIC EFI_STATUS NcTxPipeGuardReplay(")
        b=S.index("STATIC EFI_STATUS NetCloneUdp4SendPacket(",a)
        guard=S[a:b]
        self.assertIn("Stats->AuthorizedClientKeys",guard)
        self.assertIn("NcReplayUnsafe",guard)
        self.assertIn("NC_REPLAY_RESERVE_SLOTS",guard)
        self.assertIn("NetCloneServerServeNacks",guard)
        self.assertIn("C->Udp4->Poll",guard)
        self.assertIn("EFI_TIMEOUT",guard)
        self.assertIn("REPLAY_WINDOW_ABORT",guard)

    def test_no_progress_not_total_hold_duration(self):
        self.assertIn("WorstExpected>LastWorstExpected",S)
        self.assertIn("NetCloneGetTimeUs()-LastProgressUs>=NC_REPLAY_WATCHDOG_US",S)
        self.assertNotIn("NetCloneGetTimeUs()-StartedUs>=NC_REPLAY_WATCHDOG_US",S)

    def test_replay_margin_enforced(self):
        self.assertIn("#define NC_REPLAY_RESERVE_SLOTS 1024u",W)
        self.assertIn("Distance>=(UINT64)(CacheSlots-Reserve)",W)

if __name__=="__main__":
    unittest.main()
