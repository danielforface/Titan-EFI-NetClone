# NetClone 2.0 — Fleet deployment architecture and release contract

> Engineering target: safe, operator-driven cloning to **50+ UEFI clients**.
> This is a staged production contract. It does not claim 50-physical-host
> certification or reboot-after-verified-restore today.

## Target workflow

**Server:** boot the NetClone EFI in SERVER role → select source image on an
accessible filesystem → start the isolated LAN services automatically
(DHCP/ProxyDHCP, PXE TFTP, discovery/catalog, READY, control/repair, multicast)
→ review available receivers → select the intended cohort → authorize a
transfer → monitor each station's bytes committed, buffer pressure, loss,
recovery and final integrity attestations.

**Client:** PXE boot the NetClone EFI → choose CLIENT/RESTORE → discover the
server and browse its image catalog (name, exact byte count, disk sector size,
disk layout, cryptographic hash, image version) → choose target physical disk
by model/identity/capacity → show destructive warning → receive only the
selected session → write/flush → verify the resulting disk image → report
completion to the server → **automatically restart only after verified
SUCCESS**, never on timeout, crash or unverified EOF.

For a 50+ station fleet, the server must not be able to mistake receiving the
last UDP packet for a successful fleet deployment. Each selected station has
an independent outcome; a missing/stale station remains INCOMPLETE.

## Actual repository status

| Capability | State | Evidence / qualifier |
|---|---|---|
| Native UEFI PXE DHCP/TFTP and multicast server | Implemented | NetCloneApp.c |
| UEFI 2-client byte-exact restore | Certified for 8 MiB | GitHub Actions #81 |
| Receiver readiness control (NCRD/UDP9002) | Implemented | READY cohort gate |
| Receiver-adaptive pacing and NCFB/UDP9001 | Implemented; CI qualification in progress | NetCloneGovernor.h + firmware |
| Per-receiver duplicate NACK suppression | Implemented; CI qualification in progress | 250 ms server cooldown |
| Receiver selective NACK / reorder grace | Implemented; QEMU qualified | 10 ms grace; 200 ms burst cooldown |
| Fleet progress dashboard (1% resolution) | Implemented; CI qualification in progress | Per-IP receiver write bytes; 8 rows/page, rotates 5s, up to 128 clients |
| 128 receiver slots, 64 TFTP session slots | Implemented; physical scalability unproven | Static server resources; firmware limits vary |
| 64 / 128 receiver synthetic loss fanout | Automated test | tests/test_fanout.py |
| 128 receiver native C governor correctness | Automated test | tests/governor_native.c |
| Client-selectable server image catalog | **NOT IMPLEMENTED** | Requires versioned discover/catalog handshake |
| Session ID, replay protection and authentication | **NOT IMPLEMENTED** | Current control relies on subnet/cohort IP checks |
| Server-announced exact expanded-image byte count | Implemented; CI qualification pending | Three header-only marker repeats before data; premature EOF and short disk commits fail closed |
| Expanded-image SHA-256 source preflight and re-hash during send | **IMPLEMENTED (pending CI)** | Hashes expanded RAW or Sparse disk bytes; rejects source changes before EOF; digest is not yet sent or trusted by clients |
| End-to-end image digest + commit ACK | **NOT IMPLEMENTED** | Preflight hashing does not replace authenticated manifest, target disk read-back, or completion acknowledgement |
| Resume after loss of power/disconnect | **NOT IMPLEMENTED** | Requires durable sparse progress ledger and identity |
| Auto reboot after verified image | **DISABLED** | MUST NOT reboot on EOF alone |
| 50+ physical NIC/disk hardware certification | **NOT DONE** | Requires isolated LAN and disposable target disks |

## Current v1.1 control plane (not a final v2 wire protocol)

- Multicast data: UDP 9000; each packet = big-endian u64 sequence,
  big-endian u32 payload bytes, then a maximum 1460-byte payload.
- Before data sequence zero, the sender repeats three times a 12-byte
  length marker: **BE u64 expanded image bytes + BE u32 0xFFFFFFFD**.
  The client rejects absent/invalid/conflicting announced lengths,
  undersized target disks, premature EOF and disk writes with byte counts
  different from the announced expanded length. This is a *length guard*,
  not an authenticated manifest or a content hash. An adversarial sender
  could still announce a wrong length or transmit wrong content of that length.
- Receiver registration: UDP 9002, `NCRD` + BE u32 version=1 (8 bytes);
  15 s freshness; explicit cohort quorum before send.
