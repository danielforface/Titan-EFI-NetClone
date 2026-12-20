"""Read synthetic QEMU filter-dump captures. No payload exported.

QEMU 8.2 net/dump.c records QEMU_CLOCK_VIRTUAL microseconds plus a constant
epoch. Only server timestamps enter timing. VM pauses and real NIC behavior
are outside the measurement. L2 multicast backends may reflect sender frames.
"""
import argparse
from array import array
from collections import Counter
import json
from pathlib import Path
import struct

SERVER = bytes.fromhex("525400123401")
CLIENTS = (bytes.fromhex("525400123402"), bytes.fromhex("525400123403"))
GROUP = bytes.fromhex("01005e000001")
FORMATS = {bytes.fromhex(k): (order, scale) for k, order, scale in (
    ("d4c3b2a1", "<", 1), ("a1b2c3d4", ">", 1),
    ("4d3cb2a1", "<", 1000), ("a1b23c4d", ">", 1000))}
LIMIT = 1 << 20  # More than four times the expected 300 MiB RAW sequence count.


def packets(path, issues):
    with path.open("rb", buffering=1 << 20) as f:
        header = f.read(24)
        if len(header) != 24 or header[:4] not in FORMATS:
            raise ValueError("invalid_pcap_header")
        order, scale = FORMATS[header[:4]]
        if (struct.unpack_from(order + "I", header, 20)[0] & 65535) != 1:
            raise ValueError("unsupported_link")
        unpack = struct.Struct(order + "4I").unpack
        previous = 0
        while True:
            record = f.read(16)
            if not record:
                return
            if len(record) != 16:
                raise ValueError("short_record")
            sec, frac, cap, length = unpack(record)
            if cap > 262144 or cap > length:
                raise ValueError("invalid_record_size")
            p = f.read(cap)
            if len(p) != cap:
                raise ValueError("truncated_packet")
            if cap != length or frac >= scale * 1000000:
                issues.add("incomplete_record")
                continue
            if len(p) < 34 or p[12:14] != b"\x08\x00" or p[23] != 17:
                continue
            src, dst = p[6:12], p[:6]
            if src not in (SERVER,) + CLIENTS:
                continue
            off = 14 + (p[14] & 15) * 4
            if (p[14] >> 4 != 4 or off < 34 or off + 8 > cap
                    or (p[20] & 63) or p[21]):
                issues.add("fragment_or_bad_ip")
                continue
            sp, dp, n = struct.unpack_from("!HHH", p, off)
            if sp not in (9000, 9001) or dp not in (9000, 9001):
                continue
            if n < 8 or off + n > cap or off + n != 14 + int.from_bytes(p[16:18], "big"):
                issues.add("bad_udp")
                continue
            now = sec * 1000000 + frac // scale
            if now < previous:
                issues.add("nonmonotonic_timestamp")
            previous = now
            yield now, src, dst, dp, (p[18] << 8) | p[19], p, off + 8, n - 8


class Requests:
    def __init__(self):
        self.counts = Counter()
        self.ids = set()
        self.wanted = set()
        self.flush = None

    def observe(self, t, ident, body, image_bytes, arrived, started):
        c = self.counts
        if body[:4] == b"NCFB":
            version = int.from_bytes(body[4:8], "big")
            if (version, len(body)) not in ((2, 36), (3, 40)):
                return
            c["feedback"] += 1
            committed, flags = struct.unpack_from("!QI", body, 24)
            if flags & 1 and committed == image_bytes and started:
                if self.flush is None:
                    self.flush = t
                c["flush_frames"] += 1
        elif body[:4] == b"NCBM" and len(body) == 44:
            if len(self.ids) >= 131072:
                raise ValueError("bitmap_limit")
            c["bitmap_frames_raw"] += 1
            bits = int.from_bytes(body[12:], "little")
            c["bits_raw"] += bits.bit_count()
            if (ident, body) in self.ids:
                c["reflected_or_same_id"] += 1
                return
            self.ids.add((ident, body))
            base = int.from_bytes(body[4:12], "big")
            while bits:
                seq = base + (bits & -bits).bit_length() - 1
                bits &= bits - 1
                if seq >= LIMIT:
                    raise ValueError("request_out_of_range")
                c["requested"] += 1
                if arrived[seq] != -1:
                    c["requested_after_seen"] += 1
                self.wanted.add(seq)

    def result(self):
        return dict(self.counts, bitmap_frames=len(self.ids), unique=len(self.wanted),
                    repeated=self.counts["requested"] - len(self.wanted),
                    requested=self.counts["requested"], first_flush_us=self.flush)


