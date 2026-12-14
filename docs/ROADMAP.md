# Roadmap · evidence before ambition

This roadmap is directional. A checked capability is **implemented within the documented test scope**, not production-certified.

### Foundation / available in the engineering branch

- [x] UEFI-native disk capture, offline restore, DHCP/TFTP PXE boot and network restore.
- [x] Disk identity + explicit authorization for destructive writes.
- [x] RAW and multipart Sparse contracts, FAST/VERIFY policy.
- [x] UDP Multicast and one-client Unicast with bounded NACK repair.
- [x] Cooperative PXE admission during streaming; late-client NEXT WAVE visibility.
- [x] READY v3 per-client stream grant and exact-length guard.
- [x] Source staging/read-ahead, RAM pressure feedback and operator cockpit.
- [x] Synthetic QEMU RAW/Sparse/Unicast SHA-256 evidence.

### NEXT independent research track

See [NEXT milestones and evidence](NEXT.md). P1 and P2 are laboratory implementations, not firmware qualification. Legacy branch deliverables remain separate.

### Performance and resilience / not finished

- [ ] Bounded **multi-token TX pipeline** so more than one UDP packet can be outstanding.
- [ ] Independent per-client queues, indexed chunks and **true midstream catch-up**.
- [ ] Benchmark-controlled congestion policy for one to fifty clients.
- [ ] Reproducible fault injection for firmware File I/O and sparse footer anomalies.
- [ ] Suspend/resume and crash/power-loss safety with explicit recovery semantics.

### Hardening and productization

- [ ] Authenticated server/session manifest and cryptographic content identity.
- [ ] Independent target readback verification and signed release provenance.
- [ ] Physical qualification across NICs, UEFI firmwares and storage types.
- [ ] 15-station deployment trial followed by larger fleet load tests.
- [ ] Release/versioning policy, software distribution terms and support obligations.
