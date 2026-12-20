"""Real socket loopback integration: one dropped data packet is repaired end to end."""
from __future__ import annotations

import pathlib
import socket
import struct
import sys
import threading
import time
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "server"))
from reliable_transport import HEADER, ReliableSender


class TestRealLoopback(unittest.TestCase):
    def test_real_udp_loss_repair_roundtrip(self):
        blocks = [bytes([i % 251]) * 1024 for i in range(64)]
        received = {}
        failures = []
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as rx:
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as tx:
                with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as control:
                    rx.bind(("127.0.0.1", 0))
                    control.bind(("127.0.0.1", 0))
                    rx.settimeout(0.2)
                    ctrl_addr = control.getsockname()
                    dest_port = rx.getsockname()[1]
                    asked = threading.Event()

                    def client():
                        dropped_once = False
                        deadline = time.monotonic() + 8
                        try:
                            while time.monotonic() < deadline:
                                try:
                                    packet, _ = rx.recvfrom(2048)
                                except socket.timeout:
                                    continue
                                if len(packet) < HEADER.size:
                                    continue
                                seq, size = HEADER.unpack_from(packet)
                                if size != len(packet) - HEADER.size:
                                    raise AssertionError("framing mismatch")
                                if seq == 5 and not dropped_once:
                                    dropped_once = True
                                    continue
                                if size == 0:
                                    continue
                                received[seq] = packet[HEADER.size:]
                                if seq >= 6 and not asked.is_set():
                                    # Existing X64 UEFI client emits a 16-byte padded frame.
                                    rx.sendto(struct.pack(">4s4xQ", b"NCNK", 5), ctrl_addr)
                                    asked.set()
                                if len(received) == len(blocks):
                                    return
                        except Exception as exc:
                            failures.append(exc)
                    worker = threading.Thread(target=client, daemon=True)
                    worker.start()
                    sender = ReliableSender(
                        tx, control, group="127.0.0.1", port=dest_port,
                        max_mbps=2.0, min_mbps=1.0, drain_seconds=1.0,
                    )
                    stats = sender.stream(blocks)
                    worker.join(timeout=3)
                    self.assertFalse(failures)
                    self.assertFalse(worker.is_alive(), "receiver did not complete")
                    self.assertTrue(asked.is_set())
                    self.assertGreaterEqual(stats.repair_sent, 1)
                    self.assertEqual(b"".join(received[i] for i in range(len(blocks))),
                                     b"".join(blocks))


if __name__ == "__main__":
    unittest.main()
