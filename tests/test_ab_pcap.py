"""Single-clock throughput and request correlation on synthetic QEMU traces."""
import struct
import sys
from pathlib import Path
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import ab_pcap as ab


def frame(body, ident, peer=None, dst=ab.GROUP):
    src, dst = (peer, ab.SERVER) if peer else (ab.SERVER, dst)
    udp = struct.pack("!4H", 9000, 9001 if peer else 9000, 8 + len(body), 0)
    ip = struct.pack("!BBHHHBBHII", 0x45, 0, 28 + len(body), ident, 0, 64, 17, 0, 1, 2)
    return dst + src + b"\x08\x00" + ip + udp + body


def receipt(peer, written, flags=1, version=3):
    b = struct.pack("!4sIQIIQI", b"NCFB", version, 2, 0, 0, written, flags)
    return frame(b + (b"\0"*4 if version == 3 else b""), 80, peer)


def stream(seq, size, ident, payload=b"", dst=ab.GROUP):
    return frame(struct.pack("!QI", seq, size) + payload, ident, dst=dst)


def bitmap(peer, ident):
    return frame(b"NCBM"+bytes(8)+b"\x03"+bytes(31), ident, peer)


def pcap(items, base=100, endian="<", nanos=False):
    magic = 0xa1b23c4d if nanos else 0xa1b2c3d4
    buf = bytearray(struct.pack(endian+"IHHIIII", magic, 2, 4, 0, 0, 65535, 1))
    for delta, pkt in items:
        buf += struct.pack(endian+"4I", base+delta//1000, delta%1000*(1000000 if nanos else 1000),
                           len(pkt), len(pkt)) + pkt
    return buf


class TestAB(unittest.TestCase):
    def setUp(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        self.folder = Path(d.name)
        self.server = self.folder / "netclone-server_net.pcap"
        self.one = self.folder / "netclone-client1_net.pcap"
        self.two = self.folder / "netclone-client2_net.pcap"
        self.a, self.b = ab.CLIENTS
        self.start = [(0, stream(0, 0xffffffff, 1)), (50, stream(4, 0xfffffffd, 2)),
                      (100, stream(0, 2, 3, b"ab")), (130, stream(1, 2, 4, b"cd"))]
        self.end = [(180, stream(2, 0, 10))]

    def test_first_real_to_slowest_first_valid_flush_one_clock(self):
        q = bitmap(self.a, 5)
        requests = [(145, q), (146, q), (147, bitmap(self.a, 6)), (150, bitmap(self.b, 5))]
        timeline = self.start + requests + self.end + [
            (185, receipt(self.a, 4, flags=0)), (188, receipt(self.b, 3)),
            (190, receipt(self.a, 4, version=2)), (1120, receipt(self.b, 4)),
            (1900, receipt(self.a, 4))]
        self.server.write_bytes(pcap(timeline, endian=">", nanos=True))
        self.one.write_bytes(pcap(timeline, base=888))
        self.two.write_bytes(pcap(timeline, base=999))
        r = ab.analyze(self.folder, 2, 4)
        self.assertEqual(r["status"], "TIMED")
        self.assertEqual(r["elapsed_us"], 1020000)
        self.assertEqual(r["aggregate"]["bits_raw"], 8)
        self.assertEqual(r["aggregate"]["requested"], 6)
        self.assertEqual(r["aggregate"]["repeated"], 2)
        self.assertEqual(r["aggregate"]["unique_across_clients"], 2)
        self.assertEqual(r["receivers"]["client1"]["requested_seq_with_first_id"], 2)

    def test_one_client_repeats_and_incomplete_companion(self):
        t = [(0, stream(4, 0xfffffffd, 1, dst=self.a)), (50, stream(0, 4, 2, b"data", self.a)),
             (51, stream(0, 4, 2, b"data", self.a)), (52, stream(0, 4, 3, b"data", self.a)),
             (60, stream(1, 0, 4, dst=self.a)), (70, receipt(self.a, 4))]
        self.server.write_bytes(pcap(t))
        self.one.write_bytes(pcap(t)[:-1])
        r = ab.analyze(self.folder, 1, 4)
        self.assertEqual(r["status"], "TIMED_PARTIAL")
        self.assertEqual(r["elapsed_us"], 20000)
        self.assertEqual(r["server"]["counts"]["repeat_data_by_id"], 1)
        self.assertEqual(r["server"]["counts"]["same_id_frames"], 1)
        self.assertFalse(r["capture_complete"])

    def test_incomplete_missing_wrong_or_absent_receipt_never_times(self):
        for items in ([], self.start, self.start[1:2] + self.end + [(200, receipt(self.a, 4))],
                      self.start + self.end + [(200, receipt(self.a, 4))],
                      self.start + self.end + [(200, receipt(self.a, 4)), (202, receipt(self.b, 3))]):
            self.server.write_bytes(pcap(items))
            r = ab.analyze(self.folder, 2, 4)
            self.assertEqual(r["status"], "UNTIMED")
            self.assertIsNone(r["image_MiB_s"])
