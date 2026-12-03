# TITAN Network Throughput Investigation — Stage 1

Incident: sustained ~8 MB/s with ONE PXE receiver on isolated classroom switch.
Do not confuse MB/s with Mb/s: 8 MB/s = 64 Mbps.

## Physical diagnosis — first priority
At 100Base-TX, 100 Mbps is 12.5 MB/s before frame/protocol overhead.
At 1000Base-T, 1 Gbps is 125 MB/s before overhead, ~100+ MB/s is
plausible with a tuned software network stack. If either connected
switch port negotiates only 100 Mbps, software cannot supply 1 Gbps.

Standard UEFI Simple Network Mode does not expose negotiated PHY link
speed. The new NET_PHY_INFO prints UNKNOWN intentionally along with SNP
capabilities. Read link rate from the switch port management page, or
while the relevant PC is in Windows run (PowerShell):

    Get-NetAdapter | Format-Table Name,Status,LinkSpeed,InterfaceDescription

Check both server and receiving PC plus cable quality. A local
iperf3 test between two Windows PCs on the same ports and isolated
switch will distinguish physical-path problems from UEFI problems,
if iperf3 is available locally.

## Source-code evidence (CI #219 / HEAD 7859f2f)
- 1460 data bytes per UDP packet; 1 UDP4 Transmit request at a time;
  every token completion is polled BEFORE sending next packet.
- Pacer begins with 4 packets every 1000 microseconds:
  5.84 MB/s nominal, ignoring overhead. It can adapt towards
  16 packets every 250us: 93.44 MB/s nominal before UEFI and PHY.
- RAW and Sparse previously invoked control UDP4 polling after every
  payload packet. Retransmit cache copies a full frame per sequence.
- Pre-existing NET_PERF_5S reports wire/logic/NACK/repair/disk rates,
  but did not isolate token-wait, control, source I/O and graphics.

## Implemented, guarded first optimization
- Service control every 8 packets in ordinary forward data/zero loops,
  or immediately if RX callback is signaled or buffer pressure >=75%.
  Maintain independent control servicing throughout deliberate pacing,
  preflight, EOF, PXE and repair-grace loops.
- Additional read-only NET_PATH_5S records measured packet send
  completions, mean/peak TX time, control service calls/duration,
  requested pacing budget, source disk reads, GUI painting and
  EFI_NOT_READY pressure. Nominal pacer rate is distinguished from
  measured payload rate. Timers are *not* additive due to nesting.
- No packet framing or integrity contract change. SHA-256, physical
  flush and provisioning status remain required.
- Native host tests and QEMU byte-for-byte two-client / sparse / single
  unicast tests remain release gates.

## Field decision tree
1. Verify physical 100/1000Mbps port negotiation, both ends, first.
2. Compare 5 consecutive NET_PATH_5S windows (steady transfer).
3. Nominal pacer ~ measured: analyze governor feedback and NACK pressure.
4. TX completion time dominating: plan bounded multi-token UDP4 send
   pipeline retaining token, buffers and events until explicit completion;
   support safe cancellation, draining and serial fallback.
5. Control polling dominating: optimize fairness budgets with NACK tests.
6. Source reads dominating: source prefetch and file I/O pipeline.
7. GOP time dominating: throttle UI frame cadence independently.
8. Only then scale through 14/50 varied clients without safety compromises.

No claim of higher physical throughput without measurement.
UEFI specification: https://uefi.org/specs/UEFI/2.10/30_Network_Protocols_UDP_and_MTFTP.html

## Regression evidence
QEMU #220: Windows/Ubuntu/EDK II PASS, QEMU FAIL as described.
The reduced control frequency was rejected. The next stage keeps
measured profiling but does not claim physical acceleration until new
CI 4/4 and real 1000BASE-T verification are available.