- NACK repair: UDP 9001, `NCNK` + X64 ABI padding + BE u64 sequence
  (16 bytes); unicast retransmit to the requesting client on UDP 9000.
- Receiver pressure report v1: UDP 9001, `NCFB` + BE u32 version=1 +
  BE u64 next-in-order sequence + BE u32 RAM pressure percentage +
  BE u32 cumulative NACK attempts (24 bytes).
- Receiver progress report v2 (backward-compatible receiver): same first
  24 bytes with version=2, followed by BE u64 **disk bytes committed** and
  BE u32 flags (bit 0: successful final FlushBlocks), total 36 bytes.
  The server validates the frozen receiver cohort, monotonic progress,
  image byte limits and allowed flags before displaying any percentage.
  Old v1 reports still control pacing; they cannot establish write progress.
- Recipient cohort is frozen at send authorization; replies from unknown
  addresses are ignored. IP matching is **not authentication**.
- Bounded table: 128 clients. Multicast pacing begins at a conservative
  setting. Feedback controls AIMD-like rate changes based on the worst
  live receiver, with no acceleration without the full cohort reporting.
- Receiver NACK generation tolerates brief reordering and requests only
  missing sequence numbers in its bounded reorder window.
- The legacy EFI application sends and interprets EOF as end of stream.
  The length guard and a successful disk flush prevent short-image success,
  but an authenticated SHA-256 manifest, physical disk read-back and per-client
  completion ACK are still prerequisites for verified success or reboot.

The implementation borrows the **limiting-receiver principle** from
IETF RFC 4654, but does **not** claim RFC 4654 compatibility or transport
fairness. `NetCloneGovernor.h` is a simpler application-specific governor.
NACK aggregation and duplicate suppression are aligned with scalability
concerns documented in IETF RFC 3208, without implementing PGM.

## Fleet progress display

The server's native UEFI text console renders individual IP addresses,
a 16-cell visual bar, exact whole percentage, write rate in KiB/s, and
WAITING / WRITING / STALE / FLUSHED* state for every selected receiver.
For consoles without 50 visible text rows, the view pages through up to
128 clients automatically, eight stations per page, every five seconds.
Incoming telemetry uses one-percent display resolution and can trigger
a refresh as soon as its integer percentage changes (subject to a
180 ms console-render safety throttle); feedback normally arrives once
per second, so some intermediate percentages may be skipped in fast
transfers. No rate or progress is inferred from the transmitter alone.

The denominator is the exact expanded image byte size: the sparse image
header's `DiskBytes`, or the sum of raw multipart sizes measured before
transmission. `100% WRITING` is not verified; `100% FLUSHED*` confirms only
a receiver-reported successful disk flush. **No automatic reboot or
cryptographic integrity certification follows from this display.**
Production requires session-bound hash-verified completion ACKs.

## Required v2 protocol

**Versioned session:** generate an unpredictable session nonce and stable
image fingerprint. Every START, DATA, NACK, FEEDBACK, FIN, RECEIVER_DONE
and ABORT must be scoped to the same session. Reject stale/out-of-session
packets. Authenticate or bind peers securely before permitting destructive
work or accepting completion claims.

**Image manifest:** image ID, raw/sparse encoding, exact expanded byte
length, block size, sha256 over expanded target bytes, per-file/part hash,
firmware protocol revision and disk layout requirements. Catalog entries
must be immutable once a transfer is authorized. The client confirms the
manifest *before* choosing its target disk.

**Flow control:** preserve per-receiver progress, pressure, disk flush rate,
last heartbeat, loss and duplicate repair counts. A limiting receiver caps
the single multicast rate. A straggler that cannot sustainably keep up may
move to a *separate repair cohort*, but must not be marked completed without
its own image verification. Prefer adaptive windows and aggregated SACK/NAK
ranges over one UDP datagram per lost sequence. Rate-limit all repairs and
bound retransmission cache residency; missing data beyond cache is an
explicit recoverable error, not silent corruption.

**Durable completion:** after receiving the expected bytes, finish
outstanding BlockIo2 requests, check `FlushBlocks`/NVMe flush status, and
compute SHA-256 from the **physical target disk** (or a formally equivalent,
validated write/read-back mechanism). The client sends a session-bound
completion ACK with image hash, disk identity and bytes committed. Only after
the server acknowledges this verified completion may the client invoke
UEFI `ResetSystem(EfiResetCold, ...)`. On failure, remain in an
error/diagnostic state; NEVER silently reboot or report SUCCESS.

