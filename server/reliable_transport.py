"""Legacy NetClone UDP transport with bounded pacing and NACK retransmission.

Wire format remains [u64 sequence BE][u32 payload length BE][payload].  The
existing UEFI client sends [b'NCNK'][u64 missing sequence BE] to UDP/9001.
The server transmits data to UDP/9000 and retransmits requested cached packets
by unicast to the requester's UDP/9000.  No disk operations occur here.

This is a compatibility repair, NOT end-to-end delivery certification: the v1
protocol has no authenticated session, receiver completion ACK or image digest.
"""
from __future__ import annotations

import collections
import socket
import struct
import time
from dataclasses import dataclass
from typing import Iterable

HEADER = struct.Struct(">QI")
NACK = struct.Struct(">4sQ")
LEGACY_PADDED_NACK = struct.Struct(">4s4xQ")  # 64-bit C ABI struct padding
NACK_MAGIC = b"NCNK"
MAX_PAYLOAD_IPV4 = 1460  # 1500-byte IPv4 MTU - 20 IP - 8 UDP - 12 NetClone
DEFAULT_CHUNK = 1024  # sector-aligned and never fragmented at MTU 1500


@dataclass
class TransportStats:
    data_packets: int = 0
    data_bytes: int = 0
    repair_requests: int = 0
    repair_sent: int = 0
    repair_misses: int = 0
    malformed_nacks: int = 0
    eof_repeats: int = 0


class RepairCache:
    """Bounded, sequence-validated FIFO; never returns an overwritten packet."""

    def __init__(self, max_packets: int = 16384):
        if max_packets <= 0:
            raise ValueError("cache must hold at least one packet")
        self.max_packets = max_packets
        self._entries: collections.OrderedDict[int, bytes] = collections.OrderedDict()

    def put(self, sequence: int, packet: bytes) -> None:
        if sequence in self._entries:
            del self._entries[sequence]
        self._entries[sequence] = packet
        if len(self._entries) > self.max_packets:
            self._entries.popitem(last=False)

    def get(self, sequence: int) -> bytes | None:
        return self._entries.get(sequence)


class ReliableSender:
    """Rate-limited multicast with bounded unicast repairs and repeated EOF."""

    def __init__(
        self,
        tx_socket: socket.socket,
        control_socket: socket.socket,
        *,
        group: str,
        port: int = 9000,
        chunk_size: int = DEFAULT_CHUNK,
        max_mbps: float = 20.0,
        min_mbps: float = 1.0,
        cache_packets: int = 16384,
        drain_seconds: float = 5.0,
    ):
        if not 1 <= chunk_size <= MAX_PAYLOAD_IPV4:
            raise ValueError("chunk must be 1..1460 to avoid IPv4 fragmentation")
        if not 1 <= port <= 65535:
            raise ValueError("invalid destination port")
        if not (0 < min_mbps <= max_mbps <= 10000):
            raise ValueError("invalid Mbps bounds")
        if not 0 <= drain_seconds <= 300:
            raise ValueError("invalid drain duration")
        self.tx_socket = tx_socket
        self.control_socket = control_socket
        self.control_socket.setblocking(False)
        self.target = (group, port)
        self.port = port
        self.chunk_size = chunk_size
        self.min_mbps = min_mbps
        self.max_mbps = max_mbps
        self.rate_mbps = max_mbps
        self.drain_seconds = drain_seconds
        self.cache = RepairCache(cache_packets)
        self.stats = TransportStats()
        self._next_send = time.monotonic()
        self._last_congestion = self._next_send
        self._last_increase = self._next_send

    def service_repairs(self, limit: int = 64) -> int:
        """Drain no more than 'limit' requests; never starve image sending."""
        processed = 0
        valid_requests = 0
        for _ in range(limit):
            try:
                data, source = self.control_socket.recvfrom(64)
            except (BlockingIOError, socket.timeout):
                break
            processed += 1
            # Existing NetCloneApp.c sends a naturally aligned C struct:
            # [magic32][4 bytes of ABI padding][seq64], total 16 bytes.
            # Also accept the canonical packed 12-byte form for future clients.
            if len(data) == NACK.size:
                magic, seq = NACK.unpack(data)
            elif len(data) == LEGACY_PADDED_NACK.size:
                magic, seq = LEGACY_PADDED_NACK.unpack(data)
            else:
                self.stats.malformed_nacks += 1
                continue
            if magic != NACK_MAGIC:
                self.stats.malformed_nacks += 1
                continue
            self.stats.repair_requests += 1
            valid_requests += 1
            packet = self.cache.get(seq)
            if packet is None:
                self.stats.repair_misses += 1
                continue
            # The UEFI receiver listens at UDP/9000, not the NACK source port.
            self.control_socket.sendto(packet, (source[0], self.port))
            self.stats.repair_sent += 1

        now = time.monotonic()
        if valid_requests:
            # Multiplicative decrease on observed receiver loss/backpressure.
            self.rate_mbps = max(self.min_mbps, self.rate_mbps * 0.8)
            self._last_congestion = now
            self._last_increase = now
        elif now - self._last_congestion >= 2 and now - self._last_increase >= 1:
            self.rate_mbps = min(self.max_mbps, self.rate_mbps * 1.05)
            self._last_increase = now
        return processed

    def _send(self, seq: int, data: bytes) -> bytes:
        if len(data) > self.chunk_size:
            raise ValueError("payload exceeds configured chunk size")
        packet = HEADER.pack(seq, len(data)) + data
        written = self.tx_socket.sendto(packet, self.target)
        if written != len(packet):
            raise OSError("short UDP send")
        self.cache.put(seq, packet)
        return packet

    def _pace(self, packet_len: int) -> None:
        # Monotonic target-time pacing avoids burst accumulation after disk reads.
        self._next_send = max(self._next_send, time.monotonic()) + (
            packet_len * 8.0 / (self.rate_mbps * 1_000_000.0)
        )
        while True:
            remaining = self._next_send - time.monotonic()
            if remaining <= 0:
                break
            self.service_repairs()
            time.sleep(min(remaining, 0.02))

    def stream(self, payloads: Iterable[bytes]) -> TransportStats:
        seq = 0
        for data in payloads:
            if not data:
                continue
            if len(data) > self.chunk_size:
                raise ValueError("source yielded oversized chunk")
            packet = self._send(seq, data)
            self.stats.data_packets += 1
            self.stats.data_bytes += len(data)
            seq += 1
            self.service_repairs()
            self._pace(len(packet))
        eof_packet = self._send(seq, b"")
        deadline = time.monotonic() + self.drain_seconds
        next_eof = time.monotonic() + 0.25
        # Lost EOF with no future sequence would otherwise stall forever.
        while time.monotonic() < deadline:
            self.service_repairs()
            now = time.monotonic()
            if now >= next_eof:
                self.tx_socket.sendto(eof_packet, self.target)
                self.stats.eof_repeats += 1
                next_eof = now + 0.25
            time.sleep(min(0.01, max(0, deadline - now)))
        return self.stats
