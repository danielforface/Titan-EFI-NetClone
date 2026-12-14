# Boot Integrity Audit V1 · read-only release gate

## Why a separate feature is necessary

A 488,386 MiB field image failed to produce a confirmed terminal ACK.
The firmware sender reported EFI_NO_MAPPING, and server-side receiver
progress was 50% STALE; afterwards Windows failed with BCD error 0xc0000034.
These observations **do not** prove either successful disk restoration or
a GreenGuard bootloader defect. See [issue #6](../issues/6).

A raw sector-by-sector clone already reproduces GPT identifiers.
For independently attached copies, duplicate GPT disk/partition GUIDs
are ambiguous under UEFI; changing them requires coordinated updates to
all references. New Boot#### NVRAM variables are specific to each
motherboard and are not replicated with disk sectors.

**Never blindly copy disk identifiers, overwrite EFI\Boot\bootx64.efi,
rebuild BCD, or guess a vendor bootloader path.**

## User flows

- **[5] Boot integrity audit** in the main EFI menu: select the desired
  physical disk (model, capacity, serial, hardware path) without a W
  destructive authorization. Read-only report appears in existing GUI/CLI.
- **[2] local restore** and **[3] PXE client restore**: operator chooses
  [1] skip or [2] read-only audit BEFORE initiating transfer. The audit
  executes after transfer. Its verdict remains independent of transfer
  status and cannot silently convert failure into success.
- Standalone audit is the intended first action for the two previously
  cloned drives. No source image or server is required.

## Precisely what V1 checks

- GPT primary header and partition entry array CRC-32.
- GPT backup header and entry array CRC-32 at physical end of disk.
- GPT primary/backup consistency and range checks, bounded to 1 MiB of
  partition-entry data to constrain untrusted allocations.
- Presence of an EFI System Partition and another physical disk with
  an identical disk GUID (warning, not automatic rewriting).
- Mount of the *matching* ESP using UEFI PartitionInfo + SimpleFileSystem.
- Existence only (not validity) of standard Windows EFI loader and BCD:
  EFI\Microsoft\Boot\bootmgfw.efi, EFI\Microsoft\Boot\BCD and
  EFI\Boot\bootx64.efi.
- Read-only BootOrder enumeration count; **does not** claim entries refer
  to the selected disk.

**Important:** after writing new GPT to a physical disk the UEFI firmware
may still expose stale partition handles, so ESP_FS_NOT_EXPOSED can be
a re-enumeration problem rather than proof of missing BCD. A valid GPT
and present BCD still do NOT prove it is parseable, contains correct
Windows device IDs, or is compatible with vendor boot protection.

## V1 cannot repair — deliberate safety requirement

It never calls WriteBlocks, SetVariable or opens a file for writing.
There is no GPT GUID rewrite, BCD rebuild, ESP file replacement, guessed
GreenGuard/RollBack Rx vendor repair, automatic BootOrder change or
automatic post-repair reboot.

## Procedure for the two physical destinations

1. **Do not attempt another restore or automated bcdboot/bootrec first.**
   Keep a separate backup. Run a read-only external comparison against
   source/image if possible: GPT, ESP, Windows files and all relevant
   sectors. The failed transport never established a full copy.
2. On each target, boot the updated EFI from separate media and select
   [5]. Explicitly identify the physical drive and record BOOT_AUDIT_*
   output. If the target still runs a proprietary protector, do not
   intervene in its disk metadata.
3. Repeat [5] on the original source, ideally in a different physical
   session (avoid two identical GUID disks attached simultaneously).
4. Compare. If CRC, backup GPT or partitions differ, diagnose the image
   and transfer first. If GPT passes but firmware ESP mount fails, reboot
   to force partition re-enumeration or inspect with read-only WinPE.
5. Determine the actual vendor product/version and its official method
   for restoring Pre-OS sub-system boot; no assumed \EFI\RollBack path.
6. Only after an independent content check and vendor compatibility
   evidence may a later V2 repair engine offer an operator-confirmed,
   reversible *specific* action with a backup/rollback path.

## Planned V2: gated repairs, not magic commands

A proposal/dry-run state machine will eventually check prerequisites
(per-disk identity, verified image, actual EFI executable path, free NVRAM
capacity, Secure Boot and vendor chain compatibility), identify a *single*
minimal change, back up original bytes/variables, require a second
independent confirmation and verify rollback. BootRepair must never
make transfer-failure status show SUCCESS or permit automatic reboot.

## Tests and limitations

- tests/boot_audit_native.c: host CRC32 and overflow-safe geometry.
- tests/test_boot_audit_contract.py: read-only source contract and menu wiring.
- EDK II x64: real firmware protocol linkage.
- QEMU existing RAW/Sparse/Unicast regression must remain green.

**Physical repair has not been implemented or certified.**
