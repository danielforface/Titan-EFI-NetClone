"""Synthetic QEMU Ethernet fixtures only, no user network or payload files."""
import io
import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import solo_pcap as probe


def packet(ipid, body, control=False, sport=9000):
    addr = probe.SERVER + probe.CLIENT if control else probe.CLIENT + probe.SERVER
    udp = struct.pack("!4H", sport, 9001 if control else 9000, 8 + len(body), 0)
    ip = struct.pack("!BBHHHBBHII", 0x45, 0, 28 + len(body), ipid, 0, 64, 17, 0, 1, 2)
    return addr + b"\x08\x00" + ip + udp + body


def stream(ipid, seq, size, payload=b"", sport=9000):
    return packet(ipid, struct.pack("!QI", seq, size) + payload, sport=sport)


def request(ipid, first, bits):
    return packet(ipid, b"NCBM" + first.to_bytes(8, "big") + bits.to_bytes(32, "little"), True)


def pcap(packets, order="<", magic=0xa1b2c3d4):
    out = bytearray(struct.pack(order+"IHHIIII", magic, 2, 4, 0, 0, 65535, 1))
    for i, frame in enumerate(packets):
        out.extend(struct.pack(order+"4I", i//3, 0, len(frame), len(frame)))
        out.extend(frame)
    return out


class SoloCapture(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.folder = Path(tmp.name)
        self.s = self.folder / "netclone-server_net.pcap"
        self.c = self.folder / "netclone-client1_net.pcap"
        self.length = stream(1, 6, 0xfffffffd)
        self.a = stream(2, 0, 3, b"abc")
        self.b = stream(3, 1, 3, b"xyz")
        self.eof = stream(4, 2, 0)

    def test_reordered_repeated_and_reflected_frames(self):
        q = request(11, 0, 3)
        r = request(12, 1, 1)
        b2 = stream(5, 1, 3, b"xyz", 9001)
        self.s.write_bytes(pcap([self.length, self.a, self.a, self.b, q, r, b2, self.eof]))
        self.c.write_bytes(pcap([self.length, self.a, q, q, r, b2, self.b, self.eof], ">", 0xa1b23c4d))
        trace = io.StringIO()
        result = probe.compare(self.folder, trace)
        self.assertEqual(result["status"], "ALL_SEQUENCES_OBSERVED")
        self.assertEqual(result["comparison"]["server_first_id_observed_late"], 1)
        self.assertEqual(result["server"]["counts"]["data_same_id_reobservations"], 1)
        self.assertEqual(result["server"]["counts"]["repeat_data_by_id"], 1)
        counts = result["client"]["counts"]
        self.assertEqual(counts["bitmap_frames_raw"], 3)
        self.assertEqual(counts["bitmap_bits_raw"], 5)
        self.assertEqual(counts["requested_bits"], 3)
        self.assertEqual(counts["unique_requests"], 2)
        self.assertEqual(counts["requests_before_data"], 2)
        self.assertEqual(counts["requests_after_data"], 1)
        self.assertEqual(len(result["client"]["seconds"]), 3)
        self.assertEqual(json.loads(trace.getvalue().splitlines()[1])["client_requests"], 2)
        self.assertNotIn("xyz", trace.getvalue() + json.dumps(result))

    def test_markers_zero_ignored_background_and_bitmap_edge(self):
        background = b"\xff"*14
        frames = [background, stream(0, 1, 0xfffffffb), stream(1, 1048579, 0xfffffffd),
                  self.a, stream(2, 1, 0xfffffffc), request(4, 1, 1 << 255), self.eof]
        self.s.write_bytes(pcap(frames))
        self.c.write_bytes(pcap(frames))
        result = probe.compare(self.folder)
        self.assertEqual(result["status"], "ALL_SEQUENCES_OBSERVED")
        self.assertEqual(result["server"]["counts"]["first_data"], 2)
        self.assertEqual(result["samples"][0]["seq"], 256)

    def test_missing_incomplete_and_non_contiguous_inputs(self):
        full = pcap([self.length, self.a, self.b, self.eof])
        self.s.write_bytes(full)
        for data in (None, b"bad", full[:-1], full[:-5], full+b"\0",
                     pcap([self.length, self.a, self.eof]),
                     pcap([self.length, self.a, self.b, stream(1, 3, 0)]),
                     pcap([self.length, stream(1, 0, 3, b"a")])):
            if data is not None:
                self.c.write_bytes(data)
            result = probe.compare(self.folder)
            self.assertEqual(result["status"], "PARTIAL_OR_UNSUPPORTED")
            self.assertNotIn("packets_lost", result["comparison"])

    def test_invalid_or_huge_record_stops_before_allocation(self):
        self.s.write_bytes(pcap([]) + struct.pack("<4I", 0, 0, 0xffffffff, 0xffffffff))
        self.assertEqual(probe.Capture(self.s).issue, "invalid_record")
        self.s.write_bytes(pcap([request(1, 2**64-1, 2)]))
        self.assertEqual(probe.Capture(self.s).issue, "bitmap_sequence_overflow")