**Network bring-up:** avoid DHCP conflicts. The integrated DHCP/PXE stack
is intended for a dedicated isolated LAN/VLAN, not an ordinary corporate
subnet with existing DHCP. Provide role configuration in firmware so the
server enters its services automatically and PXE clients boot the restore
menu. Support switch IGMP snooping, link speed diversity and large groups.

## Certification gates

1. **Fast per-commit:** native C governor tests, 64/128 simulated clients,
   Python protocol, NACK duplicate/timeouts and hostile/malformed inputs.
2. **UEFI CI:** build real X64 EFI on pinned EDK II, boot OVMF server and
   two receivers, prove explicit cohort refusal and exact source/destination
   SHA-256 for both 8 MiB disks.
3. **Fault injection:** drop/reorder/duplicate 1–20% of packets, lose last
   EOF, delayed feedback, missing receiver, NIC reset, cache eviction,
   slow physical disk and partial flush; require recovery or fail-closed.
4. **Fleet simulation:** 64/128 protocol clients with heterogeneous receive
   rates, independent loss and disk delays; measure packet amplification,
   fairness, peak memory, worst-client rate, repair bytes and completion.
5. **Full workflow:** real PXE boot, image catalog choice, disk identity
   preflight, byte-accurate target read-back, per-station commit ACK and
   reboot only upon verified acceptance.
6. **Hardware:** isolated gigabit switch/VLAN, 50+ disposable-target
   machines and at least two distinct NIC + storage families; include
   port link flaps and power loss. Capture objective measurements.

**Release policy:** retain the existing Draft PR; do not merge to main or
advertise 50-station production readiness while any required gate is open.

## Incremental integrity preparation (source-only, no reboot authorization)

The sender computes SHA-256 over the **expanded** source image before starting
multicast, including synthesized zero extents in sparse images. It rereads
the image for transmission, independently hashes the actual payloads sent,
and refuses to emit EOF if the source changed between those passes. The
new portable `NetCloneImageManifest.h` defines an 80-byte versioned, big-endian
manifest candidate containing encoding, sector size, expanded bytes, transfer
session ID, SHA-256 and source revision; its codec and SHA vectors have native
unit tests. **This candidate is not yet on the wire.** No receiver currently
trusts or verifies that digest, no peer is authenticated, and automatic reboot
remains disabled. Deploy only on isolated, disposable-target test networks.

## Physical lab field finding: 2026-11-10 (not a release certification)

A physical PXE client displayed `FastNvmeInitFromPciIo ... Identify controller failed: Time out`
followed by `RX_DIAG ... completed=0 framed=0`. These are **separate failure
surfaces**: no UDP multicast RX has been demonstrated, and the experimental
NVMe PCI/MMIO path attempted a controller reset on a firmware-owned device.
The direct NVMe path is now disabled by `NetCloneHardwarePolicy.h`, with
`STORAGE_POLICY=UEFI_BLOCK_IO` emitted on each client. Disk access remains
through standard UEFI BlockIo/BlockIo2; this does not certify a hardware restore.

Client diagnostics now include its effective UDP4 IPv4 address and READY
transmit success/failure counters. A DHCP lease or PXE TFTP transfer is **not**
equivalent to a receiver READY registration. On the server, confirm
`READY_ACTIVE=1 REQUIRED=1` with the R command before S in a single-client
disposable-disk test; a failure to receive any UDP frames requires isolation
of UDP/9002 and multicast/9000 before attempting additional disks.
Do not deploy to valuable disks or enable auto-reboot until the manifest,
read-back digest, authenticated ACK and physical fault gates are complete.

## Physical-lab rescue: storage and source-image safety (phase pending CI)

The local restore selects the image filesystem and filename **before** offering
any destructive disk choice. Physical disks which contain the image volume or
EFI boot volume are not listed as target candidates, with an independent
check before writes. The inventory shows byte capacity, logical sectors,
MediaId, read-only/medium status, the physical device path (including NVMe EUI
when firmware reports it), ATA model/serial if DiskInfo supports IDENTIFY,
and per-mounted-volume used/free values if a readable filesystem is available.
Raw physical disk filesystem usage is NOT inferred when unavailable.

Legacy RAW multipart restore now precomputes source sizes, validates target
capacity and sector alignment, distinguishes next-part I/O errors from EOF,
requires byte-exact count, and checks FlushBlocks. Sparse restore enforces
expanded disk capacity, record integrity, final EOF marker, no trailing bytes,
exact reconstructed/written length, and successful FlushBlocks. Backup output
requires complete source length and a successful final file Flush. Old
incomplete RAW files without a trusted manifest cannot be proven to represent
an entire original disk; do not reuse suspected 64MiB images as verified clones.

