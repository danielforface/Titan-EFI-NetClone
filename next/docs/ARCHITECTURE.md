# P1 architectural contracts and P2 integration boundary

## Core vs adapters

One data-plane core, independent of OS services, with caller-owned memory and explicit buffers. Host acceleration is explicit AVX2 after CPU feature check; UEFI diagnostic is scalar. The latter does not assume that firmware permits SIMD state use. The host reference is intentionally Python orchestration around the native C core, not the final server fast path.

Target production topology (not all implemented):
1. Control plane: authenticated discovery, stable identity, session negotiation, target authorization, manifest provisioning, telemetry and durable status.
2. Capture pipeline: geometry + stable source, read -> exact classify/compress -> independent object digest and publication. Use bounded read/encode/write rings in production.
3. Server data plane: read indexed immutable objects -> systematic stripes -> bounded multicast preparation/pacing; rank feedback -> shared parity or isolated unicast catch-up.
4. Client data plane: packet validation -> bounded stripe windows -> recover -> object validation/decode -> independent write queue -> durable verified progress.
5. Lifecycle: readback, identity staging and transactional commit are distinct from transport completion; retry commit idempotently.

## Implemented binary image v1

All fixed-width integers below are big endian. Header 80 bytes: magic TITANIX1 (8), version (4), sector bytes (4), logical bytes (8), chunk bytes (8), expanded source SHA-256 (32), image UUID (16). Count (8), then count x 96-byte entries: chunk ID (8), part index (4), codec (4), part offset (8), expanded bytes (4), stored bytes (4), expanded SHA-256 (32), stored SHA-256 (32). Trailer: SHA-256 over all preceding manifest bytes (32), TICMIT01 (8). Full-manifest hash is a separate image identity. Index limit 64 MiB; chunk up to 4 MiB; sectors 512 or 4096; default 1 MiB. Exact full span, no gap or overlap. Part index starts at zero and increases monotonically; stored payloads concatenate within each part. Part limit <= 4 GiB minus 1 MiB, permitting each part to fit a FAT32 file. The capture journal and durable publication implementation uses Linux fsync and hard links, **not** yet an actual FAT32 durability implementation.

Codecs: 0 RAW; 1 ZERO (no payload); 2 SPARSE (u32 run count, then ordered u32 byte offset and u32 length plus bytes for each nonzero-sector run; omitted ranges are zero); 3 independent LZ4 block. Select smallest valid encoding, never store more payload than expanded bytes. ZERO has no data packet. Restore writes zeroes too, not merely skipping writes. Nonzero deleted/free/unallocated remnants cannot be omitted in exact mode without changing the original. A future distinct opt-in filesystem-aware mode could omit proven unallocated extents and record its new semantic hash; never label it exact. NTFS/GPT parser and snapshotting are not implemented in P1.

Capture publication: preflight full source hash; header; append payload, flush and sync; journal append with entry digest, flush and sync; interrupted capture validates committed records and payloads, truncates torn unacknowledged tail and orphan part bytes; source unchanged check; reconstruct and hash all; write pending manifest, sync and publish once. This reference deliberately does extra full scans for correctness; production requires measured pipeline/immutable snapshot, not simply reusing its synchronous I/O.

## Implemented data symbol v1

48-byte header, big endian: see tn_pack/tn_unpack in core/titan.c for authoritative layout (magic/version, session, image tag, chunk ID, stripe, symbol ID, k, r, payload length, CRC32). Payload <=1400 B, so IPv4 datagram fits standard Ethernet MTU assuming no extra encapsulation. IPv6/tunnel path MTU must be calibrated. Systematic Cauchy matrix over GF(256), k<=128, r<=127, k+r<=255. A fixed stripe can recover source as soon as k unique valid symbols of any kind are available. CRC rejects accidental transport corruption; SHA-256 verifies stored and expanded object. CRC and truncated image tag are **not authentication**; signed/trusted manifest and authenticated control channel are production prerequisites. No proprietary compatibility or security certification is implied.

