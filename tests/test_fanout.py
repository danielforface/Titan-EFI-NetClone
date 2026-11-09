"""Deterministic 64/128-receiver fanout under independent packet loss.

This exercises the Python wire-compatible sender/repair engine without
starting 128 resource-heavy QEMU machines. Full UEFI E2E remains a separate
mandatory gate. No speed assertions are inferred from this simulation.
"""
from __future__ import annotations
import hashlib
import pathlib
import random
import struct
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "server"))
from reliable_transport import HEADER, NACK, ReliableSender


class Fanout:
    def __init__(self, peers: int, blocks: list[bytes], seed: int):
        self.peers = peers
        self.blocks = blocks
        self.rng = random.Random(seed)
        self.reassembled = [dict() for _ in range(peers)]
        self.clients = {f"10.0.0.{i + 1}": i for i in range(peers)}
        self.control_queue = []
        self.nack_requests = 0
        self.repaired = 0

    def multicast(self, frame):
        seq, size = HEADER.unpack_from(frame)
        if not size:
            return
        for i in range(self.peers):
            # Each station has independent 4% data loss; the missing frame
            # triggers legacy NCNK repair through the same transport parser.
            if self.rng.random() < 0.04:
                self.nack_requests += 1
                self.control_queue.append(
                    (NACK.pack(b"NCNK", seq), (f"10.0.0.{i+1}", 50101)))
            else:
                self.reassembled[i][seq] = frame[HEADER.size:]

    def unicast(self, frame, dest):
        assert dest[1] == 9000, dest
        peer = self.clients[dest[0]]
        seq, size = HEADER.unpack_from(frame)
        self.reassembled[peer][seq] = frame[HEADER.size:]
        self.repaired += 1


class FakeTx:
    def __init__(self, fanout):
        self.fanout = fanout

    def sendto(self, frame, dest):
        assert dest == ("239.0.0.1", 9000)
        self.fanout.multicast(frame)
        return len(frame)


class FakeControl:
    def __init__(self, fanout):
        self.fanout = fanout

    def setblocking(self, state):
        assert state is False

    def recvfrom(self, maximum):
        if not self.fanout.control_queue:
            raise BlockingIOError
        return self.fanout.control_queue.pop(0)

    def sendto(self, frame, dest):
        self.fanout.unicast(frame, dest)
        return len(frame)


class TestMulticastFanout(unittest.TestCase):
    def run_fanout(self, peers):
        rng = random.Random(5271)
        blocks = [rng.randbytes(1024) for _ in range(128)]
        source = hashlib.sha256(b"".join(blocks)).digest()
        state = Fanout(peers, blocks, 4318 + peers)
        sender = ReliableSender(
            FakeTx(state), FakeControl(state), group="239.0.0.1",
            max_mbps=1000, min_mbps=1, drain_seconds=0,
            cache_packets=512,
        )
        stats = sender.stream(blocks)
        self.assertGreater(stats.repair_sent, 0)
        self.assertEqual(stats.repair_misses, 0)
        self.assertEqual(stats.repair_sent, state.nack_requests)
        self.assertEqual(state.repaired, state.nack_requests)
        for i in range(peers):
            received = b"".join(state.reassembled[i][seq] for seq in range(len(blocks)))
            self.assertEqual(hashlib.sha256(received).digest(), source,
                             f"client {i} data corruption")

    def test_64_concurrent_receivers(self):
        self.run_fanout(64)

    def test_128_concurrent_receivers(self):
        self.run_fanout(128)


if __name__ == "__main__":
    unittest.main()