## Physical server UX: persistent last action and source preflight

The dashboard no longer clears the screen every 2 seconds. It carries a
persistent LAST ACTION line for R/N/S events, including denied quorum, send
acceptance, source preflight failure or send outcome. Press D to disable the
dashboard and retain raw console events, and D again to re-enable it. The
server now reads the logical image size at service startup, so "expanded
image 0 MiB" no longer appears for a valid 256-GB image prior to START.

Large sparse images require SHA-256 of every expanded logical byte; this can
take a long time even when the stored .img is small. The server reports
PREFLIGHT SHA256 progress before packet 0. This progress is NOT receiver
transmission. SHA-256 handles complete blocks directly for improved throughput.

## Offline restore: source hash before authorization, physical read-back afterward

A local restore now computes SHA-256 over the *entire expanded image* before
showing any destructive disk selection. Sparse source validation checks record
completeness, expected expanded bytes and EOF; RAW multipart is preflighted
against its complete available size. For legacy RAW images with no trusted
original-disk manifest, this release fails closed if file length is not exactly
the target physical disk capacity: it will not silently report success after
restoring only 64 MiB into a 256-GB target.

After writes and successful FlushBlocks, the app reopens the target through
UEFI BlockIo, hashes the exact target bytes and compares with the source
digest. It only prints RESTORE VERIFIED COMPLETE on hash equality. This
provides an actual local read-back integrity check; it does not provide
authenticated network sessions, signed manifests or client ACKs yet. This
adds substantial read-only time for hundreds of GB. The image source still
must be captured from a stable, offline disk; preflight does not provide an
atomic snapshot if the source filesystem is being modified by another device.

## Explicit shared verification selection (modes 1-4)

At mode selection each role prompts for 1 FAST (no SHA/readback) or 2 VERIFY.
FAST never disables structural image validation, disk-source/boot isolation,
sector sizing, bounds checks, READY cohort, exact transfer length, write
errors or final disk flush. It does not assert integrity beyond successful
copy/flush. Offline VERIFY preflights expanded SHA and reads back target.
Multicast SERVER VERIFY checks expanded SHA in preflight and while sending;
SERVER FAST skips both. Client verification is selected independently.
The active policy is displayed in the server dashboard.

## Operator-facing media identification (all selectors)

The physical disk picker is shared across image capture, offline restore,
and PXE receiver restore. It prints NVMe model/serial via read-only firmware
NVMe PassThru Identify Controller when supported, AHCI/IDE model/serial via
firmware DiskInfo, and SCSI/USB vendor/product via Inquiry. The existing
firmware BlockIo owns NVMe: no PCI reset or direct MMIO access. UUID/EUI,
logical sector, capacity and firmware MediaId remain visible when no model
is exposed, with raw device-path as **fallback**, not primary label.

The filesystem-volume selector (backup destination, local image source and
server image source) now displays volume label, total/used/free filesystem
bytes, read-only status, and backing physical disk identity when firmware
reports sufficient information. Used/free refers ONLY to mounted volumes;
unsupported/encrypted filesystems cannot be reliably measured in UEFI.
No identity, capacity or serial is ever fabricated.

### Backup (mode 1) verification selection

FAST performs normal snapshot imaging and a mandatory final file flush but
skips cryptographic validation. VERIFY reopens the completed multipart image,
hashes its expanded contents and reads the source disk back through firmware
BlockIo, comparing digests. This is an optional, potentially lengthy
source-to-image check. It does not guarantee an atomic snapshot if the source
changes during capture. Removable media are now visible in source disk
selection, while known boot/image-containing media are protected from
destructive target selection.

The QEMU two-client regression exercises mixed policies: client 1 VERIFY
with receiver read-back and client 2 FAST, with server source SHA VERIFY.

## Fleet v2 zero-run multicast acceleration (pending integrated certification)

Only a client running the exact new NetClone UEFI receives a READY v2
admission. DHCP leases from Windows or old PXE sessions never qualify.
The server advertises expanded image size and streams normal DATA as before,
but encodes each 1MiB **sparse ZERO extent** as a single header-only packet:
BE64 sequenced packet ID + BE32 0xFFFFFFFC. This is retried from the
existing NACK cache with the same sequence number. Residual zero bytes below
1MiB stay legacy DATA. Clients reconstruct zero blocks locally, preserving
byte-exact target length and WRITE/FLUSH checks, and SHA256 when opted in.
Sender disk-logical bytes and network-wire bytes are separate counters.
Old clients must not be admitted because ignoring new markers would corrupt
stream alignment; READY v2 is the compatibility fence. This optimization
reduces bandwidth for zero-heavy images, not the physical disk write volume.

