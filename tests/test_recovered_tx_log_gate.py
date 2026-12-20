import tempfile
import unittest
from pathlib import Path
from test_runner import _scan_patterns

class RecoveryLogGate(unittest.TestCase):
    def scan(self, text):
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "server.txt"
            p.write_text(text)
            return _scan_patterns(p)["errors"]
    retry = "TX_FORWARD_RETRY seq=5680 attempt=1 status=Device Error\n"
    proof = ("TX_RETRY_RESULT accepted=1 recovered=1 exhausted=0 pollFaults=0\n"
             "TX_PIPE_RESULT submitted=20 completed=20 maxActive=0 status=Success\n")
    def test_recovered_error(self):
        self.assertFalse(self.scan(self.retry + self.proof))
    def test_missing_or_invalid_proof(self):
        for suffix in ("", self.proof.replace("exhausted=0", "exhausted=1"),
                       self.proof.replace("completed=20", "completed=19"),
                       self.proof.replace("status=Success", "status=Device Error"),
                       self.proof + self.proof):
            self.assertTrue(self.scan(self.retry + suffix))
    def test_unrelated_failure_still_fails(self):
        self.assertTrue(self.scan(self.retry + self.proof + "STREAM_ABORT status=Device Error\n"))
