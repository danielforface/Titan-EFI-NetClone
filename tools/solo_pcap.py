"""Compare one synthetic TITAN QEMU unicast session across two classic PCAPs.

Observe the same guest frames at the two filter-dump hooks. The host socket
multicast backend can reflect a sender's own packet back into its capture.
Retain raw counts and also group by sequence/IPv4 ID as a diagnostic proxy.
Neither observation establishes a physical drop, guest delivery or disk I/O.
"""
import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path
import struct

FORMATS = {bytes.fromhex(h): (order, scale) for h, order, scale in (
    ("d4c3b2a1", "<", 1_000_000), ("a1b2c3d4", ">", 1_000_000),
    ("4d3cb2a1", "<", 1_000_000_000), ("a1b23c4d", ">", 1_000_000_000))}
SERVER = bytes.fromhex("525400123401")
CLIENT = bytes.fromhex("525400123402")
MAX_DATA = 1048576
MAX_BITMAPS = 32768
MAX_BITS = 262144
MAX_SECONDS = 3600


def read_frames(path):
    with path.open("rb") as f:
        header = f.read(24)
        if len(header) != 24 or header[:4] not in FORMATS:
            raise ValueError("unsupported_or_truncated_header")
        order, scale = FORMATS[header[:4]]
        if struct.unpack_from(order + "I", header, 20)[0] != 1:
            raise ValueError("not_ethernet")
        while True:
            rec = f.read(16)
            if not rec:
                return
            if len(rec) != 16:
                raise ValueError("truncated_record")
            sec, frac, size, orig = struct.unpack(order + "4I", rec)
            if size > 262144 or size > orig or frac >= scale:
                raise ValueError("invalid_record")
            pkt = f.read(size)
            if len(pkt) != size or size != orig:
                raise ValueError("truncated_packet_or_snaplen")
            yield sec * 1_000_000 + frac * 1_000_000 // scale, pkt


def datagram(packet):
    if len(packet) < 14 or packet[12:14] != b"\x08\x00":
        return
    src, dst = packet[6:12], packet[:6]
    if (src, dst) not in ((SERVER, CLIENT), (CLIENT, SERVER)):
        return
    if len(packet) < 34:
        raise ValueError("short_ip_header")
    if packet[23] != 17:
        return
    off = 14 + 4 * (packet[14] & 15)
    length, ipid, frag = struct.unpack_from("!HHH", packet, 16)
    if packet[14] >> 4 != 4 or off < 34 or off + 8 > len(packet) or frag & 0x3fff:
        raise ValueError("invalid_or_fragmented_ipv4")
    sport, dport, size = struct.unpack_from("!HHH", packet, off)
    if size < 8 or off + size != 14 + length or off + size > len(packet):
        raise ValueError("invalid_udp_length")
    if ((src == SERVER and sport in (9000, 9001) and dport == 9000) or
            (src == CLIENT and sport == 9000 and dport == 9001)):
        return src, ipid, packet[off + 8:off + size]


class Capture:
    def __init__(self, path):
        self.stats = Counter()
        self.seconds = defaultdict(Counter)
        self.data = Counter()
        self.ids = set()
        self.first = {}
        self.requests = Counter()
        self.before_data = Counter()
        self.bitmaps = set()
        self.start = self.last = None
        self.eof = self.length = None
        self.issue = None
        try:
            for stamp, pkt in read_frames(path):
                record = datagram(pkt)
                if record:
                    self.observe(stamp, *record)
                    key = "stream" if record[0] == SERVER else "control"
                    self.stats[key + "_ethernet_bytes_raw"] += len(pkt)
        except OSError:
            self.issue = "missing_or_unreadable"
        except ValueError as exc:
            self.issue = str(exc)
        if not self.issue and (not self.length or not self.eof or not self.data):
            self.issue = "unobserved_length_data_or_eof"

    def observe(self, stamp, src, ipid, body):
        if self.start is None:
            self.start = stamp
        second = (stamp - self.start) // 1_000_000
        if second < 0 or second >= MAX_SECONDS:
            raise ValueError("timestamp_out_of_bounds")
        row = self.seconds[second]
        s = self.stats

        def count(key, value=1):
            s[key] += value
            row[key] += value

        if src == CLIENT:
            if len(body) == 44 and body[:4] == b"NCBM":
                count("bitmap_frames_raw")
                base = int.from_bytes(body[4:12], "big")
                bits = int.from_bytes(body[12:], "little")
                count("bitmap_bits_raw", bits.bit_count())
                if (ipid, body) in self.bitmaps:
                    count("bitmap_same_id_reobservations")
                    return
                if len(self.bitmaps) >= MAX_BITMAPS or s["requested_bits"] + bits.bit_count() > MAX_BITS:
                    raise ValueError("request_budget_exceeded")
                self.bitmaps.add((ipid, body))
                count("bitmap_frames_by_id")
                while bits:
                    seq = base + (bits & -bits).bit_length() - 1
                    bits &= bits - 1
                    if seq >= 1 << 64:
                        raise ValueError("bitmap_sequence_overflow")
                    count("requested_bits")
                    count("repeat_requests" if seq in self.requests else "unique_requests")
                    if seq in self.data:
                        count("requests_after_data")
                    else:
                        count("requests_before_data")
                        self.before_data[seq] += 1
                    self.requests[seq] += 1
            elif body[:4] == b"NCFB" and len(body) in (24, 36, 40):
                count("feedback_frames_raw")
                row["last_expected_seq"] = int.from_bytes(body[8:16], "big")
                if len(body) >= 36:
                    row["last_committed_bytes"] = int.from_bytes(body[24:32], "big")
            elif body[:4] == b"NCNK":
                count("legacy_nacks_raw")
            elif body[:4] in (b"NCBM", b"NCFB"):
                raise ValueError("invalid_control_length")
            return
        if len(body) < 12:
            raise ValueError("short_stream_header")
        seq, size = struct.unpack_from("!QI", body)
        if size in (0xff_ff_ff_fd, 0):
            if len(body) != 12:
                raise ValueError("bad_marker")
            attr = "length" if size else "eof"
            if getattr(self, attr) not in (None, seq):
                raise ValueError("conflicting_" + attr)
            setattr(self, attr, seq)
            count(attr + "_markers")
            return
        if size in (0xfffffffa, 0xfffffffb, 0xfffffffe, 0xffffffff):
            count("other_markers")
            return
        zero = size == 0xfffffffc and len(body) == 12
        if not zero and not (0 < size <= 1460 and size == len(body) - 12):
            raise ValueError("bad_data_length")
        if not self.length:
            raise ValueError("data_before_length")
        if s["data_frames_raw"] >= MAX_DATA:
            raise ValueError("data_budget_exceeded")
        count("data_frames_raw")
        self.data[seq] += 1
        if (seq, ipid) in self.ids:
            count("data_same_id_reobservations")
            return
        self.ids.add((seq, ipid))
        if seq in self.first:
            count("repeat_data_by_id")
        else:
            self.first[seq] = ipid
            count("first_data")
            count("unique_expanded_bytes", 1048576 if zero else size)
            if self.last is not None:
                gap = stamp - self.last
                s["max_first_gap_us"] = max(gap, s["max_first_gap_us"])
                row["max_first_gap_us"] = max(gap, row["max_first_gap_us"])
            self.last = stamp

    def summary(self):
        self.stats["distinct_first_ipv4_ids"] = len(set(self.first.values()))
        return dict(issue=self.issue, length_bytes=self.length, eof_seq=self.eof,
                    counts=self.stats, seconds=[dict(second=k, **v)
                        for k, v in sorted(self.seconds.items())])