### v2 receiver durability and repair (2026-11-10)

The v2 client recognizes only the explicit 1MiB ZERO marker and reconstructs
zero-filled blocks with firmware BlockIo writes. All zero-extent markers are
sequenced, replayable, bounds checked against expected expanded-image length
and included in SHA256 only when VERIFY was selected. Unrecognized markers
remain ignored, and mismatched lengths still abort without success.

The firmware BlockIo2 async pipeline is explicitly disabled pending a full
per-packet backpressure/resumption state machine. A packet slot is no longer
invalidated until it has been fully consumed. The receiver now issues a
bounded 2s-period tail NACK if a started stream becomes idle for >1.5s,
including the case where no subsequent sequence exists to prove a gap.
A 120s hard stall limit remains; no automatic reboot or false completion.

## RAW and v2 SPARSE QEMU qualification

A single CI job runs two 8MiB two-client QEMU restores: unchanged RAW plus
SPARSE v1 with a 4MiB ZERO record and DATA before/after. The sparse test
requires direct firmware logs showing a v2 ZERO packet actually processed
by the server and each receiver, an exact announced length, and independent
Python disk SHA256 equality. Reports/logs retained separately. This remains
a small emulated test, not proof of 500GB physical disk throughput.

## Adaptive multicast pacing – receiver-gated acceleration

The original 4000us/4-packet startup permitted ~12 Mb/s before protocol
and firmware overhead. Start is now 1000us/4 packets (~47 Mb/s nominal).
The governor can gradually reduce spacing to a 250us floor, with 4–16
packet bursts. The mathematical best-case envelope at 16x1460B/250us is
~750 Mb/s *not* measured physical throughput. Increased burst rate now
requires fresh feedback from **all** frozen READY receivers: absence of
NACKs alone cannot justify ramping. Congestion, late feedback, NACKs and
slow writes cause backoff; 15-client hardware throughput remains unproven.
READY v2 protocol tests check explicit admission and wire-frame version.

## PXE-only DHCP answering on isolated LAN

The built-in DHCP and ProxyDHCP now reject ordinary Windows DHCP
DISCOVER/REQUEST packets unless the options identify a PXE boot client via
PXEClient vendor-class (option 60) or UEFI x64 architecture option 93
(values 7/9). Legacy BIOS architecture is denied because the EFI loader is
x64. An unusual firmware that sends neither option cannot use NetClone's
DHCP server until diagnosed; this is safer than replying to all Windows PCs.
TFTP remains best effort for explicit requests. The multicast transfer
itself *still* freezes a strict v2 READY cohort; a lease alone does not
entitle a workstation to receive, throttle or request repair packets.

Note: multicast is physically delivered by Ethernet networking to subscribed
interfaces; application-level admission does not imply wire-level secrecy.
Isolate the lab VLAN and do not treat the v2 READY token as authentication.

## QEMU mandatory mid-stream physical writes

The CI dual-receiver RAW+SPARSE data test now uses disposable 24MiB disk
images, larger than the 16MiB receiver buffer. Each recipient must record
firmware-confirmed disk writes before EOF, not just a final FlushBlocks.
The complete source and both physical destinations must still match SHA256,
with 100% FLUSHED acknowledgements for both receivers. This test exercises
reordering plus synchronous BlockIo writes while multicast is in flight.
It remains a bounded emulation test; the real 88MiB hardware stall still
requires a single-target physical regression before fleet deployment.

## UDP4 TX firmware watchdog (Nov 10)

The multicast sender's previous polling loop could wait indefinitely
for a token completion. Each packet now has a 3-second firmware TX deadline,
and retries up to three times with **the same** sequence number. The
receiver's ordered-replay logic ignores duplicate frames. Before reusing
stack-allocated packet data, Cancel is issued and the completion token is
drained. A broken UEFI that fails to retire tokens after Cancel and
Configure(NULL) triggers a visible fail-stopped diagnostic rather than a
use-after-free. Client feedback/control TX also drains its token before
closing the completion event. These guard against a plausible source of
the physical 88MiB hang, without claiming the cause has been proven.

## Experimental firmware BlockIo2 pipelining (operator opt-in)

