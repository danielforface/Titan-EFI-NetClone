"""Switch data, reception frontier, and unique durable receipts are separate."""
import json
from pathlib import Path
import struct
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch
from tools.compare_fanout import Switch, check_clients, mac, trial


def frame(src, dst, payload):
    n = len(payload) + 8
    ip = struct.pack("!BBHHHBBHII", 0x45, 0, 20+n, 0, 0, 64, 17, 0, 1, 2)
    udp = struct.pack("!4H", 9000, 9001 if src else 9000, n, 0)
    return dst + mac(src) + b"\x08\x00" + ip + udp + payload


class SwitchTest(unittest.TestCase):
    def test_stop_on_terminal_client_errors_only(self):
        ok = (None, {"tail": b"retry seq=30 status=Device Error"})
        check_clients([ok])
        for terminal in (b"NetClone failed: Time out", b"[E0401] stalled"):
            with self.assertRaisesRegex(RuntimeError, "client2 terminal"):
                check_clients([ok, (None, {"tail": terminal})])

    def test_failed_guest_writes_partial_evidence_and_still_raises(self):
        def fail(*args):
            switch = args[-1]
            self.assertIsNone(switch.incomplete()["first_data_to_snapshot_s"])
            switch.allow(frame(0, mac(1), struct.pack("!QI", 0, 4)+b"test"), 1)
            raise RuntimeError("stalled")

        with TemporaryDirectory() as folder, patch("tools.compare_fanout.run_guests", fail):
            root = Path(folder)
            src = root / "test"
            src.write_bytes(b"test")
            out = root / "before"
            with self.assertRaisesRegex(RuntimeError, "stalled"):
                trial(root, out, src, src, "fixture", 2, 900, "kvm")
            case = json.loads((out / "case.json").read_text())
            self.assertFalse(case["success"])
            partial = case["partial_switch"]
            self.assertEqual(partial["counters"]["direct_data"], 1)
            self.assertEqual(partial["highest_data_seq"], 0)
            self.assertIsNone(partial["eof_sequence"])
            self.assertEqual(partial["missing_flush"], [1, 2])
            self.assertNotIn("source_mib_per_s_to_last_flush", partial)
            self.assertNotIn("repeated_data", partial)

    def test_group_counted_once_and_wait_for_all_disks(self):
        sw = Switch(4, 4)
        group = bytes.fromhex("01005e000001")
        packet = struct.pack("!QI", 0, 4)+b"test"
        with patch("tools.compare_fanout.time.monotonic", side_effect=range(20)):
            for d in range(1,5):
                self.assertTrue(sw.allow(frame(0,group,packet),d))
            targeted = frame(0,mac(3),packet)
            self.assertFalse(sw.allow(targeted,1))
            self.assertTrue(sw.allow(targeted,3))
            self.assertTrue(sw.allow(frame(0,group,struct.pack("!QI",1,0)),1))
            def feedback(i, written, flags):
                report = struct.pack("!4sIQIIQII", b"NCFB",3,1,0,0,written,flags,8192)
                self.assertTrue(sw.allow(frame(i,mac(0),report),0))
            for i in range(1,5):
                feedback(i,4,0)
            for i in range(1,4):
                feedback(i,4,1)
            feedback(4,3,1)
            with self.assertRaises(RuntimeError):
                sw.result()
            feedback(4,4,1)
            feedback(4,4,1)
            result = sw.result()
        self.assertEqual(result["first_data_to_last_flush_s"], 5)
        self.assertEqual(result["forward_records"], 1)
        self.assertEqual(result["repeated_data"], 1)
        self.assertEqual(result["repeated_bytes"], 4)
        self.assertEqual(result["counters"]["multicast_data"],1)
