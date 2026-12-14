# TITAN NEXT — controlled experimental field trial

**Not a production release.** The experimental x64 EFI now provides four
roles: capture, local restore, isolated-LAN server and isolated-LAN client.
It reads TITANIX1 bundles, not legacy NCLSPRS1 directly. Preserve the existing
boot media and a known-good independent backup. Only test on explicitly
authorized disposable targets; disk restore destroys their contents.

## Obtain the executable

Download only the final **TITAN-NEXT-EXPERIMENTAL-X64** artifact from a
successful all-gates NEXT workflow on PR #8. The workflow checks that the
local and LAN tests used identical executable bytes. Verify SHA256SUMS.
Never substitute the capture-only binary for the four-role application.

The previously green [run #10](https://github.com/danielforface/Titan-EFI-NetClone/actions/runs/49274736084)
tested capture, local restore, GOP selection and real OVMF UDP4 with two
receivers. Its synthetic network fixture was 16 MiB and deliberately lost
FEC symbols, a whole object, the first END and the first ACK.

## Boot and choose an operation

Use separate FAT32 boot media, EFI/BOOT/BOOTX64.EFI. The executable is unsigned.
Restore requires an exact target geometry and explicit path-ID confirmation,
followed by ERASE. Do not disable Secure Boot on production machines merely
to test; use an isolated test machine with recoverable settings.

- 0 CAPTURE: select source disk, distinct writable destination volume, 0 NEW (enter a new image name) or 1 RESUME (choose an interrupted image from the catalogue), then literal CAPTURE.
- 1 LOCAL RESTORE: select image volume and the existing image from its catalogue, exact target disk,
  0 VERIFY or 1 FAST. Type the displayed 16-hex target path ID, then ERASE.
  VERIFY scans the image before writing and reads the target back. FAST
  still verifies each object, whole expanded stream and Flush; no target
  readback, so it is not a physical verification claim.
- 2 LAN SERVER: select image volume and the existing image from its catalogue, enter expected clients,
  manual pacing (microseconds per UDP datagram; 0 = no explicit delay),
  and a unique random 32-hex-character shared session key.
- 3 LAN CLIENT: enter a unique host number 2–254 and the same session key,
  wait for authenticated manifest, choose exact target, type its path ID
  and ERASE. A first controlled trial should use one server and one spare
  receiver, then two receivers. Start with conservative manual pacing
  rather than assuming 0 is safe on every firmware.

The four-role main menu, storage and image catalogue use GOP when available; G switches to console. Up/Down moves focus, Enter selects, or enter the visible index. N/P + Enter or Page Up/Down changes pages, D followed by a space and
the visible index for details, G + Enter to switch text/GOP, X to cancel.
Model/serial are shown when firmware actually exposes them; path IDs are
hardware-path fingerprints, not guaranteed permanent drive serial numbers.

## Network scope

Isolated, operator-controlled LAN only. Server 192.168.10.1/24; each client
192.168.10.<unique host>/24; UDP 9434, multicast 239.255.42.21, TTL 1.
Do not run with the legacy deployment server/DHCP service or an existing
network using those addresses. Boot each machine independently from the
test media. PXE/DHCP/TFTP boot orchestration, duplicate-address negotiation,
Windows naming, reconnect across reboot, physical 28-client qualification,
adaptive live pacing and repair interleaving during primary multicast are
not included in this experimental revision.

Control HMAC uses a shared key, not per-device authentication; this is not
protection against malicious authorized peers. Payload and expanded hashes
are verified against the authenticated manifest. Do not reuse the key.
The server does not stop primary transmission for a missing object; it
handles indexed shared/unicast repairs after primary. The network client
requires full disk readback and sends completion only after it succeeds.

Success: CAPTURE_COMMITTED, RESTORE_VERIFIED (or RESTORE_FLUSHED_FAST for
FAST), LAN_CLIENT_COMMITTED and LAN_SERVER_ALL_VERIFIED with the expected
number of receipts. Do not boot an incomplete target. Keep all reports.

## Legacy image compatibility

On a Linux host with Python 3.11+, GCC and make, check out the exact
experimental source revision, cd next, then make all.

    python3 -m host.legacy /path/old.img /path/new-bundle
    python3 -m host.image verify /path/new-bundle

All .p001, .p002 etc. must be present and adjacent to the base image.
A RAW source requires explicit --raw-bytes and --sector values. The
importer rejects incomplete sparse streams, missing EOF, trailing data,
missing parts and pending captures. It streams twice without an expanded
temporary RAW file, writes a new directory and never edits the original.
It proves equivalence to the legacy expanded stream; it cannot reconstruct
bytes discarded by an old bitmap-based capture or prove Windows bootability.

## Known limits

Exact capture compresses actual zero ranges and nonzero bytes without
silently changing any sector. Free-but-nonzero NTFS clusters remain present.
Compact GPT/NTFS policy, physical 4Kn qualification, sustained 512 GB
benchmark, direct hardware drivers and disk writes on the source never
belong to this qualification. Do not infer 1 GbE line rate from QEMU.

## Existing-image catalogue

After selecting a filesystem volume, NEXT enumerates its root for TITANIX1 bundles and `.img`/`.raw` import candidates. INDEX OK means manifest structure and part lengths passed; payload verification still occurs in the operation. RESUME ONLY, INVALID / BLOCKED and IMPORT REQUIRED cannot be deployed. A chosen manifest is opened again and its hash compared to the catalogue snapshot. Resume selects a pending capture and still performs original source/journal validation. New captures alone ask for a new name. No nested-directory search or direct legacy decoding is claimed. The catalogue is bounded and fails explicitly rather than silently dropping entries. The capture-only artifact is not the four-role application. Use only the final all-gates experimental artifact.