The multicast receiver preserves its existing READY/UDP/PXE protocol. For
mode 3 an additional explicit choice selects (1) baseline synchronous
BlockIo or (2) BlockIo2 single-flight buffered pipeline. BlockIo2 is used
ONLY when the firmware installs it for the selected physical disk;
otherwise the client reports a synchronous fallback. Direct PCI/MMIO NVMe
remains completely disabled. There is never more than one outstanding disk
DMA write: its buffer is immutable until completion. Two other aligned
buffers permit RX staging to continue during that disk I/O. When a second
buffer is full, the receiver polls network and waits for disk completion
before consuming the next in-order packet. Reorder slots are never dropped
on backpressure. All RAW and ZERO v2 paths share the same buffer flush
state machine. Scheduled bytes and committed bytes are separate ledgers,
and an exact final match plus disk FlushBlocks are required for success.

UEFI BlockIo2 offers no portable cancellation token. If a firmware write
never signals its event for 30s, the application fails stopped and retains
all DMA-owned memory rather than freeing/reusing it (manual power cycle).
This is **not** production certified on physical hardware; test on one
explicitly disposable target and compare against a synchronous baseline.

### Experimental BlockIo2 qualification (not hardware-certified)

The experimental receiver option 2 selects firmware BlockIo2 with one
immutable outstanding write and two remaining buffers for receiving/staging.
If the firmware has no BlockIo2 it must explicitly report a sync fallback.
The QEMU SPARSE test opts client1 into BlockIo2 and checks the actual runtime
status; if ACTIVE, it requires write-submission and write-completion evidence.
An OVMF fallback does **not** certify the asynchronous path. The native
mock tests immutable ownership, and an expendable physical SSD is still
needed to measure throughput and guard against firmware-specific defects.

## BlockIo2 stop/cleanup ordering and large-image read-back

The receiver must await any outstanding BlockIo2 DMA write **before**
closing the network timer or releasing the RX Tank, because the wait loop
continues to poll UDP4. A firmware completion error cannot be relabeled as
success, and a firmware token which never completes forces fail-stop rather
than freeing a DMA-owned page. The final BlockIo Flush and exact committed
length gates remain mandatory in FAST and VERIFY.

As soon as a successful FlushBlocks confirms durable bytes, the receiver
sends three spaced copies of its **FLUSHED, not VERIFIED** progress receipt,
even if VERIFY mode will subsequently read back hundreds of gigabytes for
SHA256. Otherwise the server can expire its EOF repair window while the disk
is being scanned for crypto. The server must never represent FLUSHED as
cryptographic verification or sender authentication.

### Receiver stream-epoch hardening — delayed calibration/Seq0 replay (11 Nov 2026)

The calibration and real data streams share the same sequence namespace.
Late calibration frames may arrive after real disk writes, and real sequence
zero may be retransmitted. Prior to this hardening, calibration packets could
advance the real reorder cursor, and a duplicate real Seq0 could reset all
write/sequence ledgers and start overwriting the disk. The receiver now
rejects calibration once real traffic has begun, allows the calibration ->
real transition only before the first real packet, and refuses any reset if
bytes are scheduled/committed or BlockIo2 is active. Missing exact expanded
length fails before writing. No change to the Multicast/READY wire protocol.
Native phase predicates and source-control tests cover the boundaries; the
real end-to-end QEMU gate remains mandatory for the exact new HEAD.

## Cooperative continuous PXE admission (stage 1, 2026-11-12)

The UEFI service loop now runs from both the idle server cycle and the
active multicast sender / source SHA256 preflight. DHCP, ProxyDHCP, TFTP
and READY each retain their existing independent UDP sockets and per-TFTP
ACK/retry state. Each cooperative quantum runs at most every 5ms while
streaming, using monotonic milliseconds. Existing active receivers remain
in a frozen, immutable multicast cohort. New PXE clients can boot and
register READY while an image is transmitting, but enter a separate
NEXT WAVE waiting list: they do not acquire NACK or completion authority
for the active session. Readiness heartbeats from current cohort members
are not added to the waiting list. A new station may be ready for the
next image transmission without halting ongoing receivers.

This is NOT arbitrary midstream join or independent per-client random-access
chunk delivery yet. That requires session-bound authorization, chunk-indexed
source reads and durable per-client progress maps; current staged admission
is deliberately fail-closed rather than risk partial disk restoration.

## Adaptive single-client transport (2026-11-12)

