"""Switch data, reception frontier, and unique durable receipts are separate."""
import struct
import unittest
from unittest.mock import patch
from tools.compare_fanout import Switch, mac


def frame(src, dst, payload):
    n = len(payload) + 8
    ip = struct.pack("!BBHHHBBHII", 0x45, 0, 20+n, 0, 0, 64, 17, 0, 1, 2)
    udp = struct.pack("!4H", 9000, 9001 if src else 9000, n, 0)
    return dst + mac(src) + b"\x08\x00" + ip + udp + payload


class SwitchTest(unittest.TestCase):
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
