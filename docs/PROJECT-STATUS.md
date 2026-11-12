# Project status · 12 November 2026

> [!WARNING]
> **Engineering preview, not production-qualified.** The default `main` branch is an older/bootstrap implementation. Advanced work lives in [Draft PR #1](https://github.com/danielforface/Titan-EFI-NetClone/pull/1) on `engineering/network-reliability-001`.

| Item | Verified snapshot |
|:---|:---|
| Engineering HEAD | `1da71efb637ded95d14d46c80e227f6311758771` |
| CI | [Run #196](https://github.com/danielforface/Titan-EFI-NetClone/actions/runs/43229450054): 4/4 passed |
| Checks | Windows, Ubuntu, EDK II x64, QEMU/OVMF RAW and Sparse two-receiver restore + one-client Unicast |
| Integrity | Synthetic (~24 MiB) target-disk SHA-256 matched; Flush acknowledged |
| Scope | **Lab only**; no unattended production claims, no field certification for 14–50 stations |
| Publication | Code will become public only when the owner changes GitHub Visibility manually |

An intermittent QEMU Sparse source-footer preflight failure was seen in an earlier run but disappeared on rerun; passing later runs does **not** establish its root cause. Server-side strict EOF and bounded rereads were subsequently added in the engineering line.

**Implemented, but not fully hardware-qualified:** EFI-only PXE/DHCP/TFTP, disk identity, explicit write gates, READY v3 admission, repair caches, source read-ahead, single-client Unicast, fleet Multicast, CLI/GOP presentation and next-wave waiting roster.

**Not yet implemented as a finished feature:** random-access per-client catch-up during active transfers, fully asynchronous multi-token TX, verified cryptographic sender identity, field-safe power-loss recovery, or certified 512-GiB throughput.

Update this page only with the exact SHA and evidence from the corresponding completed CI run.