A frozen cohort of exactly one READY client receives all DATA, ZERO extents,
length declarations, EOF and repeated EOF as UDP **unicast** packets to that
receiver. Multi-client cohorts continue to use multicast. The client binds
port 9000 and accepts unicast while also being a multicast group member.
The physical single-client case can thus avoid IGMP/switch multicast loss;
real speed must be measured, not inferred from this code. The TX cache now
attempts 65536 packets (~94MiB) then 32768/16384/8192 under EFI RAM
allocation pressure, logs real allocation and preserves same-sequence NACK
replay. PXE services also advance during UDP TX completion polling.

## Buffer-aware receiver feedback and honest NACK accounting

The receiver now publishes flow feedback every 200ms instead of 1s
(~250 lightweight UDP messages/s for a 50-client fleet). Buffer occupancy
is the maximum of the network RX Tank, disk staging buffer, reorder window
and outstanding BlockIo2 write state, so the sender can throttle before
memory pressure becomes catastrophic. NACK_TX counts now increment only
when the firmware confirms a control message was transmitted; failed
NACK sends are counted separately as NACK_TX_FAILURE, avoiding conflation
of requested repairs with actually dispatched packets. The total number
of NACKs received at the server is separately measured; neither metric by
itself establishes physical Ethernet frame loss.

## Version-3 explicit cohort admission safety gate

A v3 client can boot PXE and send READY during an existing transfer, but
cannot write multicast data unless its address was individually granted
admission to the frozen cohort. Before the image-length declarations, the
server sends four short unicast grant frames containing the selected
expanded image byte count to each authorized receiver. Firmware requires
both the grant and matching advertised length before accepting any DATA,
ZERO or EOF. Other datagrams are ignored (with a single visible WAITING
message), while the client continues to send READY for the next wave.
This prevents partial restore caused by joining multicast midstream.
GRANT is not cryptographically authenticated and does not constitute
random-access late-join, source hashing or a final success certificate.
The QEMU single-receiver run now uses a freshly regenerated RAW image,
separately proving unicast independent of the prior SPARSE run.

## 2026-11-12 Unified progress-aware network governor

Root-cause candidate for the physical 169k-NACK / <3MiB/s transfer:
three separate sender loops applied an additional raw-NACK backoff on
every 256 new packets, independently of the receiver-feedback governor.
Sustained retry traffic drove bursts toward four and fixed pacing toward
20ms regardless of useful forward progress, yielding a feedback collapse.
All three RAW/SPARSE send paths now use a single AIMD governor, paced at
250ms monotonic tune intervals. Loss is measured against the receiver's
real expected-sequence progress (unique forward packets), not NACK count
alone. Steady, modest loss with low buffer pressure holds rather than
exponentially reducing send speed. Severe loss with stalled progress,
queue occupancy >=80%, missing receiver reports, and firmware errors still
trigger bounded backoff. Burst 4..16 also follows the SAME receiver signal
with >=500ms ramp intervals; no speedup until every frozen receiver has
fresh feedback. Native tests simulate sustained 4% loss and assert the
transport does not crawl, alongside blocked disk / 90% RAM and multi-peer
backpressure cases. This is a plausible direct performance fix, not a
physical benchmark or proof of recovery from the 88MiB stall.

## 2026-11-12 physical 5-second networking/SSD diagnostics

One NET_PERF_5S line is recorded each 5s during an actual sender stream. dataKiBs is the rate of new data payload, not full Ethernet throughput or retransmissions; logicalKiBs includes sparse ZERO extents skipped on the wire. Fields separately expose NACK requests/s, successful repairs/s, cache misses/s, NACKs per 1000 new packets (duplicates included), client reports/stale stations, peak receiver RAM use, governor loss-permille, selected burst/delay, and minimum committed disk KiB/s among reporting receivers. Logging is passive and does not trigger transmission or disk I/O. These values make the field 512GB slowdown diagnosable instead of guessing.

## Late PXE READY cockpit visibility (2026-11-12)

While sending, the cockpit previously hid new stations because its fleet
selection rendered only the frozen authorized cohort, and its READY clock
was stale while the sender owned the loop. The cooperative PXE pump now
updates the dashboard monotonic clock and READY expiry; the fleet view
appends recent READY stations not in the cohort with distinct WAITING
status, independent NEXT WAVE count, and no inherited disk progress.
Stations are not inserted into the active data cohort: their explicit
next-wave grant is still required before they can write an image.

## Debounced one-press G and hardware disk path (2026-11-12)