class Hook:
    def __init__(self, path, n, image_bytes, local=None, reference=None):
        self.stats = Counter()
        self.first = array("i", [-1]) * LIMIT
        self.first_matched = bytearray(LIMIT)
        self.controls = {mac: Requests() for mac in CLIENTS[:n] if not local or local == mac}
        self.start = self.eof = self.length = None
        self.last_new = self.eof_us = None
        self.issues = set()
        duplicates = set()
        try:
            for t, src, dst, port, ident, p, pos, size in packets(path, self.issues):
                if dst == SERVER and port == 9001 and src in self.controls:
                    self.controls[src].observe(t, ident, p[pos:pos+size], image_bytes,
                                               self.first, self.start is not None)
                    continue
                if (src != SERVER or port != 9000 or size < 12 or
                        (dst != GROUP and dst not in self.controls)):
                    continue
                seq, length = struct.unpack_from("!QI", p, pos)
                if size == 12 and length == 0xfffffffd:
                    if seq != image_bytes:
                        self.issues.add("length_mismatch")
                    self.length = seq
                    continue
                if size == 12 and length == 0 and self.start is not None:
                    if self.eof is None:
                        self.eof, self.eof_us = seq, t
                    elif self.eof != seq:
                        self.issues.add("conflicting_eof")
                    continue
                if not 0 < length <= 1460 or size != 12 + length:
                    continue
                if seq >= LIMIT:
                    raise ValueError("sequence_limit")
                if seq == 0 and self.start is None:
                    self.start = t
                if reference is not None and reference.first[seq] == ident:
                    self.first_matched[seq] = 1
                s = self.stats
                s["data_frames_raw"] += 1
                if self.first[seq] < 0:
                    self.first[seq] = ident
                    self.last_new = t
                    s["unique_sequences"] += 1
                    s["expanded_bytes"] += length
                    s["max_seq"] = max(s["max_seq"], seq)
                elif self.first[seq] == ident or (seq, ident) in duplicates:
                    s["same_id_frames"] += 1
                else:
                    if len(duplicates) >= LIMIT:
                        raise ValueError("repeat_limit")
                    duplicates.add((seq, ident))
                    s["repeat_data_by_id"] += 1
        except (OSError, ValueError) as exc:
            self.issues.add("unreadable" if isinstance(exc, OSError) else str(exc))
        if (self.start is None or self.eof is None or self.length != image_bytes or
                self.eof != self.stats["unique_sequences"] or self.eof != self.stats["max_seq"] + 1
                or self.stats["expanded_bytes"] != image_bytes):
            self.issues.add("incomplete_stream")

    def result(self):
        return dict(counts=self.stats, first_data_us=self.start, first_eof_us=self.eof_us,
                    last_unique_us=self.last_new, eof_sequence=self.eof,
                    complete=not self.issues, issues=sorted(self.issues))


def analyze(folder, clients, image_bytes):
    server = Hook(folder / "netclone-server_net.pcap", clients, image_bytes)
    receivers = {}
    wanted = set()
    totals = Counter()
    complete = not server.issues
    for i, (mac, q) in enumerate(server.controls.items(), 1):
        hook = Hook(folder / f"netclone-client{i}_net.pcap", clients, image_bytes, mac, server)
        local = hook.controls[mac]
        complete = complete and not hook.issues
        wanted.update(q.wanted)
        for k, v in q.result().items():
            if k != "first_flush_us":
                totals[k] += v
        receivers[f"client{i}"] = dict(
            mac=mac.hex(":"), seen_at_server=q.result(), seen_at_client=local.result(),
            delivery=hook.result(), server_first_id_also_observed=hook.first_matched.count(1),
            requested_seq_with_first_id=sum(hook.first_matched[s] for s in q.wanted),
            requested_seq_both_hooks=len(q.wanted & local.wanted))
    flushes = [v.flush for v in server.controls.values()]
    end = max(flushes) if None not in flushes else None
    elapsed = end - server.start if end is not None and server.start is not None else None
    valid = elapsed is not None and elapsed > 0 and "nonmonotonic_timestamp" not in server.issues
    totals["unique_across_clients"] = len(wanted)
    totals["redundant_across_and_within"] = totals["requested"] - len(wanted)
    return dict(status=("TIMED" if complete else "TIMED_PARTIAL") if valid else "UNTIMED",
                capture_complete=complete, clients=clients, source_bytes=image_bytes,
                target_bytes=image_bytes*clients, first_data_us=server.start, last_first_flush_us=end,
                elapsed_us=elapsed, image_MiB_s=round(image_bytes*1e6/elapsed/1048576, 4) if valid else None,
                server=server.result(), aggregate=totals, receivers=receivers,
                notes="Server QEMU virtual clock only. Timing excludes preflight and readback. "
                "Repeated bitmap requests count distinct (IPv4 ID, bitmap) sightings per client. "
                "IPv4 ID reuse, reflection and unobserved frames are possible. "
                "No proof of packet loss, disk hashes, or physical line rate.")


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("logs", type=Path)
    cli.add_argument("--clients", type=int, choices=(1, 2), required=True)
    cli.add_argument("--bytes", type=int, required=True)
    cli.add_argument("--output", type=Path, required=True)
    args = cli.parse_args()
    if args.bytes <= 0:
        cli.error("positive --bytes required")
    report = analyze(args.logs, args.clients, args.bytes)
    args.output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print("AB_PCAP", *(f"{k}={report[k]}" for k in (
        "status", "capture_complete", "clients", "source_bytes", "target_bytes",
        "first_data_us", "last_first_flush_us", "elapsed_us", "image_MiB_s")),
        "server", dict(report["server"]["counts"]), "aggregate", dict(report["aggregate"]))
    if report["status"] == "UNTIMED":
        raise SystemExit(2)


if __name__ == "__main__":
    main()
