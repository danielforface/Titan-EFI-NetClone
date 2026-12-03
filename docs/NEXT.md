# TITAN NEXT · research engine

TITAN NEXT is an independent research implementation of the long-term engine,
not an upgrade or replacement for a deployed EFI. The legacy engineering line
remains separate in draft PR #1. The interfaces and evidence are public for
technical review subject to the existing repository license.

| Milestone | Demonstrated scope |
|---|---|
| P1 | Indexed exact image, zero/sparse/LZ4/raw, native C Reed–Solomon, SHA-256, completion gate, scalar/host AVX2, local UDP socket tests, 28–128 peer model |
| P2 | Durable file-target checkpoint/replay after process exit, journal/target/manifest binding, bounded parallel capture, independently scheduled local UDP receive workers, indexed post-primary repairs |
| P2c | Actual unsigned x64 UEFI capture to separate FAT32 media; QEMU/OVMF byte-exact restoration, interrupted capture/resume, same-disk/overwrite/capacity refusal. Physical qualification pending. |
| P3 | Planned: live receiver control, authenticated session and manifest, concurrent budgeted repair lanes, bounded disk writer queue, real host pacing with feedback |
| P4 | Planned: physical capture qualification, UEFI restore/UDP adapter qualification and actual restart/power-fault fixtures; separate NTFS allocation-aware image mode |
| P5 | Planned: staged 1/4/14/28 physical clients and repeatable throughput/integrity evidence |

## Where to start

- [NEXT engine source and commands](../next/README.md)
- [Protocol and image layout](../next/docs/ARCHITECTURE.md)
- [P1 measured laboratory evidence](../next/docs/RESULTS.md)
- [P2 design and validation](../next/docs/P2.md)
- [P2c capture-only EFI and trial procedure](../next/docs/CAPTURE-UEFI.md)
- [Field deployment safety](OPERATOR-SAFETY.md)

The model and laboratory results are **not physical throughput benchmarks**.
A small capture-only EFI candidate is available from the successful NEXT CI run; no new firmware deployment binary is published or represented as ready for production.
A reconstructed regular file that matches a source SHA-256 is not evidence that
Windows identity staging or firmware disk writes have been implemented.
