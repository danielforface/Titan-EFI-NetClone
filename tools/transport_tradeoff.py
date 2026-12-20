#!/usr/bin/env python3
"""Deterministic multicast wire-budget experiment. No firmware, disks or sockets.

Run `python tools/transport_tradeoff.py --json > results.json` for all cohorts.
Default output is the 28-receiver view. See docs/TRANSPORT-TRADEOFF.md.
"""
import argparse
from collections import Counter, defaultdict
import json
from math import ceil, lcm
from random import Random

SEED = 20261220
PEERS = (1, 2, 8, 28, 64, 128)
CASES = ("clean", "one_burst", "shared_burst", "independent_0.1%", "independent_1%")
# Ethernet preamble+SFD / MAC / IPv4 / UDP / FCS / IFG. Full duplex, no VLAN.
OUTER = 8 + 14 + 20 + 8 + 4 + 12
LINE = 1_000_000_000
BITMAP = 256
K, DEPTH = 32, 4
RAW, CODED = 1460, 1400
# Equal source sizes divisible by complete 256-packet windows in both formats.
SOURCE = 4 * lcm(RAW * BITMAP, CODED * BITMAP)
POLICIES = ("group", "frontier", "route", "coded0", "coded1", "coded8", "on_demand")


def losses(case, n_packets, peer, seed):
    """Fixed counts sampled uniformly without replacement, or one 32-frame burst."""
    if case == "shared_burst" or (case == "one_burst" and peer == 0):
        return range(2048, 2080)
    if case.startswith("independent"):
        rate = float(case.split("_")[1].strip("%")) / 100
        return Random(seed + peer).sample(range(n_packets), round(rate * n_packets))
    return ()


