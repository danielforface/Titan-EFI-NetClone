# TITAN integration: mature product shell + NEXT indexed engine

Base: certified legacy PR #1, 2db6f2e2 (CI #357). NEXT PR #8 remains a laboratory/reference, not a replacement launcher.

This integration keeps the six-role main menu, EDK II, GOP renderer, dashboard, PXE/DHCP/TFTP, boot audits, Windows provisioning and legacy RAW/NCLSPRS1 reader/writer. It adds an in-process TITANIX1 source adapter to the existing multipart reader. The same selection, local restore, expanded-image hash and network server can consume a committed bundle directly. There is no intermediate expanded file. The adapter verifies the manifest, index geometry, part lengths, stored and expanded hashes and whole source hash before returning synthetic EOF. Real zero extents use the existing ZERO wire optimization. The network transport is still the legacy wire protocol, not NEXT FEC. Physical performance is not claimed. Local target selection requires exact geometry for indexed images. Legacy policies remain unchanged. New legacy capture still writes NCLSPRS1; future indexed capture and object/FEC transport must be added behind the same product shell with independent qualification. No production deployment until the new HEAD passes all checks.

Image picker and server catalogue enumerate both legacy .img files and committed root TITANIX1 directories. Metadata inspection does not substitute for full payload verification. No menu, visual asset, or workflow from the standalone experimental launcher is substituted.

## Receiver-aware repairs in the original UDP4 stream

The standalone NEXT sender groups requests for one object and chooses a peer or the multicast group. TITAN applies the destination choice to existing cached NCBM repairs. It keeps the current wire format, packet numbering, replay guard, disk and provisioning paths. Legacy NCNK repairs retain their own grouping policy.

For each nonempty service batch, the sender finds the two smallest cumulative expected sequences among fresh reports from the frozen cohort. A sequence between these frontiers has one potential recipient. Direct it to that station only when the request key agrees. Missing, stale, tied or inconsistent reports, an additional queued requester, EOF and retries after a targeted attempt use the original stream route. A busy TX window retains ownership. Firmware submission, completion and disk acknowledgement remain separate.

The receiver remembers the last successful request for each absolute sequence in the 256-bit sliding window. It skips data already retained by ingress or the reorder ring. The oldest gap keeps its adaptive timer. Repeated secondary gaps below an announced head back off within the server recovery interval. An interrupted send creates no new per-sequence history. A record wrapping the RX tank now reserves its full skipped suffix and payload before publication. Incomplete fragment chains never publish a tag.

* `CLIENT_BITMAP_5S` reports cumulative bitmap frames, requested sequence bits, repeats and skip decisions. Skips may count the same sequence on multiple scans.
* `BATCH_ROUTE_RESULT` counts primary routing decisions after backpressure clears. A fallback is a stream choice following a targeted attempt. Blocking retries within a single decision are excluded. Check the terminal TX ledger and receiver flush receipts separately.
* `tests/selective_retry_native.c` compares fixed eligible scans for 1 to 128 modeled peers. In the 28-peer moving-gap case, 512 scans per peer produce 3,670,016 requested sequence bits under the reset-on-advance policy and 104,916 with the rolling timer. Both emit 14,336 bitmap frames in this scenario. These counts do not measure LAN throughput.
* `test_runner.py --no-build --clients 2 --timeout 360 --isolated-repair-fault` needs a fresh 64 MiB RAW fixture. The bridge drops a 32-record burst at one receiver. A passing run must observe a byte-identical unicast of a later missing record at the correct IP and MAC while the second station has advanced. The normal byte comparison, progress, flush, and teardown checks still apply.

A slow station can still cause a protective replay hold. Removing that guard requires a separately validated recovery source for evicted data. No parity packets or alternate launcher are enabled.
