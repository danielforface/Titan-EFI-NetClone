"""Static regression: measured fast path and control-service fairness."""
from pathlib import Path
import unittest
R=Path(__file__).resolve().parents[1]
S=(R/"NetClonePkg/NetCloneApp.c").read_text(encoding="utf-8")
P=(R/"NetClonePkg/NetCloneFastPath.h").read_text(encoding="utf-8")
class Fastpath(unittest.TestCase):
 def test_measure_and_report_real_stream_phases(self):
  for text in ("NET_PATH_5S","NET_PHY_INFO negotiatedMbps=UNKNOWN",
               "HotpathTxWaitUs+=Us","HotpathCtrlUs+=NetCloneGetTimeUs()-ProfileEnterUs",
               "Stats->HotpathGuiUs+=PaintUs","HotpathPrevSourceUs"):
   self.assertIn(text,S)
  self.assertEqual(S.count("NcFastpathSpreadBudgetUs((UINT32)EffDelayUs,(UINT32)EffBurst,PktCounter)"),3)
  self.assertEqual(S.count("NcStreamMeasuredPace(Udp4,CtrlSock,&Retx,Stats,PaceUs,PaceGroupBeginUs);"),3)
  self.assertEqual(S.count("(PktCounter % 32ull) == 0"),3)
  self.assertEqual(S.count("Stats->HotpathPaceUs+=(UINT64)DelayUs;"),1)
  for phase in ("PaceActualUs","PaceControlUs","PacePollUs","PaceStallUs","NET_CAUSAL_5S"):
   self.assertIn(phase,S)
  self.assertIn("NcFastpathPaceRemainingUs((UINT32)DelayUs",S)
  self.assertIn("NetCloneServerServeNacks(Udp4,CtrlSock,Cache,Stats)",S)
  self.assertIn("(VOID)Udp4->Poll(Udp4)",S)
 def test_rx_fairness_across_three_forward_loops(self):
  self.assertEqual(S.count("NcFastpathControlDue(PktCounter,CtrlSock->RxDone"),3)
  self.assertIn("CtrlSock->RxDone",S)
  self.assertIn("NetCloneUdp4CancelAndDrain",S)
  self.assertIn("NC_FASTPATH_CTRL_INTERVAL_PKTS 1ull",P)
 def test_pacing_counts_work_before_sleep(self):
  self.assertIn("WholeBegin-GroupBeginUs",S)
  self.assertEqual(S.count("PaceUs,PaceGroupBeginUs);PaceGroupBeginUs=NetCloneGetTimeUs();"),3)
 def test_shared_repair_ownership(self):
  H=(R/"NetClonePkg/NetCloneUdpTxPipeline.h").read_text(encoding="utf-8")
  a=H.index("STATIC EFI_STATUS NcTxPipeTryRepair(")
  b=H.index("STATIC EFI_STATUS NcTxPipeDrain(",a)
  body=H[a:b]
  self.assertIn("NcTxLedgerReserve",body)
  self.assertIn("CopyMem(P->Packet,Packet,Len)",body)
  self.assertIn("NcTxLedgerSubmit",body)
  self.assertNotIn("NcTxPipePump(",body)
  self.assertNotIn("McastBytesSent",body)
  self.assertIn("NcBatchFlight(gNcBatchRepair,Seq)",S)
  self.assertIn("NcBatchDone(gNcBatchRepair,P->Sequence",H)
  self.assertIn("Q->Service=NULL",H)
 def test_never_fake_phy_speed(self):
  self.assertIn("UNKNOWN_IN_UEFI_SNP",S)
  self.assertNotIn("negotiatedMbps=1000",S)
if __name__=="__main__":unittest.main()
