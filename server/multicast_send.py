import argparse
import os
import socket
import struct
import time

from reliable_transport import DEFAULT_CHUNK, MAX_PAYLOAD_IPV4, ReliableSender


SPARSE_MAGIC = b"NCLSPRS1"
SPARSE_VERSION = 1

REC_ZERO = 0
REC_DATA = 1
REC_EOF = 2


class MultipartReader:
    """File-like reader that concatenates <base>, <base>.p001, <base>.p002, ..."""

    def __init__(self, base_path: str):
        self.base_path = base_path
        self.part = 0
        self.f = None

    def _part_path(self, part: int) -> str:
        if part == 0:
            return self.base_path
        return f"{self.base_path}.p{part:03d}"

    def _open_part(self, part: int) -> bool:
        path = self._part_path(part)
        if not os.path.isfile(path):
            return False
        if self.f is not None:
            self.f.close()
        self.f = open(path, "rb")
        self.part = part
        return True

    def open(self):
        if not self._open_part(0):
            raise FileNotFoundError(self.base_path)
        return self

    def read(self, n: int) -> bytes:
        if self.f is None:
            raise RuntimeError("MultipartReader not opened")
        if n <= 0:
            return b""

        out = bytearray()
        while len(out) < n:
            chunk = self.f.read(n - len(out))
            if chunk:
                out += chunk
                continue

            # EOF of this part; try next
            if not self._open_part(self.part + 1):
                break

        return bytes(out)

    def seek(self, offset: int, whence: int = 0):
        # Only supports rewinding to start (used for raw images).
        if offset != 0 or whence != 0:
            raise OSError("MultipartReader only supports seek(0)")
        self._open_part(0)

    def close(self):
        if self.f is not None:
            self.f.close()
            self.f = None


def iter_image_payloads(path: str, chunk_size: int):
    """Yields raw disk bytes from either a legacy raw .img or a NetClone sparse image."""
    f = MultipartReader(path).open()
    try:
        hdr = f.read(24)
        if len(hdr) == 24 and hdr[:8] == SPARSE_MAGIC:
            version, block_size, disk_bytes = struct.unpack_from("<IIQ", hdr, 8)
            if version != SPARSE_VERSION:
                raise RuntimeError(f"Unsupported sparse version: {version}")

            if block_size <= 0 or disk_bytes <= 0 or (disk_bytes % block_size) != 0:
                raise RuntimeError(
                    f"Invalid sparse header: block_size={block_size} disk_bytes={disk_bytes}"
                )

            produced = 0
            zero_buf = b"\x00" * chunk_size

            while True:
                rec = f.read(8)
                if len(rec) != 8:
                    raise RuntimeError("Truncated sparse record")
                kind, length = struct.unpack("<II", rec)

                if kind == REC_EOF:
                    if produced != disk_bytes:
                        raise RuntimeError(
                            f"Sparse EOF early: produced={produced} expected={disk_bytes}"
                        )
                    break

                if length <= 0 or (length % block_size) != 0:
                    raise RuntimeError(f"Invalid sparse record length: {length}")
                if produced + length > disk_bytes:
                    raise RuntimeError("Sparse record overruns disk_bytes")

                if kind == REC_ZERO:
                    remaining = length
                    while remaining:
                        n = min(remaining, chunk_size)
                        yield zero_buf[:n]
                        remaining -= n
                    produced += length
                elif kind == REC_DATA:
                    remaining = length
                    while remaining:
                        n = min(remaining, chunk_size)
                        data = f.read(n)
                        if len(data) != n:
                            raise RuntimeError("Truncated sparse data")
                        yield data
                        remaining -= n
                    produced += length
                else:
                    raise RuntimeError(f"Invalid sparse record kind: {kind}")
        else:
            # Legacy raw image: rewind and stream bytes directly.
            f.seek(0)
            while True:
                payload = f.read(chunk_size)
                if not payload:
                    break
                yield payload
    finally:
        f.close()


def parse_ipv4(s: str) -> str:
    parts = s.split(".")
    if len(parts) != 4:
        raise argparse.ArgumentTypeError("Invalid IPv4 address")
    for p in parts:
        n = int(p)
        if n < 0 or n > 255:
            raise argparse.ArgumentTypeError("Invalid IPv4 address")
    return s


