# Titan NetClone — native EFI graphical server cockpit research (2026-11-11)

## Feasibility conclusion

YES: a complete 2D UI is possible as a native UEFI application. GOP exposes a
framebuffer abstraction and BLT operations. EFI Simple Pointer and Absolute
Pointer allow optional mouse/touch. Native UEFI input and drawing do not need
Windows or Linux. There is no standard browser/HTML/CSS, window compositor,
GPU acceleration, mandatory mouse, or portable advanced fonts: the app must
implement its own renderer, input routing and fallback.

Authoritative references:
- https://uefi.org/specs/UEFI/2.10/12_Protocols_Console_Support.html
- https://github.com/tianocore/edk2/tree/edk2-stable202505/MdePkg/Include/Protocol
- https://github.com/tianocore/edk2/tree/edk2-stable202505/MdeModulePkg/Universal/SetupBrowserDxe

Alternatives:
- Simple Text Output/CLI: minimum common denominator, keeps diagnostic serial.
- UEFI HII / Forms Browser: suited for configuration forms, but not a portable
  high-frequency animated monitoring cockpit.
- GOP/BLT self-contained compositor: best option for Titan's fleet dashboard.
  Use native BLT, not direct PCI/MMIO or GPU driver manipulation.

## Implemented v1 server cockpit

Press G while in SERVER mode to open the graphical cockpit. G again or the
on-screen console navigation returns to the unchanged command console.
The controls N (cohort), R (READY), S (send), C (calibrate), D (logs),
and Q (quit) remain in the original server logic. **GUI does not authorize
transfers, select or erase disks, bypass READY, or suppress error status.**

Implementation:
- 800x600..1920x1080 mode guard; current GOP mode only, no display reset.
- Single bounded software BLT backbuffer, retained until explicit close.
- Renderer driven from TPL_APPLICATION in existing periodic main-loop or
  sending dashboard cadence; no new firmware callbacks/worker threads.
- Real telemetry: READY cohort, NCFB committed-byte percentages, FLUSHED
  (not SHA-verified), RAM pressure, TFTP, repair, wire MiB and flow history.
- Optional Simple Pointer / Absolute Pointer for tabs, page navigation and
  return to console. Keyboard remains always operational.
- Fail-closed visual fallback: GOP unavailable, resolution unsupported or
  render error yields the existing text dashboard; cloned data unaffected.

## Safety and next increments

This v1 is a production-code monitoring **foundation**, not yet a fully
mouse-driven image manager. Next tasks: real image catalog and filesystem
identity, safe cohort selection and multi-step send authorization,
localized fonts/RTL, session-bound verified completion status, diagnostics
chronology, QEMU GOP visual screenshot test, mouse and hardware validation.
Image and disk state must come only from verified live data, never mock UI.

No user data is modified by the display layer. Preserve the CLI and do
not merge Draft PR until EDK II and QEMU CI gates pass.

## Keyboard, provenance, and QEMU screenshot smoke

Keyboard 1..4 chooses cockpit views; [ and ] paginate the eight visible
station rows without a firmware mouse. N, C and D close GOP before any
legacy text prompt so operators never enter hidden input. G toggles the
cockpit; S uses the original READY-gated send control, never one-click
approval. The flow figure is an *estimated pacing rate*, not measured
NIC bit-rate. DATA TX reports data payload excluding Ethernet headers.
GUI drawing during transfer is invoked only from existing sampled sender
windows, with frame-rate throttling. QEMU --gui-probe opens the real GOP
framebuffer, checks a cyan screenshot pixel, returns to CLI, then exercises
the READY refusal and two-receiver byte-exact clone as before.

## Real read-only image library (v2)

The server scans up to 1,024 entries in the *selected filesystem root* once
**before starting DHCP/PXE/TFTP services**, recording at most 16 .img files.
Every entry displays the real first-part file size, logical expanded image
size from the existing RAW/multipart/sparse metadata probe, explicit
metadata-invalid status and which file was selected by the operator.
No SHA-256 pass is silently triggered. This bounded read-only catalogue
never changes the source image, never selects a new destructive target, and
never alters the current READY-gated multicast send path. Extended or
truncated directories show a warning rather than inventing entries.

Five visual tabs now include Overview, Fleet, Network, Images and Operations.
The source counters are authoritative live firmware state, including DHCP,
TFTP, NACK and disk-confirmed write progress. The QEMU GUI gate additionally
switches to the Images tab, captures a second actual GOP screenshot, asserts
that the frame changed, and requires at least one .img item discovered on the
real EFI filesystem. It then returns to CLI and runs ordinary two-receiver
byte-exact cloning and safety/quorum checks. This does not yet implement
image selection or modification from the GUI.

