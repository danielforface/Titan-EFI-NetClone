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

## UI polish: responsive, bounded, nonblocking render engine (v3)

**Design references:** Fluent 2 interaction hierarchy/motion; Material 3 short
state transitions; GNOME/libadwaita adaptive layouts. Adapt the principles,
not third-party source or runtime. There is no browser/OS or external graphics
stack in the EFI application.

**Implemented:** A single theme with role-specific cyan/server, violet/client,
and explicit red destructive confirmation, with a subdued vertically graded
canvas, rounded surfaces, shadows, keycaps and proportional spacing. Headings
and section labels use a small scale-aware bitmap raster with an anti-aliased
one-pixel edge fringe at scale 2x/3x. Long strings adapt to the available
container width rather than silently overflowing labels. We do NOT claim
native TrueType or Hebrew shaping yet.

**Rendering:** One owned off-screen GOP backbuffer plus an *optional* exact
history framebuffer. On each screen update the renderer compares actual bytes
in 16-row strips. It merges adjacent changed strips and sends at most 12
bounded partial GOP Blts. If more than half the screen changed, too many
rectangles are dirty, no history memory was available, or a partial firmware
Blt fails, the renderer falls back to one full-frame Blt. After a successful
presentation it updates the known-good buffer; after any failure it
invalidates that cache so no stale frame is mistaken for correct output.
A pixel-identical frame incurs **zero GOP Blt**. This is an exact comparison,
not a lossy hash. The second buffer is optional on memory-constrained UEFI.

**Animation:** The selected server nav indicator traverses four 70ms
nonblocking main-loop animation steps with deterministic cubic smoothstep.
Motion is disabled while multicast is active or TFTP sessions are busy, and
permanently reduced to instantaneous changes on firmware where a GUI frame
took more than 50ms. NO extra stall, timer callback, GPU/VRAM memory access,
or NIC interrupt work. Client workflow stages switch directly rather than
introduce a delay into disk authorization or packet handling. Decorative
movement never changes a disk/network decision.

**Truthfulness:** Screen sections render only their own selected content,
not overlapped hidden tables. Image catalogue can page all eight real items,
including on an 800x600 GOP mode; disk/volume selectors show all ten
accessible numbered choices. The immutable context footer still gets its
keys from the exact host-tested action policy, not independently duplicated
labels. Verification states remain separate from write/flush states.

**CI / readiness:** Native byte-for-byte damage tests at 800x600, 1280x800
and 1920x1080; bounded model and smoother tests; full EDK II x64 build;
QEMU GOP screenshots of client launcher, server source wizard, server cockpit
and real image catalog; network READY quorum negative control, and two-client
RAW+SPARSE SHA256-verified restored disk equality. This validates a
firmware prototype, not throughput or visual parity across all actual GPUs.
A physical 1/14/50-client field campaign with GUI-on/GUI-off transport timing
is still required.

## GOP QoS auto-degrade after measured slow frames

A frame over 50ms automatically disables the 4-step sidebar animation for
this boot. If the server is transmitting multicast under that condition, its
GOP view is capped at one redraw each 4s, ignoring frequent per-chunk
progress events. The client capture/restore progress similarly backs off from
1s to 4s, while disk writes, READY and NACK handling remain untouched.
Idle/fast firmware retains 1Hz telemetry and immediate keyboard navigation.
These are firmware-local latency guards, NOT performance claims about actual
NIC throughput. Full framebuffer recovery also occurs after every 16 render
requests because firmware text output can invalidate a pixel cache without
notifying GOP.

## PXE hard-freeze recovery + continuous graphical session (November 2026)

A physical PXE workstation displayed the four text options and then stopped
responding. This is **not** proven to be caused by the GOP firmware callback,
but the previous code called GOP allocation + Blt before accepting keyboard
input; a hung firmware Blt cannot safely be preempted from a single-threaded
UEFI application. The UI is now **opt-in with G** from the boot menu or from
any ordinary client wizard prompt. The default PXE path requires no GOP calls
and remains capable of choosing modes 1–4 and proceeding with disk clone.

The application now polls UEFI ConIn->ReadKeyStroke with short intervals
rather than blocking on WaitForKey events that may not be signalled by some
PXE / GOP firmware combinations. A 30-second idle diagnostic is available
in CLI. A missing keyboard remains a firmware limitation and cannot be fixed
by drawing a screen.

After explicit G selection, the UI owns the display: all application Print()
messages are **formatted into a bounded 24-entry in-memory diagnostic ring**
without forwarding to the underlying UEFI text console. The ring is replayed
only when the operator presses G a second time to **explicitly** return to
CLI. The server no longer force-closes its existing graphical session during
source->server handoff or when selecting the Network tab by D. Calibration C
is clearly disabled in the GUI until it has a fully nonblocking graphical
workflow; to calibrate, the operator explicitly presses G then C in console.

When an NVMe/SATA model/serial is missing, the GUI displays a RED blocked
W confirmation, and a read-only instruction to press G to inspect the real
firmware disk path; it can never authorize W while the GUI is still open.
The same rule applies even if the operator switches from text to graphics
at the confirmation step. It avoids exposing the old console suddenly while
maintaining original physical identification safety.

**Important physical limitation:** opt-in G still invokes firmware GOP and
could expose a buggy machine-specific GOP implementation. The current change
prevents *automatic* freezes but does not certify graphical usability on
that specific workstation until tested. A further hardware-led fallback
strategy, potentially a text-only or reduced-resolution GOP configuration,
will be required if G consistently blocks. No unattended 14-disk destructive
clone is authorized by this CI result.

## PXE physical hang regression gate (12 Nov 2026)

Field report: one station successfully executed PXE NBP and displayed the
four text operations, then became unresponsive before selecting a role.
Likely area: firmware GOP or keyboard interaction during automatic GUI draw;
**exact hardware cause is NOT yet proven**. The safety change therefore
prohibits even GOP LocateProtocol during PXE boot and requires explicit G
from a working text menu before any GOP allocation or Blt. Text-mode 1/2/3/4
selection remains the default, with a periodic keyboard-idle diagnostic.

Once the operator deliberately enters graphical mode, formatted Print() output
is held in a bounded diagnostic buffer and the firmware text console is not
repainted during normal scope transitions. G deliberately switches to text
and reveals the retained diagnostics. The source wizard is retained while
entering the server to prevent a momentary text flash. Physical controllers
with broken GOP may still hang *after deliberate G*; no users should enable
G en masse on 14 stations before hardware validation.

CI adds a live QEMU **role->verification same-framebuffer continuity** capture,
which requires distinct violet GOP screens before any G-to-console handoff.
QEMU sparse mode requires successful source preflight, actual READY quorum,
completed writes and exact SHA-256 equality of both disks. Sparse SHA failure
now emits tagged structural/payload/EOF diagnostics before refusing to send.
Never downgrade a sparse verification failure to FAST merely to get a green
CI result: inspect the cause first.
