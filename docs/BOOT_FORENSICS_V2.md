# TITAN — Boot Forensics V2 (GreenGuard / No Action) 

**Evidence scope:** read-only. This version does not modify Windows BCD, GPT, EFI files, GreenGuard state or motherboard NVRAM. No GreenGuard vendor internals are parsed.

## Known physical evidence (November 2026)

- GreenGuard was set to **No Action** throughout source image capture and network restore. Merely choosing No Action again is not a solution.
- Source booted Windows; its V1 audit passed with valid GPT, mounted ESP and present standard boot files.
- Target #2 (NVMe serial ending **6159**) had valid primary/backup GPT, an accessible ESP and standard BCD/EFI boot files **present**, yet boot stopped with `0xc0000034`.
- Target #1 (serial ending **6255**) had a primary/backup GPT header disagreement, `Compromised Data`. Forensic status `MOUNTED=0` is inconclusive because the V1 check stopped before ESP inspection.
- The server lost a confirmed transfer terminal ACK and reported EFI_NO_MAPPING / stale receiver feedback. **No complete physical data readback has been established.**
- The user has demonstrated entry to a password-protected **GreenGuard Pre-OS menu using Home**, before the Windows BCD error. The menu's presence means an early boot/protection stage executes; it does **not** prove that the handoff to Windows works.

## V2 report in standalone mode [5] or optional post-restore audit

Run separately on the original source and target #2. Collect a photo of every result screen and capture the text diagnostic logs. These hashes are *comparative* evidence:

1. Disk geometry and SHA-256 of the **first** and **last** 1 MiB physical disk windows.
2. GPT primary + backup header fields: alternative LBA, partition-entry table start, CRC, count and entry size. Enumerate up to 16 partition type and unique GUIDs, start/end LBAs and attributes.
3. SHA-256 of the **first and last 1 MiB of every enumerated partition** (max 16), retaining explicit partial/window bounds on small partitions. These are sampled windows, not full-disk hashes.
4. SHA-256 of the complete standard `\EFI\Microsoft\Boot\BCD`, `\EFI\Microsoft\Boot\bootmgfw.efi`, and `\EFI\Boot\bootx64.efi` if they fit <=32 MiB and read completely. Missing, oversized or short files have explicit unavailable markers. This does not parse BCD.
5. Enumerate names of directories under the selected disk's `\EFI` directory, for possible **vendor-specific** boot paths. The program never assumes `\EFI\RollBack` exists.
6. Read only the local motherboard's `BootOrder` and raw `Boot####` SHA-256 fingerprints (max 16). NVRAM values may **legitimately differ between machines**; fingerprint difference alone is not a defect.
7. All operations use bounded buffers and read-only Block I/O or UEFI File I/O. **No write, no automatic restore, no GPT GUID mutation, no BootOrder changes.**

### What to get from the GreenGuard Pre-OS menu

Because you can press `Home` and authenticate *before* the Windows BCD error, **do not change settings yet**. From the menu on the source and cloned target, photograph any **information-only** pages showing:
- **Product version/build** and boot environment mode
- **Protection status / No Action** actual state and protected partition(s)
- **Recovery-point inventory** (number, current point, dates, status) — **view only**
- **Disk identity/partition/boot information** if displayed
- **Diagnostics/logs** and the **available operation names** (not their execution)

**Do not choose Restore/Recover, Save, Commit, Initialize, Clone/Copy, Set active, Repair Boot, change No Action, or change authentication settings. Do not share the password or registration key in screenshots.** Any recovery point action may irreversibly change the disk or snapshot chain.

### Root-cause decision tree

- **BCD SHA differs source vs target:** compare BCD records using a read-only external Windows PE environment, then determine whether it's a write/transfer error, modification by a pre-OS component, or a legitimate machine-specific state. A file hash mismatch does *not* automatically justify `bcdboot`.
- **BCD SHA matches, but GreenGuard menu states differ:** investigate vendor-specific pre-OS metadata and boot manager handoff, not automatically NVRAM.
- **BCD/EFI hashes match and first/last/partition samples match:** increases confidence but cannot rule out corruption in untouched portions of a ~488GiB disk, NTFS, GreenGuard hidden sectors or registry hives. Full source-to-target verification is a separate task.
- **Boot#### SHA differs:** this is expected across motherboards; only an interpreted device path to the actual EFI loader can establish whether the record is wrong.

## Manufacturer-specific limitation

Official Greenware documentation describes No Action as an **update/maintenance mode**, not a promise of compatibility with external raw sector images. Greenware advertises a separate **local disk copy** capability, but compatibility with TITAN's custom sparse/multicast implementation must be validated by the vendor for the installed version. Do not attempt an installer/uninstaller or a reset of protection as a proxy for safe imaging.

Sources:
- https://help.greenware.co.il/portal/he/kb/articles/greenguard-windows-update
- https://www.greenware.co.il/תוכנת-הגנה-ושחזור-greenguard/
