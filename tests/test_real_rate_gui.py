"""GUI must distinguish measured payload speed from pacer estimate."""
from pathlib import Path
import unittest
R=Path(__file__).resolve().parents[1]
C=(R/"NetClonePkg/NetCloneApp.c").read_text(encoding="utf-8")
G=(R/"NetClonePkg/NetCloneServerGui.c").read_text(encoding="utf-8")
H=(R/"NetClonePkg/NetCloneServerGui.h").read_text(encoding="utf-8")
class RealRate(unittest.TestCase):
 def test_server_carries_measured_rate(self):
  self.assertIn("Stats->MeasuredWireKiBps=Perf.NewDataKiBps",C)
  self.assertIn("V.RealWireKiBps=S->MeasuredWireKiBps",C)
  self.assertIn("RealWireKiBps",H)
 def test_rate_units_not_mixed(self):
  self.assertIn('"REAL TX",S->RealWireKiBps,"KIB/S"',G)
  self.assertIn('"PACER KBPS",S->FlowKbps',G)
  self.assertIn('"PACING ESTIMATE / KBPS"',G)
  self.assertIn('"REAL TX KIB/S"',G)
if __name__=="__main__": unittest.main()
