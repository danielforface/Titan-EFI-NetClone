"""The one-READY cohort must use the same destination for DATA and markers."""
import unittest
from pathlib import Path
S=(Path(__file__).resolve().parents[1]/"NetClonePkg"/"NetCloneApp.c").read_text(encoding="utf-8")
class UnicastTest(unittest.TestCase):
  def test_target(self):
    self.assertIn("STATIC EFI_IPv4_ADDRESS NetCloneStreamDestination(VOID)",S)
    self.assertIn("Session.DestinationAddress = NetCloneStreamDestination();",S)
    self.assertIn("NETCLONE_UDP_PORT, NetCloneStreamDestination(),",S)
    self.assertIn("STREAM_TRANSPORT=%s",S)
  def test_ram_backed_cache(self):
    self.assertIn("{65536u, 32768u, 16384u, 8192u}",S)
    self.assertIn("RETX_CACHE_CAPACITY",S)
if __name__=="__main__": unittest.main()