The first deliberate G must now open the requested role screen without a
second press; server and client use the same presentation transition with
350ms repeat-key debounce. PXE still starts safely in the text console,
without automatic GOP enumeration. A failed GOP call leaves text visible.
All disk menus print full UEFI hardware paths even when manufacturer,
model and serial are available. Identified GUI disk rows additionally show
a short path suffix alongside model/serial/capacity; the full path is
available via console. Unknown-identity targets retain blocked graphic W.

## Client transfer visibility beyond percentage

The PXE restore view now shows datagrams received, first missing/ordered
sequence, receiver RAM pressure, successfully transmitted NACK requests,
NACK transmit failures, zero-run extents, committed disk MiB and a
one-second sample of committed disk KiB/s. Live figures refresh from the
same 200ms feedback window used by the server; graphics repaint remains
rate-limited. This is committed bytes rather than simply scheduled DMA
writes. ZeroRuns counts 1MiB ZERO extents (not direct received packets).
Successful final Flush and optional SHA verification retain their own
independent completion checks and are never inferred from the dashboard.

## 2026-11-12 cooperative RAM source read-ahead

The sender already had a 1MiB staging buffer and a ~128MiB *post-send*
NACK replay cache; the latter is NOT source read-ahead. The new RAW
sender chooses 8MiB/4MiB/1MiB staging according to available EFI pages,
then optionally allocates an equally sized second slab. While it sends
packets from A it reads up to 256KiB into B every 128 packets, services
PXE in each source-read step, and swaps slabs without copying data. If a
second slab is unavailable, the original single-buffer source path remains.
Sparse DATA reads use the larger chosen staging slab as well, preserving
ZERO compression. Source-read calls and maximum observed firmware read
latency are exposed as sourceReads/sourceWorstUs in NET_PERF_5S.
EFI_FILE_PROTOCOL.Read is synchronous: this cooperatively interleaves
reads and sends, NOT concurrent DMA/FileIo2. A slow individual firmware
Read can still block, and on-wire TX completion still limits throughput.
Only QEMU end-to-end SHA and physical benchmarks determine benefit.

## Late PXE READY visible also in text cockpit

During active transfer, the old CLI dashboard displayed only the frozen
cohort even if later clients sent READY v3. CLI now appends live recent
READY stations outside the cohort and displays WAITING with no stale disk
progress. No late station is added to current image stream without a
separate session authorization.

## Strict FAST/VERIFY sparse footer and bounded UEFI read recovery (2026-11-12)

The initial CI #195 Sparse QEMU preflight encountered a malformed source EOF
before sending any data. The same job passed on retry with byte-exact SHA and
disk flush. The intermittent underlying firmware/FAT read behavior is not
fully understood. Both VERIFY preflight and FAST transport now enforce the
same strict EOF contract: record kind=2, record length=0, and logical image
bytes processed exactly equal the declared image length. The multipart reader
maintains a logical byte ledger, reset on rewind. If a single read of a footer
fails, only the unsplit source with confirmed UEFI file position may perform
exactly two independent read-only rereads at that same offset. Both must match
the valid footer; otherwise the session fails without emitting a final EOF.
No multipart data can be skipped or repaired by an arbitrary seek.

## 2026-11-13 physical BCD error + server No mapping incident

After a lab restore of an approximately 488386MiB Windows image the server
showed S finished status=No mapping, ~111998MiB wire, ~69360MiB zero-elided,
576828 NACKs, 4907 repair cache misses and one receiver at 50% STALE.
This does NOT attest full fleet completion. The receiver can print local
completion after exact-byte count and local disk Flush, but it merely sends
three UDP completion messages: it has no server-confirmed ACK protocol.
Windows Boot Manager subsequently displayed \\BCD 0xc0000034. Before any
BCD/GreenGuard repair or image repeat, inspect source vs. destination GPT,
ESP, BCD and target-disk readback *non-destructively*; the photos alone do
not establish whether the image was bad or the PXE transfer corrupted it.

Forensics change: aborts now print STREAM_ABORT_FORENSICS with EFI status,
sequence, logical source bytes, declared bytes, useful wire bytes, elided
zeros, NACK/cache misses and live UDP4 IP/mask query. GUI renders TX FAILED
rather than STANDBY, and an interrupted cohort station is UNCONFIRMED
rather than merely STALE. The client prints LOCAL_FLUSH_ONLY and explains
that local completion is not a server ACK or a Windows bootability check.
No destructive writes or network state machine changes are made by these
UI/diagnostic fixes. A session-specific completion ACK remains future work.
