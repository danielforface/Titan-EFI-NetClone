# Measuring TITAN network deployment

The reference is the mature product at 48433362fdf5fe855bacf5674f86a14894dc4e3e
(CI 362). The reference build should hash to
`eef13693bdbcdd1ad8853a7d90d03d9841933dec258077bc31a59486ab1c69a1`.
Both server and receivers boot the same build within a trial. All disks
are disposable files. Source and destination files are freshly created for
each test. The RAW source has 314,572,800 bytes, seed 12345, SHA-256
`4a5ee1b1927913fed2e283078aa9efe6d6e41300c598b61a9877f30165a5b9ca`.
It contains synthetic bytes, unsuitable for booting Windows.

## Reproduction on an isolated Linux runner

Install QEMU x86, OVMF, dosfstools and mtools. Place both CI EFI artifacts
at the checkout root. Use Python 3.12 with assertions enabled. Keep each
UDP pair isolated from other trials, as guests share emulated ports.

```sh
python tools/compare_transport.py --before Reference-362.efi --after NetCloneApp-CI.efi --clients 1 --mib 300 --order AB --output pair1
python tools/compare_transport.py --before Reference-362.efi --after NetCloneApp-CI.efi --clients 2 --mib 300 --order BA --output pair2
python tools/compare_fanout.py --before Reference-362.efi --after NetCloneApp-CI.efi --clients 4 --mib 300 --output switch4
```

CI also runs the other order for each UDP pair and a one-client switch
control. AB and BA run on separate hosts. Each pair shares one runner.
Throughput is 300 MiB divided by time from sequence zero to the first
complete FLUSHED receipt from the last station. It excludes preflight,
boot and subsequent verification. Source VERIFY, complete client disk
hashes, matching lengths, drained tokens and all named stations matter.
Parallel goodput per station counts one image even when total disk bytes
are multiple images.

* UDP uses the server QEMU packet clock. The socket multicast backend also
  carries the one-client Ethernet unicast. Reflected frames are deduplicated
  by sequence and IPv4 ID. Capture gaps and ID reuse can limit this estimate.
  NCBM requested records, unique holes and observed data repeats have
  separate counters. No time differences use two VM clocks.
* The switched arm uses a localhost framed TCP backend, a host monotonic
  clock and private FAT boot disks. Count multicast once at switch ingress.
  Subtract the actual EOF sequence from total data frames. Chunk boundaries
  mean a simple division by 1460 would be wrong. This arm changes scheduling,
  buffering and capture overhead. Compare versions within each setup.
* Firmware JOB_FLUSH_RESULT measures from first submission attempt to
  all exact disk receipts on the server clock. The console retains LAST JOB.
  dataRepairTx counts successful local repair completions including proactive
  replays, excluding EOF. TX_REPAIR_PIPE_RESULT also includes EOF attempts
  and omits synchronous sends. Neither counter proves network delivery.
  A sequence-zero through EOF frontier without a durability flag only tells
  the sender to avoid speculative suffix data while the disk is busy.

## Why measurement changed the controller

In CI 363, one UDP pair produced 146,176 repeated data records on the reference
and 54,482 with receive service, repair pacing and speculative replay changes.
The first sender IDs for 48,151 requested sequences in that candidate were
absent at the receiver hook. The governor still probed with thousands of
records of lag. In the two-receiver candidate 406 data repeats appeared even
though both receivers had every first ID and requested zero bitmap repairs.
That workflow also exposed a separate early serial shutdown in the 24 MiB
audit. The full SHA, byte count, success flag and line terminator are now
required before closing the guests.

The controller samples first admissions of distinct client gaps, with a
minimum run and a relative threshold to ignore sparse noise. It prices
accepted repairs against forward time, caps each extra wait and can probe
again after a quiet period. Replay holds and terminal repair retain their
own liveness rules. A physical NIC, link and classroom still require
separate qualification. Do not use virtual MiB/s as a PHY rating.

## Separating CPU emulation from packet repair

The switched job always runs the full TCG pair. On Linux runners with KVM
it then repeats the pair with `--accel kvm` and a new output directory.
This keeps the CPU model, one vCPU per guest, virtio devices, source, binaries,
host switch and clocks fixed within that job. Explicit KVM has no silent
fallback. A machine without the device records the absence separately.
TCG runs first, so cache warmth and host scheduling may still affect the delta.
Both paths include virtual disk work and host switching. Neither measures a
physical NIC. Reproduce by appending `--accel kvm` to the fanout command
and selecting an unused output directory on a Linux KVM host.

After every required job passes, the X64 lab kit bundles the tested candidate,
boot path, SHA-256 manifest and a CSV of all measured pairs. A blank bitmap
column means the switch used ingress counters without per-client capture.
The reference stays in a separate artifact. Keep physical tests isolated and
use blank disposable destination disks.

## Four-receiver KVM failure and bounded recovery

Run 369 on the original synchronous switch timed out with both firmwares.
On the candidate, all receivers stopped at sequence 60,631 and all reported
80 MiB durable. The sender reported a burst of EFI device errors. On one
receiver, 114 initially missing records inflated to 130,302 bitmap requests
in 1,143 control frames. These requests do not prove retransmission.
The exact driver or switch trigger is unresolved. The shared lock around
blocking socket writes was one source of correlated pressure.

The revised host switch uses bounded queues per port, preserves each source's
order, records per-port backlog and never counts an enqueued frame as a
receipt. Pass --serial-bridge to reproduce the old switch. Always compare
against a fresh reference on the same backend. The dedicated silent suffix
and isolated loss tests keep their previous transport and integrity checks.
Each timed record still requires all final receipts, disk comparisons and
a matching TX ledger. A terminal client error fails promptly and records
partial counters without manufacturing a throughput measurement.

The receiver sends at most three full bitmaps at the same unchanging base.
Thereafter it probes only the oldest hole, with bounded increasing spacing.
Advancing that base immediately restores fast recovery. In the TX pipeline,
a cluster of failed completions blocks fresh submissions and service retries
share a cooldown. A retry retains the original packet and ownership history.
The failure budget and fail-closed completion path remain in effect.