The deterministic fleet experiment interleaves four stripes, applies different loss plus burst loss, models rank-deficit reports, bounded shared parity repair and targeted repair, classifies slow outliers, defers unfinished objects, and catches them up by index. A disconnected peer reopens a regular target file and revalidates remembered chunks. Its progress set remains process memory; durable receiver resume across process/power loss is not implemented. Feedback suppression here is scheduler arithmetic, not live feedback datagrams. The UDP labs use real local multicast and unicast sockets but deliberately inject erasure after receipt, and synchronize send/receive for repeatability. They are not production async receive rings, a server load benchmark, or proof of automatic physical disconnect recovery.

## Completion gate

```
AUTHORIZED -> RECEIVING -> FLUSHED -> VERIFIED -> IDENTITY_STAGED -> COMMITTED
```

C gate requires target geometry, explicit authorization, image/target/session binding, valid unique chunk IDs, count coverage, successful flush, full source hash match on readback and successful identity staging before a verified server acknowledgment. Replay of same COMMIT is idempotent; mismatch rejected. The gate consumes caller-observed results; it does not itself persist progress, send authenticated ACKs, rename Windows, or implement OS identity injection. File reference verifies byte-identical completion; production physical readback and identity staging need adapters. If identity fails, the verified disk remains separately reported, not a fake full success.

## Flow control and bounded production architecture

Production should use a nonblocking worker pipeline and shared byte budget covering data + multicast parity + repair. Independently rate-limit control reports (randomized epochs/suppression) and reserve a bounded repair budget. Main cohort progresses on healthy percentiles; isolated peers are serviced from indexed storage with fair weighted queues, and rejoin only after measured probation. No client-induced unbounded server queue. Repeatable failure/timeout with precise stage instead of silent wait. The C governor implements measured epoch policy (goodput, pressure, loss, repair share, service time, calibrated capacity), additive bounded probing and multiplicative fallback; it is unit-tested, not wired to real network pacing. The fleet simulation adjusts parity from observed per-peer loss; catch-up after primary is implemented, concurrent production lanes/rejoin are not.

At production integration, prefer UEFI SNP/MNP or UDP4 adapters chosen by measured firmware compatibility rather than assuming PXE stack speed. On a host evaluate batching and ring APIs (sendmmsg/recvmmsg or equivalent), asynchronous disk I/O, page-aligned buffers, worker CPU affinity and SIMD/hash acceleration based on target hardware. Do not bypass supported NIC/disk firmware interfaces without a proven safe fallback. Metrics: source bytes, committed useful bytes, wire data/parity/repair bytes, per-peer p50/p90/p99 completion, CPU/queue pressure, NIC drops, disk service time, time to recover after disconnect; record full image and fixture hashes.

## P2 field acceptance gates (targets, not P1 results)

- Stable control/discovery and identity/session handshake; manifest authenticity; no unauthorized physical writes.
- Physical UEFI read-only diagnostic on representative firmware, then scratch disks only, 512e/4Kn and geometry rejection.
- Actual async host pipeline plus firmware network/block adapters, bounded memory, retry, durable checkpoints, and fault injection including process restart/power cut.
- Real 1, 4, 14, 28 stations, then 56 if available; record switch topology, negotiated rates, NIC and disk capabilities. Measure sustainable verified goodput, not raw burst speed.
- Compare sequential disk ceiling and single-client max against healthy fleet; seek >=90% of calibrated achievable bottleneck with no integrity tradeoff, rather than promising link rate irrespective of hardware. Report primary and repair separately.
- Complete 28/28 exact verified readback including disconnected station after return; no false completion; identity stage exactly once, retry-safe. If physical failure persists, clearly report failed target instead of declaring success.
- NTFS allocation-aware mode separately specified and compared to exact bit-for-bit mode. Only after all gates: review controlled integration into official repo with user authorization.
