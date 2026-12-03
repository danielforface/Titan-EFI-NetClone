import tempfile, unittest
from pathlib import Path
from host.udp_image import run
class UDPImageTest(unittest.TestCase):
    def test_multicast_repair_full_image(self):
        with tempfile.TemporaryDirectory() as t:
            r=run(Path(t))
        self.assertEqual(r["verified"],28)
        self.assertEqual(r["healthy_primary_complete"],27)
        self.assertGreater(r["unicast_sent"],0)
