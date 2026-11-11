# TITAN EFI — Keyboard-First Operator Design System (11 Nov 2026)

## Product principle

A bare-metal UEFI cloning environment is not a diagnostic command prompt. It
must communicate exactly **what is connected**, **what will be erased**, **what
is being copied**, **what succeeded**, and **what needs operator attention**.
At any instant the operator should see a permanent **ACTIVE KEYS** strip with
only the actions that the underlying state machine accepts. No action may be
painted "enabled" if the firmware would silently ignore it.

## Visual grammar (implemented foundation)

- Canvas: GOP 800x600 minimum, 1280x800 preferred in OVMF, up to 1920x1080,
  32-bit software backbuffer, EfiBltBufferToVideo; never require direct VRAM.
- Neutral background `#060C17`, surfaces `#0F192A` and `#152238`.
- SERVER accent: cyan `#57E0D9`. CLIENT accent: violet `#AE91FF`.
- Verified/healthy green `#52DF99`; attention amber `#FABB5C`;
  error/danger red `#FA717B`. Never use the accent to imply SHA verification.
- Layout: stable top identity/status band, central working area, permanent
  108px context action rail at bottom with bordered keycaps.
- Role titles at large bitmap scale 2–3; contextual content uses condensed
  readable bitmap fallback. This font is provisional, not a claim of modern
  typeface/RTL parity.
- High contrast; all critical states carry explicit text, not color alone.
- NO mouse dependency, hidden hot corners, drag/drop, multistep shortcut
  gymnastics, or spontaneous modal timeouts.

## SERVER: full operational context

1. OVERVIEW: READY active/required, source image, effective send state,
   estimated pacing (not measured Ethernet bitrate), data payload sent.
2. FLEET: disk-write-confirmed progress for each READY recipient with
   WAITING/WRITING/STALE/FLUSHED labels; FLUSHED never equals SHA VERIFIED.
3. NETWORK: DHCP, PXE, TFTP, multicast, NACK/cache-miss evidence with
   counter freshness; leases are NOT receiver participation.
4. IMAGES: read-only, bounded EFI filesystem catalog with first-part size,
   expanded image bytes and clearly marked metadata validity (not SHA).
5. OPERATIONS: verification policy, transfer state, cohort readiness,
   retransmission counts, safety guidance.
6. READY EDITOR: [N] enters an in-GOP numeric field; digits, Enter and Esc
   use the original validated server controls. [G] exits to text console.
7. When the sender blocks in real-stream mode, the key bar shows PAUSED
   CONTROLS, not keys that cannot be consumed by the current UEFI task.

## CLIENT: guided destructive workflow

1. ROLE CHOICE: [1] capture [2] restore local [3] PXE receive [4] PXE server.
2. VERIFICATION POLICY: [1] FAST (not verified) or [2] VERIFY (extra SHA).
3. NETWORK STORAGE: [1] sync BlockIo or [2] explicit BlockIo2 opt-in.
4. VOLUME CHOICE: label, total/used/free if firmware supplies metrics.
5. IMAGE CHOICE: actual .img files and **first-part stored size**, not
   inaccurate claims about expanded size or used space.
6. PHYSICAL DISK: firmware model/serial when available, capacity, logical
   sector size, media id; no automated selection, and original disk filtering
   for boot/source image partitions remains mandatory.
7. DESTRUCTIVE CONFIRM: explicit [W] after inspecting the *selected target*.
   Unknown/ambiguous identity returns to text console to print the real
   device path again. USB SCSI vendor/product data is NOT a serial number.
8. TRANSFER: meaningful stage, progress from completed operations, with
   final FlushBlocks and SHA verification stated separately. No fake 100%.
9. RESULT: success/failure cannot be shown ahead of the real firmware status.
   Any key acknowledges and returns to existing safe control flow.

## Interaction contract

The same host-testable `NetCloneGuiKeymap.h` enumerates rendered commands.
Numbering is 1-based only for role/policy/storage screens, and 0-based for
disk, filesystem and image listings, exactly matching the original firmware
parsers. W is unique to destructive authorization. Server S remains subject
to the READY quorum and all frozen-cohort checks in NetCloneApp.c.

There are two explicit kinds of UI data: (1) VERIFIED runtime evidence from
the receiver/server, and (2) informational metadata not yet verified with
SHA. Represent them with distinct text; no inferred "open", "complete" or
"verified" states. Always identify what each progress metric measures.

## Performance and reliability rules

- Rendering at TPL_APPLICATION only; no GOP work in NIC interrupts, event
  callbacks, BlockIo2 completion or high TPL.
- Reuse the owned backbuffer and frame cap; no allocation per animation frame.
- Network receive, disk writes, NACK/cache handling and READY are independent
  of painting. Failed GOP => text-console fallback, not protocol failure.
- Limit live-screen frame rate to ~1 fps until physical benchmarks show
  negligible impact on 14–50 clients. Never substitute drawing for IO polling.
- Preserve a hard exit to CLI (G on server; safe fallback on unsupported GOP).
- Test QEMU actual framebuffer screenshots for both CLIENT and SERVER.
  Differential screenshot proof is required before visual behavior is certified.
- EFI binaries built by CI are NOT certified for destructive 14-client use
  until full-size physical single-client and then stepped-cohort tests pass.

## Unfinished engineering, not silently claimed implemented

- HII Font or a legally reusable embedded scalable font, robust Unicode,
  variable-width glyph measurement and Hebrew bidirectional/RTL layout.
- Partial redraw/damage tracking so rates do not require 4–8 MB full-frame BLT.
- Full mouse-free file manager including source changes, image validation and
  operator review; current image catalog is presentation-only.
- Per-operator task histories and persistent logs/restart recovery on EFI FS.
- UX benchmarks at 800x600, 1280x800 and 1920x1080 on real firmware and
  varied GOP formats, plus 15/50-recipient throughput with GUI enabled.
- More explicit session identity and read-back verification indicators on
  every fleet row (FLUSHED currently means only flushed).

## Acceptance checklist

- Every visible active shortcut is accepted by the current scoped handler.
- No shortcuts are hidden on a graphical prompt while still executable
  (especially invalid-key cancel, W, N/Enter/Esc/G).
- No GUI component writes disks, transmits multicast data or authorizes W.
- Disk model/serial are genuine firmware values, and missing identity is
  explicitly reported with a safe console fallback.
- Starting, ending or losing the GUI cannot change the byte-exact clone
  contract, READY quorum, verification mode, target identity or completion.

## Pre-server wizard identity and visual acceptance

The server's preflight wizard (verification policy, source volume and image
selection) uses the **same cyan server accent as the operational cockpit**.
The client uses the violet role accent. The initial role chooser is neutral
client-compatible purple. The renderer receives `IsServer` as explicit
presentation metadata from the selected real firmware mode; it cannot
synthesize or bypass a command. The QEMU GOP smoke test snapshots the
actual server verification wizard before selecting its policy, asserts cyan
pixels, then tests live images/READY and two-client disk hash comparisons.

Ten-entry disk/volume/image lists dynamically fit the selected GOP viewport
(800x600 minimum). The maximum number of visible rows must always equal the
number of accepted numeric choices, rather than presenting hidden options.
