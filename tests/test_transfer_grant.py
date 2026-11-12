"""Receiving multicast is never enough to authorize a destructive disk restore."""
import unittest
from pathlib import Path
S=(Path(__file__).resolve().parents[1]/"NetClonePkg"/"NetCloneApp.c").read_text(encoding="utf-8")
H=(Path(__file__).resolve().parents[1]/"NetClonePkg"/"NetCloneStreamContract.h").read_text(encoding="utf-8")
class PerClientGrant(unittest.TestCase):
  def test_v3_grant_and_image_size_bound(self):
    self.assertIn("#define NETCLONE_READY_VERSION 3u",S)
    self.assertIn("#define NC_STREAM_GRANT_MARKER 0xFFFFFFFBu",H)
    self.assertIn("TRANSFER_GRANTS_SENT",S)
    self.assertIn("TRANSFER_GRANT_RECEIVED",S)
    self.assertIn("GrantedImageBytes != ExpectedImageBytes",S)
  def test_no_grant_no_disk_write(self):
    self.assertIn("WAITING_FOR_TRANSFER_GRANT",S)
    self.assertIn("NetCloneTankConsumeCurrent(&Tank, &TankHdr);",S)
if __name__=="__main__": unittest.main()
