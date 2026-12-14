"""Sparse EOF: FAST and VERIFY must enforce the exact same footer."""
from pathlib import Path
import unittest
A=(Path(__file__).resolve().parents[1]/"NetClonePkg"/"NetCloneApp.c").read_text(encoding="utf-8")
class SparseEof(unittest.TestCase):
  def test_common_footer_on_both_source_paths(self):
    self.assertIn("NetCloneReadSparseEof(Mp,Done,ExpandedBytes,&Eof)",A)
    self.assertIn("NetCloneReadSparseEof(&Mp,SentBytes,Hdr.DiskBytes,&Rec)",A)
    self.assertIn("SPARSE_EARLY_EOF_OR_TRUNCATED_RECORD",A)
  def test_recheck_is_fail_closed_and_single_part(self):
    self.assertIn("R->PartIndex!=0u || R->File->SetPosition==NULL",A)
    self.assertIn("NC_SPARSE_EOF_REREADS",A)
    self.assertIn("SPARSE_EOF_POSITION_MISMATCH",A)
    self.assertIn("R->LogicalReadOffset=Before",A)
    self.assertIn("R->LogicalReadOffset += (UINT64)ReadSize;",A)
if __name__=="__main__": unittest.main()
