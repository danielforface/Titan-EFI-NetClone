import tempfile,unittest
from pathlib import Path
from host.async_lab import run,WINDOW
class AsyncLabTests(unittest.TestCase):
    def test_workers_durable_repair(self):
        with tempfile.TemporaryDirectory() as t:r=run(Path(t))
        self.assertEqual(r["verified"],28)
        self.assertEqual(r["healthy_primary_complete"],27)
        self.assertLess(r["slow_primary"],6)
        self.assertGreater(r["unicast_repair_sent"],0)
        self.assertLessEqual(r["max_object_window"],WINDOW)
