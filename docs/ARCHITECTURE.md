# Architecture · bare-metal fleet imaging

## System boundary

TITAN is an **x64 EDK II UEFI application**, not a Windows/Linux server. EFI Boot Services supply Block I/O, File I/O, Graphics Output, UDP4 Service Binding and network boot. Firmware quality varies; the central service loop is **cooperative**, not preemptively scheduled.

```text
  OFFLINE IMAGE          UEFI CONTROL NODE                   PXE RECEIVER(S)
   RAW / SPARSE       +----------------------+             +----------------------+
   multipart   ------>| bounded source slabs |-- UDP 9000-->| RX reorder + repairs |
                      | paced TX and replay  |<-- feedback--| RAM + disk staging   |
                      | DHCP / TFTP / READY  |-- PXE EFI -->| verified disk choice |
                      +----------------------+             | Block I/O + Flush   |
                                 |                         +----------------------+
                                 +------ NEXT WAVE (late, waiting; no write)
```

### Workflows

1. Capture local physical source to RAW/Sparse image, with segmented files where required.
2. Restore from local image to a specifically selected and authorized physical target.
3. PXE client: choose disk; require explicit destructive authorization; send READY v3; accept per-client transfer grant and exact image length; process DATA/ZERO/EOF; reorder and repair lost sequences; commit and Flush.
4. UEFI server: offer DHCP/TFTP; select source; freeze current ready cohort; send via single-client Unicast or multi-receiver Multicast; serve NACK and receive write progress.

### Transport invariants

- Isolated lab network uses control node `192.168.10.1/24`; multicast group `239.0.0.1`, stream UDP port `9000`; repair and READY control use separate channels.
- **DHCP lease is not authorization.** Client needs an explicit disk `W` confirmation, a matching **READY v3 grant** and exact expected image size before accepting destructive data.
- A late-booting station can appear in `NEXT WAVE` but **cannot join the current immutable data cohort**. True per-client late catch-up is future work.
- `Flush`, receipt, target SHA readback, sender authentication and source SHA are separate properties; none implies all the others.
- FAST skips optional SHA; strict structural, capacity, disk and admission checks remain mandatory.

### RAM and pacing

A sender can stage source data in bounded slabs (up to 8MiB, with an optional second read-ahead slab and allocation fallback), while a larger post-send packet cache retains packets for NACK replay. The receiver reports RAM/backpressure and write progress. **Source File I/O and the current one-packet TX completion path remain synchronous.** A bounded multi-TX pipeline and independent per-client chunk scheduler are planned.

For deeper implementation details, see [NETCLONE_FLEET_V2.md in the engineering branch](https://github.com/danielforface/Titan-EFI-NetClone/blob/engineering/network-reliability-001/docs/NETCLONE_FLEET_V2.md).
