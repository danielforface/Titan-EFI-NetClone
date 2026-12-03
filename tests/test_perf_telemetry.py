"""Cross-platform source guards for passive field diagnostics."""
from pathlib import Path
import unittest
ROOT=Path(__file__).resolve().parents[1]
C=(ROOT/"NetClonePkg"/"NetCloneApp.c").read_text(encoding="utf-8")
H=(ROOT/"NetClonePkg"/"NetClonePerfTelemetry.h").read_text(encoding="utf-8")
class PerformanceAudit(unittest.TestCase):
  def test_transport_disk_and_ram_diagnostics_independent(self):
    self.assertIn("#define NC_PERF_WINDOW_MS 5000u", H)
    self.assertIn("NET_PERF_5S dataKiBs=", C)
    self.assertIn("diskMinKiBs=", C)
    self.assertIn("nackPerSec=", C)
    self.assertIn("worstLossPm=", C)
    self.assertIn("NcPerfReset(&Stats->Perf)", C)
  def test_sampling_is_passive(self):
    self.assertNotIn("gBS->Stall(",H)
    self.assertNotIn("NcGovTune(",H)
if __name__=="__main__": unittest.main()
