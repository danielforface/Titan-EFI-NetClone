"""PXE receiver GUI must show live transport, RAM and disk metrics."""
from pathlib import Path
import unittest
S=(Path(__file__).resolve().parents[1]/"NetClonePkg"/"NetCloneApp.c").read_text(encoding="utf-8")
class ReceiveTelemetry(unittest.TestCase):
  def test_ui_has_independent_network_and_disk_ledgers(self):
    self.assertIn("NC_CLIENT_LIVE_METRICS",S)
    self.assertIn("DatagramCount=RxPacketCount",S)
    self.assertIn("OrderedSeq=ExpectedSeq",S)
    self.assertIn("DiskCommitted=BytesWritten",S)
    self.assertIn("NackTxErrors=gNetCloneClientNackSendFailures",S)
    self.assertIn("RamUsedPct=NcGovMin(UsedPct,100u)",S)
    self.assertIn("RX %lu PKTS",S)
    self.assertIn("KiB/s  |  NACK",S)
  def test_presentation_never_grants_write(self):
    start=S.index("STATIC VOID NcGuiClientProgress(")
    end=S.index("STATIC EFI_STATUS NcGuiRenderServer(",start)
    section=S[start:end]
    self.assertNotIn("WriteBlocks(",section)
    self.assertNotIn("NetCloneDiskWrite(",section)
if __name__=="__main__": unittest.main()
