# TITAN Fleet Identity v1 — 14 laboratory PCs

## What the operator sees

In network receiver mode **[3]**, after choosing verification/storage policy,
but **BEFORE choosing and authorizing a destructive target disk**, type the
unique Windows PC hostname such as \`LAB-01\`. Hostnames use only A-Z, digits
and hyphens (1..15 characters, must include a letter, no leading/trailing
hyphen). The GUI shows the typed name. For 14 PCs use \`LAB-01\` to
\`LAB-14\`. Names are not generated from DHCP IPs or clone completion order.

The server shows **hostname alongside IP** in its live console and GOP fleet
table. It refuses to admit a receiver without a registered unique hostname,
and refuses a duplicate active hostname. Late PXE arrivals may register
their own name and wait for the next wave; a frozen active cohort is not
silently mutated.

## Provisioning architecture

UEFI has no production-qualified writable NTFS implementation in this
project. Therefore the server **never sends a script** and the client never
blindly writes into an NTFS registry hive.

The new clean Windows **SOURCE** must have the fixed PowerShell SYSTEM
startup task installed **BEFORE you capture the new image**. Install via:

\`\`\`powershell
# In elevated Windows PowerShell 5.1, on clean SOURCE
cd path\to\Titan-EFI-NetClone\windows\provisioning
powershell.exe -ExecutionPolicy Bypass -File .\Install-TitanProvisioning.ps1
Get-ScheduledTask -TaskName TitanNetClone-ApplyIdentity
\`\`\`

Then capture the whole disk image as normal. All clones now contain this
identical, protected fixed startup agent. No install is required on each
client individually.

The UEFI client sends **two distinct UDP/9002 messages** to the server:
- Existing READY: exact 8 bytes \`NCRD\` / version 3, unchanged.
- New identity: exact 24 bytes \`NCNM\` / version 1 / 16-byte padded
  validated ASCII hostname, repeated alongside the READY heartbeat.

The server associates the name with **the packet's source IPv4 address**,
prevents duplicates, and requires named readiness to admit the station
to the frozen cohort. All packet fields are length-checked. This is for
a trusted isolated physical LAN: **there is NO cryptographic authentication
of the UDP identity message in v1**.

Before a new destructive restore, the UEFI client **deletes any stale
TitanNetCloneJob** from its motherboard's UEFI NVRAM. If clearing fails,
it refuses authorization for the managed restore. After an exactly sized,
successfully flushed restore, it writes a **28-byte** validated *typed data
record*, not executable code, into firmware variable:
\`TitanNetCloneJob\` under vendor namespace
\`{E0FA8D33-7B2A-4A9F-9E63-ED213A6A5F16}\`.
Format = [BE32 NCNM][BE32 version=1][16-byte hostname][BE32 CRC32].
CRC detects accidental corruption, not forgery.

On **Windows first startup**, the preinstalled task runs as SYSTEM, enables
SeSystemEnvironmentPrivilege, reads and checks the variable, refuses
a malformed name or a domain-joined computer, then invokes Windows'
\`Rename-Computer -NewName ... -Force\` and restarts Windows.
On the NEXT Windows startup, after the actual name is in effect, it
deletes the firmware job and records completion in
\`C:\ProgramData\TitanNetClone\Provisioning.log\`.

**UEFI prints PROVISION_JOB_STAGED, not RENAME_COMPLETE.**
Only Windows' own log and observed hostname can confirm the rename.
If firmware refuses creation/access of custom NVRAM variables, provisioning
fails closed and the operator must handle the naming through Windows.
No firmware writes to GPT/BCD/ESP/NTFS are made by this feature.

## Verification before and after deployment

1. GreenGuard is removed as intended by operator; reboot clean SOURCE and
   verify native Windows boot.
2. Install Windows source agent as above and check startup task presence.
3. Capture the *new* clean image. The old protected GreenGuard image is not
   suitable for this rollout.
4. Test **one disposable target**: boot [3], enter \`LAB-01\`, select correct
   disk, authorize W, wait for **CLONING COMPLETE** and
   **PROVISION_JOB_STAGED**. Neither means Windows boot success.
5. Reboot into Windows; verify the rename is requested/applied and after
   Windows' own reboot \`hostname\` returns \`LAB-01\` and log says
   \`APPLIED_AND_CLEARED\`.
6. Only after that, proceed to remaining 13 targets.
7. Inspect server cockpit: 14 unique hostnames bound to real receiver
   source IPs, no duplicate; choose Required=14 for simultaneous cohort
   or smaller groups if testing progressively.
8. Separate reported clone data verification, Windows boot and hostname
   changes. The server's FLUSHED status is not an OS hostname receipt.

## Operational limitations / v2 roadmap

- No unauthenticated arbitrary command execution. Future actions need a
  versioned **typed** action registry with explicit local implementations.
- Only WORKGROUP clients are supported by the initial Windows agent.
  Domain-joined computers need a separate centrally authorized rename
  workflow and must not be renamed without domain credentials.
- Supported firmware must permit runtime nonvolatile UEFI vendor variables
  and Windows must boot in UEFI mode; the exact platform combination
  requires physical validation.
- No PXE-scale physical test is implied by passing QEMU. The QEMU test has
  disposable non-Windows disks; it can validate the frame/UEFI staging but
  cannot execute the Windows agent on a real restored Windows installation.
- Real field confirmation must verify Windows task log and name. No
  auto-reboot is triggered from TITAN EFI on clone completion.
- Windows OS imaging may have additional machine identity requirements
  (e.g., Sysprep/generalize, Windows activation, domain enrollment) beyond
  computer name; this operation does not claim to solve them.

References: Microsoft PowerShell Rename-Computer and Win32
GetFirmwareEnvironmentVariableExW documentation.