def compare(folder, trace=None):
    server, client = [Capture(folder / ("netclone-" + name + "_net.pcap"))
                      for name in ("server", "client1")]
    counts = Counter()
    samples = []
    keys = set(server.data) | set(client.data) | set(server.requests) | set(client.requests)
    for seq in sorted(keys):
        tx, rx = server.data[seq], client.data[seq]
        first = server.first.get(seq)
        matched = first is not None and (seq, first) in client.ids
        if tx and not rx:
            counts["data_seq_server_only"] += 1
        if rx and not tx:
            counts["data_seq_client_only"] += 1
        if tx and rx:
            counts["data_seq_both"] += 1
        if tx and not matched:
            counts["server_first_id_unobserved_at_client"] += 1
        if tx and rx and server.first[seq] != client.first[seq]:
            counts["different_first_id"] += 1
        if tx and rx and server.first[seq] != client.first[seq] and matched:
            counts["server_first_id_observed_late"] += 1
        if client.requests[seq]:
            counts["requested_seq_client"] += 1
            if client.before_data[seq]:
                counts["requested_seq_before_client_observation"] += 1
            else:
                counts["requested_seq_already_observed_by_client_hook"] += 1
            if matched:
                counts["requested_seq_with_server_first_id_at_client"] += 1
            if not server.requests[seq]:
                counts["requested_seq_client_only"] += 1
        row = dict(seq=seq, server_data=tx, client_data=rx, server_first_id_at_client=matched,
                   server_requests=server.requests[seq], client_requests=client.requests[seq],
                   client_requests_before_data=client.before_data[seq])
        if trace:
            trace.write(json.dumps(row) + "\n")
        if len(samples) < 16 and (not matched or client.requests[seq]):
            samples.append(row)
    full = (not server.issue and not client.issue and server.length == client.length
            and server.eof == client.eof and all(
                len(c.data) == c.eof and min(c.data) == 0 and max(c.data) == c.eof - 1
                and c.stats["unique_expanded_bytes"] == c.length for c in (server, client)))
    return dict(status="ALL_SEQUENCES_OBSERVED" if full else "PARTIAL_OR_UNSUPPORTED",
                server=server.summary(), client=client.summary(), comparison=counts, samples=samples,
                interpretation="Independent 1s bins from each hook's first stream/control frame. "
                "First sighting is not guaranteed to be the primary. Sequence plus IPv4 ID "
                "is a retry proxy only. Reflections and ID reuse are possible. Bitmap counts "
                "group same-ID identical bodies. A request can target EOF. Absence from a "
                "capture is not proof of loss. These hooks do not measure guest acceptance or disk integrity.")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("logs", type=Path)
    p.add_argument("--output", type=Path, required=True)
    p.add_argument("--trace", type=Path)
    args = p.parse_args()
    if args.trace:
        with args.trace.open("w", encoding="utf-8") as out:
            report = compare(args.logs, out)
    else:
        report = compare(args.logs)
    args.output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print("SOLO_PCAP", report["status"], "server", dict(report["server"]["counts"]),
          "client", dict(report["client"]["counts"]), "comparison", dict(report["comparison"]))


if __name__ == "__main__":
    main()
