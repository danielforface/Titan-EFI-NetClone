# TITAN / Physical 28-station performance investigation

Status: **Draft PR, CI evidence required. DO NOT MERGE OR DEPLOY TO 28 PRODUCTION STATIONS BEFORE PHYSICAL QUALIFICATION.**

## Observations (reported from physical experiment)

- 28 stations on an isolated gigabit switch completed restores and booted.
- One directly attached receiver and a large multicast cohort both experienced poor
  transfer speed; the rate reportedly changed very little with cohort size.
- This is compatible with multicast's shared stream: client count does not
  linearly multiply sender traffic. It does not itself prove a NIC limit.
- FAST/NO-SHA was selected; successful boot is not byte-for-byte verification.

## Root-cause mechanism found in production code

Client: an ordinary in-flight BlockIo2 write previously forced **UsedPct >= 65**.
Server: NcGovTune treats **UsedPct >= 60** as mild congestion, increasing
DelayUs repeatedly even with zero NACKs. NcGovTuneBurst also reduces burst
toward 4 when UsedPct >= 60.

The host regression reconstructs the production governor with all 28 clients
healthy, no losses, and feedback sent every 250ms:

- Artificial 65%: DelayUs reaches 20,000, Burst 4, modeled 285 KiB/s.
- Real 5%: DelayUs decreases to 200, Burst grows to 16, modeled
  114,062 KiB/s.
- A single missing fresh receiver report out of 28 can independently
  hold Burst at 4 and increase the delay under the existing safety policy.

These are *policy envelopes*, not measured physical throughput. The physical
receiver's measured busy ratio and network link are not known from this test.

## Corrections

1. Removed fabricated 65% load during normal BlockIo2 in-flight writes.
   Feedback now uses actual UDP tank, staged-buffer and reorder occupancy.
2. When a disk write genuinely blocks progress, the existing explicit
   95% feedback remains intact. Receive overflow, timeout, grant, exact image
   length, disk flush, repair and retransmission protections are unchanged.
3. Corrected pacing double-charging: the old pacing loop performed NACK
   service and UDP Poll *in addition to* an entire requested delay. The
   measured service time now consumes the requested pacing budget.
4. Added NET_CAUSAL_5S read-only measured timing: wall time spent in the
   pacing loop, actual Stall time, control service time, UDP4 Poll time,
   receiver freshness, rate envelope, source I/O and GUI cost.
5. Added tools/diagnose_bottleneck.py, machine-readable JSON in QEMU
   artifacts, and strict host tests for 1/28 receivers, one stale report,
   BlockIo2 false pressure and budget-based pacing.

## CI certification

- Native Linux and Windows: portable contract, math, mock and static tests.
- EDK II X64 RELEASE: real UEFI EFI binary.
- QEMU OVMF: 2-client RAW, 2-client SPARSE with async receiver, one-client
  UNICAST, exact SHA-256 source/destination verification and disk-flush receipts.
- No CI test alone proves production NIC speed or 28-station reliability.

## Field acceptance protocol

1. Retain the last physically proven binary and the current 28-station
   restore records. Never replace it on every station at once.
2. Use an expendable target disk and matching source image, same cabling,
   same storage choice and same FAST/VERIFY choice for the comparison.
3. On a single physical receiver, obtain three consecutive NET_CAUSAL_5S
   and NET_PATH_5S windows **after** streaming has stabilized. Record:
   wireKiBs, policyKiBs, paceWallMs, pacePollMs, paceControlMs, freshPeers,
   cohort, configuredDelayUs, configuredBurst, diskMinKiBs,
   txNotReady, sourceReadMs, NACK rate and cache misses.
4. Confirm no RX overflow, no watchdog, full source byte count, disk flush,
   successful boot and (on validation disks) VERIFY/readback.
5. Repeat a *small* cohort first and then the full 28 on isolated LAN,
   comparing source/target checks and NACK repair pressure. Expand only
   after the current sample passes.
6. Diagnose remaining throttling only from measured data, using
   tools/diagnose_bottleneck.py on captured text logs. A code-model
   pacer cap or 1Gbps link label is **not** a measured Goodput claim.

### Rollback and abort

- If speed improves but any client fails or stalls, immediately revert to
  the last field-proven EFI and preserve error logs/packet captures.
- Never suppress NACK protection, tank overflow abort or EFI TX lifetime
  guards to inflate throughput.
- Draft PR remains separate from main.