def demand(case, peers, policy, seed):
    """Return list per peer of systematic frames still missing after local decode."""
    if policy in ("group", "frontier", "route"):
        return [losses(case, SOURCE // RAW, p, seed) for p in range(peers)]
    r = {"coded0": 0, "coded1": 1, "coded8": 8, "on_demand": 0}[policy]
    rows = []
    for p in range(peers):
        stripes = defaultdict(list)
        width = K + r
        for slot in losses(case, SOURCE // CODED // K * width, p, seed):
            # Send column 0 of 4 stripes, then column 1 of those stripes, etc.
            stripe = slot // (DEPTH * width) * DEPTH + slot % DEPTH
            stripes[stripe].append(slot // DEPTH % width)
        missing = []
        for stripe, erased in stripes.items():
            if len(erased) > r:
                # Conservative uncoded fallback: request all missing systematic
                # symbols when initial rank is too low, even with some parity.
                missing.extend(stripe * K + j for j in erased if j < K)
        rows.append(missing)
    return rows


def plan(rows, policy):
    """Ideal, lossless one-round repair, exact request grouping and fresh reports."""
    need = Counter(seq for row in rows for seq in row)
    ncbm = sum(len({seq // BITMAP for seq in row}) for row in rows)
    tx = len(need)
    copies = sum(len(rows) if policy == "group" or n > 1 else 1
                 for n in need.values())
    parity = 0
    if policy == "frontier":
        # A single cohort snapshot per aligned window after that window has
        # arrived. Each peer reports only its earliest gap. No inference from
        # future missing records until the first gap is repaired.
        gaps = defaultdict(dict)
        for peer, row in enumerate(rows):
            for seq in row:
                window = gaps[seq // BITMAP]
                window[peer] = min(seq, window.get(peer, seq))
        limit = {i: sorted(window.values())[1] if len(window) >= 2 else (i + 1) * BITMAP
                 for i, window in gaps.items()}
        copies = sum(1 if seq < limit[seq // BITMAP] else len(rows) for seq in need)
    if policy == "on_demand":
        # Generate up to 8 fresh coded rows only where independent gaps differ.
        # Strictly save both server slots AND aggregate delivery slots (or tie RX).
        groups = defaultdict(Counter)
        for peer, row in enumerate(rows):
            for seq in row:
                groups[seq // K][peer] += 1
        stripe_costs = defaultdict(Counter)
        for seq, n in need.items():
            tally = stripe_costs[seq // K]
            tally["tx"] += 1
            tally["rx"] += len(rows) if n > 1 else 1
        for stripe, peers in groups.items():
            count = max(peers.values())
            direct = stripe_costs[stripe]
            # Last rows needed by one recipient can be unicast.
            coded_rx = sum(len(rows) if sum(n >= j for n in peers.values()) > 1 else 1
                           for j in range(1, count + 1))
            if count <= 8 and count < direct["tx"] and coded_rx <= direct["rx"]:
                tx += count - direct["tx"]
                copies += coded_rx - direct["rx"]
                parity += count
    return ncbm, tx, copies, parity


def run(peers, case, policy, seed):
    coded = policy not in ("group", "frontier", "route")
    data_size, header = (CODED, 48) if coded else (RAW, 12)
    forward = SOURCE // data_size
    proactive = (forward // K) * {"coded1": 1, "coded8": 8}.get(policy, 0)
    rows = demand(case, peers, policy, seed)
    ncbm, repairs, copies, parity = plan(rows, policy)
    wire_bytes = (forward + proactive + repairs) * (data_size + header + OUTER)
    seconds = wire_bytes * 8 / LINE
    ncfb = ceil(seconds / 0.05) * peers
    return dict(peers=peers, case=case, policy=policy, data_packets=forward,
                upfront_parity=proactive, repair_tx=repairs, repair_parity=parity,
                repair_deliveries=copies, ncbm_frames=ncbm, ncfb_frames=ncfb,
                tx_wire_bytes=wire_bytes, rx_wire_bytes=(44 + OUTER) * ncbm +
                (40 + OUTER) * ncfb, upper_mbps=round(SOURCE * 8 / seconds / 1e6, 3))


def slow():
    """Optimistic capacity bound: one 25 MiB/s writer among fast peers."""
    size, rate, disk, ram = 10240, 100, 25, 128  # MiB, MiB/s, MiB/s, MiB
    t_main = size / rate
    return dict(source_mib=size, main_mib_s=rate, slow_mib_s=disk, ram_mib=ram,
                paced_fast_min_s=max(t_main, (size - ram) / disk),
                indexed_fast_min_s=t_main,
                indexed_extra_mib=max(0, size - ram - disk * t_main),
                last_flush_min_s=max(t_main, size / disk))


def baseline_controls(peers):
    """Pre-change heartbeat envelope, excluding requests, READY and disk waits."""
    return dict(peers=peers, ncfb_per_s=20 * peers, ncfb_bps=8 * 20 * peers * (40 + OUTER),
                progress_increment_bps=8 * 20 * peers * 12)


def memory(slots):
    """Pre-change raw cache / reorder arrays, excluding allocator and other pools."""
    # Packet, UINT32 length, UINT64 sequence, BOOLEAN valid. RX strips 12 bytes.
    usable = (slots - 1024) // 2
    return dict(slots=slots, tx_array_bytes=slots * (2048 + 4 + 8 + 1),
                rx_array_bytes=slots * (2036 + 4 + 8 + 1), optional_rx_tags_bytes=slots * 8,
                hold_credit_records=usable, hold_credit_ms=round(
                    1000 * usable * (RAW + 12 + OUTER) * 8 / LINE, 3))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--json", action="store_true")
    parser.add_argument("--seed", type=int, default=SEED)
    args = parser.parse_args()
    rows = [run(n, case, policy, args.seed) for n in PEERS for case in CASES
            for policy in POLICIES]
    if args.json:
        print(json.dumps(dict(seed=args.seed, source_bytes=SOURCE, link_bps=LINE,
                              slow_writer_bound=slow(),
                              baseline_heartbeat=[baseline_controls(n) for n in PEERS],
                              memory=[memory(n) for n in (8192, 16384, 32768, 65536)],
                              results=rows), indent=2))
    else:
        print("MODEL ONLY, 28 peers. Mbit/s is the wire upper bound.")
        print("case               policy      repair_TX delivery_RX   Mbit/s")
        for row in rows:
            if row["peers"] == 28:
                print("{case:18s} {policy:10s} {repair_tx:10d} {repair_deliveries:11d} {upper_mbps:8.3f}".format(**row))
        print("One slow writer", slow())


if __name__ == "__main__":
    main()
