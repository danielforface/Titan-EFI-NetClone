# TITAN NEXT — capture-only EFI (experimental)

**This is a separate executable, not the legacy NetCloneApp and not a deployment tool.**
Only whole-disk source reads and writes into a new or explicitly resumed directory on
a separate writable UEFI Simple File System volume are implemented. Use FAT32.
No source Block I/O writes, physical target restore, PXE, name change or Windows
provisioning are present. Secure Boot signature is not supplied.

## Qualified laboratory candidate and field trial procedure

1. Download the `TITAN-NEXT-CAPTURE-X64` artifact from the exact successful
   [TITAN NEXT laboratory run #3](https://github.com/danielforface/Titan-EFI-NetClone/actions/runs/47105028430). Verify the included SHA-256 manifest.
2. Keep the working legacy boot media unchanged. Prepare **separate disposable
   FAT32 media** and copy `TITAN_NEXT_CAPTURE.EFI` to
   `EFI/BOOT/BOOTX64.EFI` there if needed for removable-media boot. A distinct
   FAT32 data disk is recommended for the image. Do not format the source.
3. Shut the source OS down cleanly. Ensure the source is idle/offline and
   identify the actual physical source by capacity, UEFI device path and
   removable/read-only status. Do not guess between indistinguishable drives.
4. Boot the candidate, choose **SOURCE INDEX**, then **DESTINATION INDEX**.
   The destination parent must be a distinct physical Block I/O disk.
5. Enter a new directory name (letters, digits, underscore or hyphen).
   Choose 0 NEW for a new image, 1 RESUME only for the same interrupted
   job and unchanged source. Enter the literal confirmation `CAPTURE`.
6. Wait for `CAPTURE_COMMITTED SOURCE_SHA256=...`, then record the source
   digest, logical bytes, stored bytes and the capture time. A failure or
   cancellation is not a finished image. Do not use an incomplete directory.
7. On a Linux test host, with the artifact's source revision and C library
   built by `make all` from the `next/` directory, verify the extracted directory:

   ```sh
   python3 -m host.image info /path/to/image-directory
   python3 -m host.image verify /path/to/image-directory
   python3 -m host.image restore /path/to/image-directory disposable-regular-file.disk
   ```

   The last command creates a new regular file. It is not a physical disk
   restore operation. Compare the printed digest to the firmware source
   digest. Never point it at an existing device or file.

## Format and integrity

- 4 MiB logical chunks, 1 GiB part files, 512-byte or 4096-byte logical media.
- Same TITANIX1 exact format as the host reference: ZERO, SPARSE, LZ4, RAW;
  all nonzero source bytes (including free/unallocated remnants) are preserved.
- Streaming source SHA-256 preflight; a second full hash over sampled bytes.
  Each encoded and expanded chunk has its own hash. The output is reopened
  and expanded to verify complete source equality before manifest publication.
- No direct filesystem-aware space omission; the final size depends on
  content, not used-space reported by NTFS. FAT32 destination can be smaller
  than the source if actual compressed data plus metadata fits.
- Explicit NEW and RESUME modes. The durable prefix is represented by
  capture.header and capture.journal; complete records and existing data are
  validated, a torn final record is truncated, and the unacknowledged tail
  of the current part or the next orphan part may be discarded. No final
  manifest is overwritten.
- `manifest.pending` is verified and renamed to `manifest.tix` only after
  payload and source checks. The final file is reopened and compared. FAT32
  firmware behavior on sudden power loss still needs physical qualification.
- Bounded in-memory index (64 MiB) and aligned buffers; approximately
  2.7 TiB maximum source size at 4 MiB chunks. Scalar hash/compression in EFI;
  no field speed benchmark or production claim.

## Full qualification

The dedicated QEMU workflow exercises the actual PE32+ EFI with OVMF, a
read-only synthetic source and a distinct smaller real FAT32 volume.
The host extracts the bundle, checks exact SHA-256 equality, restores to a
new regular file, and tests same-disk refusal, no-overwrite, capacity failure
and interrupted capture/resume. No real user disk contents are uploaded.
Physical firmware/NVMe/USB compatibility, sustained throughput, 4Kn and
hardware power-loss behavior are separate stages. Do not use this as a
replacement for the working production EFI.

### Recorded laboratory evidence

- Source revision: `4169a612a94d9e1bd72b6de3fe81e68c7a95ab43`.
- EFI SHA-256: `6a54691b9b52f6c6a6194df813baddbd7af1cad957bb035e213a065b232750fc`.
- Source: 96 MiB, destination: 64 MiB, encoded payload: 25,267,764 bytes (24.10 MiB), 24 chunks using all four codecs.
- Independent restored SHA-256 equals the source. Forced QEMU stop after eight journaled chunks; resume verified all eight before completion.
- [Exact synthetic CI report](../results/qemu-capture.json).
- This qualifies a **first controlled physical capture trial**, not production or physical restore.