## Keyboard-first dual-role cockpit — November 2026

The product no longer relies on firmware pointer devices. The same bounded
GOP renderer now has a role-specific CLIENT workflow surface and a SERVER
operations surface, both with a fixed two-row **ACTIVE KEYS IN THIS STEP**
command strip. A single host-tested pure-C keymap derives the displayed
shortcuts from the actual state, including S=SEND disabled when READY quorum
is not reached, and no interactive controls during blocking multicast.
Client setup is a guided state flow and a return to the original console
is still supported for diagnostics. Every destructive disk authorization
remains exclusively inside the existing firmware selection and W-confirmation
functions; the painter cannot synthesize it. No mouse required. A real 2D
GOP framebuffer is drawn without Linux/Windows or a web browser.

## Client workflow completeness and safe cohort editor

CLIENT supports physical disk choice with firmware-reported model, serial,
sector and capacity; volume selection shows firmware-reported filesystem
label/used/free; image chooser shows the first-part size but explicitly
warns that expanded image size is validated later. All original disk/source
exclusion and W-to-authorize logic remains unchanged. Unknown drive identity
falls back to the console path before a destructive W, not an invented ID.
The graphical network receiver shows **disk-confirmed** progress, throttled
at most once per second to protect UDP receive cadence. The actual BlockIo2
ASYNC selection remains explicit and opt-in.

SERVER's N cohort editor stays inside GOP: it reflects typed digits, ENTER
applies the existing bounded READY count, ESC cancels. The fixed bottom
keyboard bar changes from server idle commands to numeric entry commands
and to fully disabled buttons while the main sender is in its blocking
transmission loop. No function in the GUI ever calls disk writes, network
transmit, or a firmware reboot.

For 2026-quality typography this first pass uses a crisp 2x/3x bitmap
fallback and a reusable full-screen double-buffered GOP renderer. It does
not yet claim typographic parity with a desktop TrueType engine: a future
UTF-8/HII font adapter with tested glyph metrics and optional RTL layout is
required for non-ASCII labels. Layout is bounded at 800x600..1920x1080,
with a permanent bottom action key strip and a status/step hierarchy.

## Additional GOP two-role acceptance gate

CI --gui-probe now captures client GOP at role selection and again at
physical disk erase confirmation. Both frames must show the client's violet
accent, and the hardware W authorization remains a distinct input after the
second screenshot. Server tests still capture the cyan operations cockpit
and its IMAGE library view; then the same QEMU run exercises READY gating,
full byte-accurate two-disk restore and checksum comparison. A failed image
render or hidden client erase prompt fails the QEMU gate.

Offline capture and RAW/SPARSE restore expose 1Hz-throttled progress from
completed image or BlockIo writes. This progress does NOT imply a complete
FlushBlocks nor SHA256 verification. The fixed keyboard action bar shows no
input shortcuts during blocked transfer loops.

**Explicit QEMU firmware identity limitation:** Virtio-blk in OVMF may not
expose a model and serial. The GUI does not fabricate one. When identity
cannot be resolved, it shows the already-printed physical path via the
original console before W authorization. CI accepts and logs this safer
fallback instead of claiming a graphical W screen was drawn. On a native
NVMe/SATA target with valid firmware identity, the graphical W screen is
captured as separate framebuffer evidence. Client progress is allowed to
reopen GOP after the W confirmation, so the fallback does not permanently
turn off graphics on an otherwise supported display.

## Display/authorization identity correctness

The row number shown on the CLIENT initial role/verification/storage screens
matches the actual accepted key 1..4 or 1..2, while disk/image/volume rows
show zero-based 0..9. A destructive confirmation row is explicitly W. These
labels derive from one pure-C keyboard mapping used by both the firmware GOP
renderer and host-native CI regression tests. No keyboard binding is merely
painted as a decoration.

SCSI INQUIRY exposes a vendor/product string, **not necessarily a serial**.
Never display an INQUIRY vendor as a physical serial. If NVMe/ATA identify
does not report both a valid model and serial, destructive confirmation falls
back to the detailed device-path console instead of inventing identity.

## Final fail-safe text fallback for unidentified physical disks

UEFI GOP pixels can hide earlier console diagnostics. On a selected physical
drive whose controller cannot prove model **and** serial, the client now
closes the graphical dialog, clears the video console and **reprints the
chosen disk's complete existing firmware identity and device path** before
accepting a separate W. USB/SCSI INQUIRY vendor is not a physical serial.
No blank or synthetic identifier may be used as evidence for a destructive
write. The action rail explicitly lists every accepted control including
invalid-key cancellation, the G console escape during cohort entry, and
contextual disabled S before quorum.