def main() -> int:
    ap = argparse.ArgumentParser(
        description="NetClone multicast image sender (matches NetCloneApp.efi packet format)."
    )
    ap.add_argument("image", help="Path to .img file to send")
    ap.add_argument("--group", type=parse_ipv4, default="239.0.0.1", help="Multicast group IPv4")
    ap.add_argument("--port", type=int, default=9000, help="UDP port (must match EFI app)")
    ap.add_argument(
        "--chunk",
        type=int,
        default=DEFAULT_CHUNK,
        help="Payload bytes per packet (max 1460 on a 1500-byte IPv4 MTU; default 1024)",
    )
    ap.add_argument("--ttl", type=int, default=16, help="Multicast TTL")
    ap.add_argument(
        "--iface",
        type=parse_ipv4,
        default=None,
        help="Optional outgoing interface IPv4 (e.g. 192.168.1.10)",
    )
    ap.add_argument(
        "--sleep-ms",
        type=int,
        default=0,
        help="Optional sleep per packet for rate limiting (0 = fastest)",
    )

    ap.add_argument("--rate-mbps", type=float, default=20.0,
                    help="Maximum multicast wire rate in Mbps (default 20)")
    ap.add_argument("--min-rate-mbps", type=float, default=1.0,
                    help="Minimum rate after NACK-driven backoff")
    ap.add_argument("--repair-port", type=int, default=9001,
                    help="Unicast NACK control listening port")
    ap.add_argument("--repair-grace-seconds", type=float, default=5.0,
                    help="Time to serve late NACKs and repeat EOF after stream")
    ap.add_argument("--cache-packets", type=int, default=16384,
                    help="Number of recent packets retained for repair")
    args = ap.parse_args()

    if not os.path.isfile(args.image):
        raise SystemExit(f"Image not found: {args.image}")

    if args.port <= 0 or args.port > 65535:
        raise SystemExit("Invalid port")

    if not 1 <= args.chunk <= MAX_PAYLOAD_IPV4:
        raise SystemExit(f"--chunk must be 1..{MAX_PAYLOAD_IPV4} to avoid fragmentation")
    if not 0 <= args.ttl <= 255:
        raise SystemExit("Invalid TTL")
    if not 1 <= args.repair_port <= 65535:
        raise SystemExit("Invalid control port")
    if args.sleep_ms < 0:
        raise SystemExit("Invalid sleep interval")

    print(f"Sending: {args.image} -> {args.group}:{args.port}")
    print(f"  MTU-safe payload: {args.chunk} bytes")
    print(f"  rate: {args.min_rate_mbps:g}..{args.rate_mbps:g} Mbps")
    print(f"  NACK UDP port: {args.repair_port}; repair grace: {args.repair_grace_seconds}s")

    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM, socket.IPPROTO_UDP) as tx:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM, socket.IPPROTO_UDP) as control:
            tx.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, struct.pack("B", args.ttl))
            if args.iface:
                tx.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton(args.iface))
            control.bind((args.iface or "0.0.0.0", args.repair_port))
            try:
                sender = ReliableSender(
                    tx, control, group=args.group, port=args.port,
                    chunk_size=args.chunk, max_mbps=args.rate_mbps,
                    min_mbps=args.min_rate_mbps,
                    cache_packets=args.cache_packets,
                    drain_seconds=args.repair_grace_seconds,
                )
            except ValueError as exc:
                raise SystemExit(str(exc)) from exc

            def payloads():
                for payload in iter_image_payloads(args.image, args.chunk):
                    yield payload
                    if args.sleep_ms:
                        time.sleep(args.sleep_ms / 1000.0)

            try:
                stats = sender.stream(payloads())
            except (OSError, RuntimeError, ValueError) as exc:
                raise SystemExit(f"Transport failed; no completion certificate: {exc}") from exc

    print(f"Sent {stats.data_packets} data packets, {stats.data_bytes} bytes")
    print(f"NACKs={stats.repair_requests} repaired={stats.repair_sent} "
          f"cache_miss={stats.repair_misses} malformed={stats.malformed_nacks}")
    print("Legacy EOF sent; verify destination SHA-256 before accepting a clone.")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
