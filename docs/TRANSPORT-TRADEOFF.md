# TITAN transmission choices for a classroom LAN

Keep fleet progress. Keep native multicast selective repair as the default. A future
negotiated coded path should earn its bandwidth on sustained, dispersed loss.
A slow disk needs its own capacity decision. Extra parity cannot raise disk speed.

## Baseline cost and replay credit

Baseline `48433362` sends 40-byte NCFB v3 reports every 50 ms during normal
streaming. With Ethernet framing, each occupies 106 bytes of reverse link time.
At 28 peers the nominal load is 560 reports/s, or 474,880 bit/s. The extra
12 bytes for committed bytes and flags account for just 53,760 bit/s.
At 128 peers all normal reports occupy 2,170,880 bit/s. Full-duplex reverse
traffic does not consume the forward line budget. Firmware time in blocking
sends, processing reports, drawing dashboards and waiting for stale credit is
a separate cost. Measure those intervals and repair traffic independently.
These counts exclude READY, NACKs, disk waits, retries and final receipts.

The hold threshold is half the smaller negotiated window after 1,024 reserved
records. For 8,192 slots that is 3,584 records, just 44.098 ms at 1 Gbit/s
with full 1,460-byte data frames. Even perfectly healthy peers can encounter
a hold before the next 50 ms report. At 65,536 slots it is 396.878 ms.
The corresponding sender cache arrays cost 16,883,712 / 135,069,696 bytes
and receive reorder arrays 16,785,408 / 134,283,264 bytes, plus optional
65,536 / 524,288 bytes of ingress tags. This excludes the RX tank, disk staging,
queues and allocator overhead. Advertise progress before credit gets tight.

## Wire experiment

Run from this checkout with Python 3.12, standard library only.

```sh
python tools/transport_tradeoff.py
python tools/transport_tradeoff.py --json > tradeoff.json
python -m unittest discover -s tests -p test_transport_tradeoff.py
```

The model uses seed 20261220 and a 104,652,800-byte dense source aligned for
both formats. It computes an **optimistic sender wire ceiling** in decimal
Mbit/s by dividing useful source bits by total forward serialization time.
The untagged 1 Gbit/s link charges 66 bytes per UDP payload for IPv4/UDP,
Ethernet header, FCS, preamble and interframe gap. It assumes perfect repair
delivery in one round, coalesced requests, and no firmware, CPU, disk, pause,
startup or shutdown delays. Reverse traffic is tallied separately with one
44-byte bitmap per affected aligned 256-source window per receiver and baseline
heartbeats. This is a cost proxy, including for hypothetical coded modes.
There is no claim that an existing endpoint accepts those modes.

| Peers | Independent erasures per peer | Original | 32+1 | 32+8 | Conditional parity |
|---:|---:|---:|---:|---:|---:|
| 28 | 0 | 949.3 | 896.7 | 739.8 | 924.7 |
| 28 | 0.1% | 923.6 | 896.0 | 739.8 | 900.0 |
| 1 | 1% | 939.9 | 894.3 | 739.8 | 915.5 |
| 2 | 1% | 930.7 | 892.3 | 739.8 | 908.9 |
| 8 | 1% | 881.3 | 878.1 | 739.8 | 861.2 |
| 28 | 1% | 762.6 | 836.5 | 739.8 | 809.5 |
| 64 | 1% | 643.9 | 775.4 | 739.8 | 858.1 |
| 128 | 1% | 550.0 | 696.0 | 739.8 | 859.3 |

Each receiver independently loses a fixed rounded count of primary frames
drawn without replacement, including parity. The packet counts differ
between formats. The same source and impairment rate are used throughout.
Separate scenarios erase 32 consecutive frames at one peer or all peers.

* **Original** uses 1,460 data + 12 header bytes. One retransmission per
  distinct hole gives the same server TX cost under all three routing models.
  `group` broadcasts repairs to the cohort via multicast. `frontier` takes one
  fresh cumulative snapshot per aligned window and targets only below the
  second-smallest missing sequence. `route` is an optimistic oracle with exact
  missing sets. Actual timestamps, retries and queueing vary in firmware.
* **Coded** uses 1,400 data + 48 header bytes, with four stripes interleaved.
  `coded0` isolates the framing change. `coded1` and `coded8` recover at rank 32.
  For insufficient rank, request all missing systematic symbols and use ideal
  selective delivery. The four-stripe layout and this fallback are experimental.
  Four 32+8 stripes alone need 224,000 symbol bytes, plus 11,328 scratch bytes
  for one scalar recovery, metadata, GF tables and other buffers.
* **Conditional parity** uses coded framing with no upfront parity. Compare
  the union of source gaps to the maximum per-peer rank deficit in each stripe.
  Send fresh parity only if the deficit is at most eight, TX strictly falls
  and aggregate repair deliveries do not rise. A final row needed by one
  recipient goes directly to that recipient. This ideal planner requires
  timely, exact stripe reports and a compatible decoder.

For a 32-frame localized burst at 28 peers, the frontier rule reduces
repair deliveries from 896 to 32. A common burst still needs 896 deliveries.
With 1% independent loss, a single frontier snapshot reduces 491,316 to
484,620 deliveries, far from the oracle's 80,052. Do not extrapolate isolated
loss savings to distributed loss. Observe the distribution of deficits,
repair TX share, receiver pressure and CPU cost before selecting a coded mode.
A single seed is illustrative. Repeat with `--seed` and measured loss traces
before using a threshold in production.

## One slow receiver

A capacity bound for 10 GiB, 100 MiB/s main, one 25 MiB/s disk and 128 MiB
of usable buffering gives a healthy finish no earlier than 404.48 s if
everyone stays contiguous. Independent indexed replay could finish the main
pass in 102.4 s but must then supply at least 7,552 MiB again to the slow
peer if it retained only a prefix. The last disk still requires at least
409.6 s. This assumes unrestricted rereads, ideal overlap and no competing
I/O. Independent replay requires an immutable seekable source and verified
per-peer completion. Preserve the cache guard for non-seekable streams.

## Native scalar experiment

Use a trusted checkout of the NEXT research branch at
`7ee1c428e3af889fcc3d88f0ae01c9c3fb980902` for the explicit argument.
The script builds two temporary binaries with Linux GCC and leaves the
research source unchanged.

```sh
python tools/transport_codec_lab.py /path/to/research/next/core
```

AMD EPYC 9V74, GCC 14.2, -O2, five trials of 128 stripes, median useful
Mbit per process CPU second on hot buffers. This only times scalar encoding
and packet assembly, excluding network, hashes, decode, disk and UEFI costs.

| K=32 with packet assembly | Reference | 1 KiB CRC lookup table |
|---|---:|---:|
| No parity | 746.6 | 2,954.7 |
| One row | 726.5 | 2,560.0 |
| Eight rows | 524.7 | 1,299.5 |

Only the CRC update changed in the test copy. The 1,440-packet fixture
covered every payload size from 1 to 1,400 plus a full stripe. All 1,105,820
bytes matched between binaries. Separate one- and eight-erasure recovery
checks passed. The 32+8 CPU result is evidence for optimizing packet assembly
in any future simulator or coded prototype. The original TITAN datagram
does not use this NEXT CRC loop. No field speedup follows from this test.
