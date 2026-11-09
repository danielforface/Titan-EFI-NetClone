"""Deterministic transport regressions. No raw disks, NIC privileges or firmware needed."""
from __future__ import annotations

import pathlib
import socket
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "server"))

from reliable_transport import (
    DEFAULT_CHUNK, HEADER, MAX_PAYLOAD_IPV4, NACK, RepairCache,
    ReliableSender,
)
from multicast_send import iter_image_payloads
from pxe_netclone_server import TftpTransfer, DhcpServer


class FakeTx:
    def __init__(self):
        self.sent = []
        self.on_send = None

    def sendto(self, data, target):
        self.sent.append((bytes(data), target))
        if self.on_send:
            self.on_send(data)
        return len(data)


class FakeControl:
    def __init__(self):
        self.queue = []
        self.sent = []

    def setblocking(self, value):
        assert value is False

    def recvfrom(self, size):
        if not self.queue:
            raise BlockingIOError
        return self.queue.pop(0)

    def sendto(self, data, address):
        self.sent.append((bytes(data), address))
        return len(data)


class TestTransport(unittest.TestCase):
    def create(self, *, cache_packets=16, drain=0.0):
        tx, control = FakeTx(), FakeControl()
        sender = ReliableSender(
            tx, control, group="239.0.0.1", cache_packets=cache_packets,
            max_mbps=100, min_mbps=1, drain_seconds=drain,
        )
        return sender, tx, control

    def test_default_payload_never_fragments_ipv4(self):
        self.assertEqual(DEFAULT_CHUNK, 1024)
        self.assertEqual(MAX_PAYLOAD_IPV4, 1500 - 20 - 8 - HEADER.size)
        sender, _, _ = self.create()
        with self.assertRaises(ValueError):
            ReliableSender(FakeTx(), FakeControl(), group="239.0.0.1", chunk_size=1536)
        with self.assertRaises(ValueError):
            sender._send(0, b"x" * (DEFAULT_CHUNK + 1))

    def test_cache_is_bounded_and_sequence_checked(self):
        cache = RepairCache(2)
        cache.put(0, b"a")
        cache.put(1, b"b")
        cache.put(2, b"c")
        self.assertIsNone(cache.get(0))
        self.assertEqual(cache.get(1), b"b")
        self.assertEqual(cache.get(2), b"c")

    def test_nack_retransmission_preserves_wire_packet(self):
        sender, tx, control = self.create()
        pkt = sender._send(7, b"abcdef")
        control.queue.append((NACK.pack(b"NCNK", 7), ("192.168.10.100", 51234)))
        self.assertEqual(sender.service_repairs(), 1)
        self.assertEqual(control.sent, [(pkt, ("192.168.10.100", 9000))])
        self.assertEqual(sender.stats.repair_requests, 1)
        self.assertEqual(sender.stats.repair_sent, 1)
        self.assertLess(sender.rate_mbps, 100)

    def test_uefi_abi_padded_nack_is_accepted(self):
        # On x64, C's struct { uint32 magic; uint64 seq; } normally has
        # 4 bytes of padding, so firmware sends 16 bytes, not 12.
        sender, _, control = self.create()
        packet = sender._send(5, b"UEFI")
        control.queue.append((struct.pack(">4s4xQ", b"NCNK", 5),
                              ("192.168.10.123", 54321)))
        sender.service_repairs()
        self.assertEqual(control.sent, [(packet, ("192.168.10.123", 9000))])

    def test_does_not_resend_wrong_or_evicted_sequence(self):
        sender, _, control = self.create(cache_packets=1)
        sender._send(1, b"a")
        sender._send(2, b"b")
        control.queue.append((NACK.pack(b"NCNK", 1), ("192.168.10.100", 55)))
        sender.service_repairs()
        self.assertEqual(sender.stats.repair_misses, 1)
        self.assertFalse(control.sent)

    def test_ignores_malformed_control_frames(self):
        sender, _, control = self.create()
        control.queue += [
            (b"junk", ("127.0.0.1", 123)),
            (NACK.pack(b"WRNG", 0), ("127.0.0.1", 124)),
        ]
        self.assertEqual(sender.service_repairs(), 2)
        self.assertEqual(sender.stats.malformed_nacks, 2)
        self.assertEqual(sender.rate_mbps, 100)

    def test_loss_repair_and_ordered_reassembly(self):
        sender, tx, control = self.create()
        blocks = [bytes([k]) * 1024 for k in range(5)]
        def inject_loss_request(packet):
            seq, size = HEADER.unpack(packet[:HEADER.size])
            if seq == 2 and size:
                control.queue.append((NACK.pack(b"NCNK", 1), ("127.0.0.1", 50000)))
        tx.on_send = inject_loss_request
        stats = sender.stream(blocks)
        self.assertEqual(stats.data_bytes, len(b"".join(blocks)))
        self.assertEqual(stats.repair_sent, 1)
        received = {}
        for packet, _ in tx.sent:
            seq, size = HEADER.unpack(packet[:HEADER.size])
            if seq != 1 and size:
                received[seq] = packet[HEADER.size:]
        for packet, _ in control.sent:
            seq, size = HEADER.unpack(packet[:HEADER.size])
            received[seq] = packet[HEADER.size:]
        self.assertEqual(b"".join(received[i] for i in range(5)), b"".join(blocks))
        self.assertEqual(HEADER.unpack(tx.sent[-1][0]), (5, 0))

    def test_sparse_image_expansion(self):
        with tempfile.TemporaryDirectory() as temp:
            path = pathlib.Path(temp) / "disk.img"
            with path.open("wb") as f:
                f.write(struct.pack("<8sIIQ", b"NCLSPRS1", 1, 512, 1536))
                f.write(struct.pack("<II", 1, 512))
                f.write(b"A" * 512)
                f.write(struct.pack("<II", 0, 1024))
                f.write(struct.pack("<II", 2, 0))
            result = b"".join(iter_image_payloads(str(path), 1024))
            self.assertEqual(result, b"A" * 512 + b"\x00" * 1024)

    def test_sparse_truncation_fails_closed(self):
        with tempfile.TemporaryDirectory() as temp:
            path = pathlib.Path(temp) / "disk.img"
            with path.open("wb") as f:
                f.write(struct.pack("<8sIIQ", b"NCLSPRS1", 1, 512, 512))
                f.write(struct.pack("<II", 1, 512))
                f.write(b"X" * 12)
            with self.assertRaisesRegex(RuntimeError, "Truncated sparse data"):
                b"".join(iter_image_payloads(str(path), 1024))

    def test_tftp_path_cannot_escape_root_or_prefix(self):
        with tempfile.TemporaryDirectory() as top:
            root = pathlib.Path(top) / "root"
            sibling = pathlib.Path(top) / "root_other"
            root.mkdir()
            sibling.mkdir()
            (root / "safe.efi").write_bytes(b"good")
            (sibling / "private.efi").write_bytes(b"secret")
            worker = TftpTransfer(client_addr=("127.0.0.1", 1), filename="safe.efi", root=str(root))
            self.assertEqual(pathlib.Path(worker._resolve_path("safe.efi")).resolve(), (root / "safe.efi").resolve())
            self.assertIsNone(worker._resolve_path("../root_other/private.efi"))
            self.assertIsNone(worker._resolve_path(str(sibling / "private.efi")))

    def test_dhcp_pool_rejects_empty_and_allocates_distinct(self):
        dhcp = DhcpServer(
            iface_ip="192.168.10.1", netmask="255.255.255.0",
            router="192.168.10.1", dns=None,
            pool_start="192.168.10.100", pool_end="192.168.10.101",
            bootfile="EFI/BOOT/BOOTX64.EFI", lease_seconds=3600,
        )
        self.assertNotEqual(dhcp._alloc_lease("00:01").ip, dhcp._alloc_lease("00:02").ip)
        self.assertEqual(dhcp._alloc_lease("00:01").ip, "192.168.10.100")


if __name__ == "__main__":
    unittest.main()
