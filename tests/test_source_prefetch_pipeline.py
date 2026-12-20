"""Source is streamed from two independent slabs with bounded cooperative reads."""
from pathlib import Path
import unittest
C=(Path(__file__).resolve().parents[1]/"NetClonePkg"/"NetCloneApp.c").read_text(encoding="utf-8")
class SourcePipeline(unittest.TestCase):
  def test_two_ram_slabs_and_adaptive_safe_fallback(self):
    self.assertIn("NETCLONE_BUFFER ReadAheadBuf;",C)
    self.assertIn("8u*1024u*1024u,4u*1024u*1024u,1024u*1024u",C)
    self.assertIn("dualBuffer=%u",C)
    self.assertIn("if(ReadAheadBuf.Aligned!=NULL)",C)
    self.assertIn("MegaBuf=ReadAheadBuf;",C)
    self.assertIn("ReadAheadBuf=Old;",C)
    self.assertIn("NetCloneFreeBuffer(&ReadAheadBuf);",C)
  def test_bounded_incremental_reads_and_late_pxe(self):
    self.assertIn("(PktCounter % 128ull)==0ull",C)
    self.assertIn("if(Want>256u*1024u) Want=256u*1024u",C)
    self.assertIn("NetCloneStreamReadSource(&Mp,&Want,",C)
    self.assertIn("NetCloneServerPumpBootDuringSend();",C)
    self.assertIn("sourceWorstUs=%lu",C)
  def test_eof_never_bypasses_exact_source_byte_count(self):
    self.assertIn("if (!EFI_ERROR(Status) && SentBytes != ExpandedImageBytes)",C)
    self.assertIn("STREAM_SOURCE_LENGTH_MISMATCH",C)
if __name__=="__main__": unittest.main()
