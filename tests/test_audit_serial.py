"""Do not close guests on a fragmented digest, or accept an incomplete audit."""
import unittest
import test_runner as runner


class AuditSerial(unittest.TestCase):
    def test_every_fragment_of_full_record(self):
        digest = b"f18a90a23a3f232de0af7ce71c280669b6026b9d99b6053172ffa70140cf3f6d"
        line = b"BOOT_FORENSIC_FULL_DISK_SHA256=" + digest + b" bytes=25165824 success=1"
        for k in range(len(line)+1):
            self.assertEqual(runner._full_audit_digest(line[:k], 25165824), "")
        for eol in (b"\n", b"\r\n"):
            self.assertEqual(runner._full_audit_digest(line+eol, 25165824), digest.decode())
        self.assertFalse(runner._full_audit_digest(line+b"\n", 314572800))
        self.assertFalse(runner._full_audit_digest(line[:-1]+b"0\n", 25165824))
        self.assertFalse(runner._full_audit_digest(line+b"0\n", 25165824))
