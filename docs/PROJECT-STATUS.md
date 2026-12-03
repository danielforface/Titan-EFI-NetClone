# Project status · 3 December 2026

**Public visibility confirmed on 3 December 2026.** Existing source-available licensing remains unchanged. The independent [NEXT research track](NEXT.md) is a file-only prototype and does not replace the engineering EFI. The table below is a historical qualified snapshot, not the current CI head.

> [!WARNING]
> **Engineering preview, not production-qualified.** The default `main` branch is an older/bootstrap implementation. Advanced work lives in [Draft PR #1](https://github.com/danielforface/Titan-EFI-NetClone/pull/1) on `engineering/network-reliability-001`.

## Current engineering evidence

[CI #357](https://github.com/danielforface/Titan-EFI-NetClone/actions/runs/47101436850),
commit `2db6f2e2a87e4d3683e9c49c4fe571d03354686b`, has **6/6 jobs passed**:
Ubuntu and Windows transport checks, EDK II x64 build, two-client byte-exact
QEMU restore, silent suffix + lost EOF recovery, and real UEFI capture to a
smaller FAT32 target under QEMU. Failure-only PCAP upload steps were skipped,
as expected for a successful run. The new export cap was separately unit
tested. This evidence applies to the legacy engineering branch, **not** NEXT
or physical hardware.

## Historical evidence

| Item | Verified snapshot |
|:---|:---|
| Engineering HEAD | `1da71efb637ded95d14d46c80e227f6311758771` |
| CI | [Run #196](https://github.com/danielforface/Titan-EFI-NetClone/actions/runs/43229450054): 4/4 passed |
| Checks | Windows, Ubuntu, EDK II x64, QEMU/OVMF RAW and Sparse two-receiver restore + one-client Unicast |
| Integrity | Synthetic (~24 MiB) target-disk SHA-256 matched; Flush acknowledged |
| Scope | **Lab only**; no unattended production claims, no field certification for 14–50 stations |
| Publication | Repository is public; no new software license is implied |

An intermittent QEMU Sparse source-footer preflight failure was seen in an earlier run but disappeared on rerun; passing later runs does **not** establish its root cause. Server-side strict EOF and bounded rereads were subsequently added in the engineering line.

**Implemented, but not fully hardware-qualified:** EFI-only PXE/DHCP/TFTP, disk identity, explicit write gates, READY v3 admission, repair caches, source read-ahead, single-client Unicast, fleet Multicast, CLI/GOP presentation and next-wave waiting roster.

**Not yet implemented as a finished feature:** random-access per-client catch-up during active transfers, fully asynchronous multi-token TX, verified cryptographic sender identity, field-safe power-loss recovery, or certified 512-GiB throughput.

Update this page only with the exact SHA and evidence from the corresponding completed CI run.
