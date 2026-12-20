"""Fail-closed replay-window integration and progress-aware watchdog contract."""
from pathlib import Path
import unittest

ROOT=Path(__file__).resolve().parents[1]
S=(ROOT/"NetClonePkg"/"NetCloneApp.c").read_text(encoding="utf-8")
W=(ROOT/"NetClonePkg"/"NetCloneReplayWindow.h").read_text(encoding="utf-8")

class TestReplayWindowIntegration(unittest.TestCase):
    def test_guard_is_called_before_allocating_next_tx_token(self):
        import re
        a=S.index("STATIC EFI_STATUS NetCloneSendImageFileMulticast(")
        b=S.index("/* Drain ALL async TX",a)
        tx=S[a:b]
        self.assertEqual(tx.count("Status = NetCloneUdp4SendPacket("),3)
        self.assertEqual(len(re.findall(
            r"Status=NcTxPipeGuardReplay\(&TxService,Seq\);\s*"
            r"if\(EFI_ERROR\(Status\)\)break;\s*"
            r"Status = NetCloneUdp4SendPacket\(",tx)),3)
        self.assertLess(tx.index("TxService.Cache=&Retx;"),
                        tx.index("Status=NcTxPipeOpen(Udp4,&TxPipe);"))

    def test_guard_holds_cache_and_services_control(self):
        a=S.index("STATIC EFI_STATUS NcTxPipeGuardReplay(")
        b=S.index("STATIC EFI_STATUS NetCloneUdp4SendPacket(",a)
        guard=S[a:b]
        self.assertIn("Stats->AuthorizedClientKeys",guard)
        self.assertIn("NcReplayUnsafe",guard)
        self.assertIn("NcReplayNeedsCatchup",guard)
        self.assertIn("ReceiverSlots=P->RxWindowSlots",guard)
        self.assertIn("NcReplayEffectiveSlots",guard)
        self.assertIn("NC_REPLAY_RESERVE_SLOTS",guard)
        self.assertIn("NetCloneServerServeNacks",guard)
        self.assertIn("C->Udp4->Poll",guard)
        self.assertIn("EFI_TIMEOUT",guard)
        self.assertIn("REPLAY_WINDOW_ABORT",guard)

    def test_no_progress_not_total_hold_duration(self):
        self.assertIn("NcRecoveryMeaningful(WorstExpected,LastWorstExpected,WorstBytes,LastWorstBytes)",S)
        self.assertIn("NetCloneGetTimeUs()-LastProgressUs>=NC_REPLAY_WATCHDOG_US",S)
        self.assertNotIn("NetCloneGetTimeUs()-StartedUs>=NC_REPLAY_WATCHDOG_US",S)

    def test_silent_recovery_paths(self):
        self.assertIn("NcRecoveryDrive(C,&Recovery,NextSeq",S)
        self.assertIn("NcRecoveryDrive(&TxService,&FinalRecovery,Seq",S)
        self.assertIn("RecoveryHead>ExpectedSeq",S)
        self.assertIn("NcRecoveryBoundHead(ExpectedSeq,RecoveryHead",S)
        self.assertIn("DataSize==NC_STREAM_HEAD_MARKER",S)
        self.assertIn("NowUs+NETCLONE_EOF_REPAIR_GRACE_US",S)
        self.assertIn("NcRecoverySpan(Expected,Head)",S)

    def test_terminal_pipeline_lifetime_and_feedback_first(self):
        a=S.index("/* Drain ALL async TX")
        b=S.index("EndStreamSend:",a)
        final=S[a:b]
        self.assertIn("NcTxPipeDrain(TxPipe",final)
        self.assertNotIn("NcTxPipeClose(",final)
        self.assertIn("gNcActiveTxPipe=TxPipe",final)
        self.assertLess(final.index("NetCloneServerServeNacks(Udp4"),
                        final.index("NcRecoveryDrive(&TxService,&FinalRecovery"))
        self.assertIn("NcFinalRecoveryDue(NowUs,LastFeedbackAdvanceUs,Oldest,EofSeq)",final)
        self.assertIn("NcBatchOffer(gNcBatchRepair,EofSeq",final)
        self.assertIn("NcTxPipeClose(&TxPipe,(BOOLEAN)EFI_ERROR(Status))",S[b:])
    def test_recovery_repair_credit_is_ack_based(self):
        self.assertIn("NcBatchRecoverySet(gNcBatchRepair,RecoveryExpected)",S)
        self.assertIn("NcBatchRecoveryClear(gNcBatchRepair)",S)
        self.assertIn("!NcBatchRecoveryAllows(gNcBatchRepair,Seq)",S)
        self.assertIn("REPLAY_REPAIR_CREDIT",S)
        self.assertIn("NetCloneTankUsedBytes(&Tank)==0ull",S)
    def test_ingress_filter_does_not_ack_unretained_data(self):
        self.assertIn("if(PushOk)NcRxIngressRetained",S)
        self.assertIn("NcRxIngressDecision(P->IngressTags",S)
        self.assertIn("NcRxPublishFloor(&Pump,ExpectedSeq)",S)
        self.assertIn("if(Lagging==0u && !EarlyHold)",S)
        self.assertIn("NcReplayEarlyHold(NextSeq,Expected",S)
        self.assertIn("CLIENT_RX_DEDUP_5S",S)
        self.assertLess(S.index("gBS->CloseEvent(PumpEvent)",S.index("ExitRun:")),
                        S.index("FreePool(Pump.IngressTags)"))
    def test_fresh_feedback_defers_only_speculative_payload(self):
        a=S.index("STATIC VOID NcRecoveryDrive(")
        b=S.index("STATIC EFI_STATUS NcTxPipeGuardReplay(",a)
        drive=S[a:b]
        branch=drive.index("if(DeferSpeculation)return;")
        self.assertLess(drive.index("NC_STREAM_HEAD_MARKER"),branch)
        self.assertLess(drive.index("NC_STREAM_GRANT_MARKER"),branch)
        self.assertGreater(drive.index("NcBatchOffer("),branch)
        self.assertGreater(drive.index("R->LastUnicastUs"),branch)
        self.assertIn("LastForwardMs=P->LastForwardMs",S)
        self.assertIn("NcReplaySeedGrace(HasReport,RecoveryExpected,",S)
        self.assertIn("NcRecoveryDrive(&TxService,&FinalRecovery,Seq,Oldest,Key,HasReport,FALSE)",S)
        self.assertIn("REPLAY_GUARD_RESULT",S)

    def test_replay_margin_enforced(self):
        self.assertIn("#define NC_REPLAY_RESERVE_SLOTS 1024u",W)
        self.assertIn("Distance>=(UINT64)(CacheSlots-Reserve)",W)

if __name__=="__main__":
    unittest.main()
