# Boot Forensics V3 — GreenGuard / complete physical evidence

**Engineering line:** `engineering/network-reliability-001`. **Read-only.**
This is diagnostic instrumentation, *not* a Windows/GreenGuard repair.

## Known incident and fixed assumptions

The source and both targets were imaged/restored with GreenGuard already set
to **No Action**. The field server later reported an unconfirmed transfer end
(`EFI_NO_MAPPING`, stale client progress). The structurally-good target
(serial ending **6159**) had a valid GPT and visible ESP/BCD but Windows
reported **0xc0000034**. Another target had primary/backup GPT disagreement.
GreenGuard's pre-OS password-protected Home menu is reachable, showing that
an early protection/boot stage executes; it does not prove Windows handoff.

This implementation **will not rewrite BCD, GPT, boot order, or vendor files**.

## Authoritative captured-image reference (new [6])

Main menu **[6] Hash existing image (EXPANDED / READ ONLY)** selects
the image-containing FAT volume and the image file. It reads every
logical byte of the image as it would be restored, including ZERO runs
expanded from sparse/multipart containers. Output:

- `BOOT_FORENSIC_IMAGE_EXPANDED_SHA256=<64 hex> bytes=<...> type=RAW|SPARSE`

No target disk is selected and no file/disk/NVRAM writes occur. Compare
this value and exact logical byte count against the destination's
`BOOT_FORENSIC_FULL_DISK_SHA256` from **[5] then [H]**. This is a stronger
reference than scanning today's live source because GreenGuard-protected
source contents may have changed since image capture.

A matching captured-image and full-target digest with equal length
proves a highly reliable bit-for-bit comparison of the logical image
and its physical destination at scan time. It **does not** prove that the
captured image was a correctly prepared GreenGuard snapshot or that
the boot chain is portable between PCs.

## One independent diagnostic flow

Boot this EFI from separate media, then choose:
- Main menu **[5] Boot integrity audit existing disk (READ ONLY)**.
- Choose the exact disk by model, serial, size and hardware path.
- V1 GPT/ESP and V2 file hashes/partition samples are recorded.
- New explicit question: **[S] SKIP / [H] HASH ALL SECTORS**.
  Choose H only when you want the long, complete-disk comparison.
  ESC can cancel; partial hashes **are never** published as full hashes.

H reads **every logical block** in LBA order with a bounded 1 MiB aligned
buffer. It produces one complete `BOOT_FORENSIC_FULL_DISK_SHA256` only
after all reads succeed and the media identity/geometry remained stable.
At every **4 GiB** boundary (and the final partial range) it emits
`BOOT_FORENSIC_FULL_RANGE startLba=<...> bytes=<...> sha256=<...>`.
The range digests allow locating differences without scanning twice.
Results are printed through the GUI-aware diagnostic console; no disk
sector, ESP file or firmware variable is written.

On local restore and PXE receiver, opting into the existing post-copy
read-only audit also offers the same separate H/S decision. Whether
the audit succeeds does not change the original transfer outcome.

## Comparison procedure — structurally-good target

1. Preserve the working source and all GreenGuard snapshots. Do not run
   Recover, Save, Windows repair tools, or bootloader replacements.
2. Get a **complete source reference**: ideally hash the original image
   as logical expanded RAW bytes, before the target is examined. If only a
   currently live source is available, scan it separately and remember
   its contents **might have changed** after image capture.
3. Run menu [5] on the good-structure target, record the GPT/ESP/EFI
   evidence and select **H** for complete readback. Repeat for source
   separately; never boot together two disks carrying identical GPT IDs.
4. Compare disk byte count first, then `FULL_DISK_SHA256` exactly. A
   match between complete same-size scans establishes a very strong
   bit-for-bit equality at the times examined, *not* GreenGuard boot
   compatibility. A mismatch: compare corresponding 4 GiB range SHA
   records to locate affected regions.
5. Compare `BOOT_FORENSIC_FILE_BCD_SHA256`,
   `...BOOTMGFW_SHA256`, `...FALLBACK_SHA256`, partition-level hashes,
   and GPT identities, with identical field names on source and target.
6. The Boot####/BootOrder hashes are **firmware-local**, not guaranteed
   equal across PCs. Only an explicit device-path analysis can show
   whether a boot variable is misdirected.
7. On the GreenGuard pre-OS Home menu, collect only information screens:
   version, protected partitions, current snapshot and event logs.
   The unit was already set to No Action; repeating this is not a fix.

**Limits:** Not a BCD hive parser; checks EFI-file content hashes and
basic layout/metadata. Not a GreenGuard proprietary metadata parser.
Because source and target may run different firmware/NVRAM, even a
perfect disk match does not guarantee boot. EFI file size hashes are
limited to 32 MiB per file; full-disk option is deliberately slower.

## CI release evidence

A candidate must pass: Windows and Ubuntu native contracts; EDK II X64;
QEMU OVMF two-client RAW and Sparse and one-client Unicast; SHA equality
on independently restored target disks; and (in the two-client trials)
the optional full-disk read-only SHA on client 2 matched against the
raw source image. Fail closed on boot/firmware errors, timeouts or
unexpected receiver state. QEMU never certifies real NVMe/GreenGuard.

## Documentation sources

Greenware: https://help.greenware.co.il/portal/he/kb/articles/greenguard-windows-update

Greenware product: https://www.greenware.co.il/תוכנת-הגנה-ושחזור-greenguard/
