<div align="center">

**Read in:** English · [עברית](README.he.md)

<img src="assets/titan-banner.svg" alt="TITAN EFI NETCLONE — native UEFI imaging and PXE fleet orchestration" width="100%"/>

**Bare-metal disk imaging and network deployment, before the operating system boots.**

![UEFI x64](https://img.shields.io/badge/UEFI-x64-174560?style=flat-square)
![Engineering preview](https://img.shields.io/badge/Stage-Engineering%20Preview-dca04f?style=flat-square)
[![License](https://img.shields.io/badge/License-Source--Available%20%7C%20All%20Rights%20Reserved-3b7778?style=flat-square)](LICENSE)
[![Engineering CI](https://github.com/danielforface/Titan-EFI-NetClone/actions/workflows/netclone-ci.yml/badge.svg?branch=engineering/network-reliability-001)](https://github.com/danielforface/Titan-EFI-NetClone/actions/workflows/netclone-ci.yml)

[TITAN NEXT](docs/NEXT.md) · [Architecture](docs/ARCHITECTURE.md) · [Validation](docs/VALIDATION.md) · [Roadmap](docs/ROADMAP.md) · [Safety](docs/OPERATOR-SAFETY.md) · [Contributing](CONTRIBUTING.md)
</div>

---

> [!CAUTION]
> **Destructive operations / engineering preview.** TITAN can overwrite an entire physical disk. There is **no certification for unattended production use**. Run only with disposable media whose identity is confirmed. QEMU success is not proof of hardware stability, throughput, or universal recoverability.

## The idea

TITAN moves disk imaging, PXE boot services and receiver coordination into a **single x86-64 UEFI application**. Its operating model does not depend on a Windows or Linux host for its native EFI server mode. The objective is a lean, observable and highly resilient platform for imaging a workstation and restoring an isolated fleet.

### Four operator modes

| Mode | Role | Purpose |
|:---|:---|:---|
| **01 / CAPTURE** | Offline source | Create a disk image from a selected physical drive |
| **02 / RESTORE** | Offline target | Restore a local RAW / Sparse image to a selected destination |
| **03 / RECEIVE** | PXE client | Receive image data and commit it to the authorized disk |
| **04 / CONTROL** | UEFI server | Provide DHCP/TFTP PXE boot and multicast/unicast image delivery |

### Engineering capabilities in the active development branch

- **Disk identity:** NVMe model/serial, capacity, firmware device paths and utilization where interpretable.
- **Explicit destructive authorization:** target disk selection and operator write confirmation.
- **Integrated PXE:** UEFI-hosted DHCP/TFTP and client READY coordination.
- **Adaptive delivery:** single-client unicast; multi-receiver multicast; pacing, NACK repair and receiver feedback.
- **Receiver admission:** READY v3 individual transfer grant; stations arriving after a cohort is frozen **wait for the next wave**.
- **Memory pipelines:** bounded source buffers, cooperative read-ahead and retransmission cache with allocation fallback.
- **Verification controls:** FAST avoids optional SHA verification; VERIFY enables integrity checks where supported. Structural and disk-bounds checks remain mandatory.
- **Cockpit:** operator-facing UEFI graphics with an explicit CLI fallback and streaming diagnostics.

> [!NOTE]
> **Default branch vs. development:** `main` currently retains a bootstrap code baseline. Most advanced functionality above is under active work in [Draft PR #1](https://github.com/danielforface/Titan-EFI-NetClone/pull/1), not a production release. Consult [project status](docs/PROJECT-STATUS.md) before describing a capability as released.

## TITAN NEXT — independent research track

The long-term engine is now separated from the field engineering line. NEXT
implements an indexed exact image, native Reed–Solomon repair, bounded
parallel capture and a durable receiver journal. The file-only laboratory
uses independent UDP receive workers and verifies every target against the
source. In a synthetic localhost run, 27 healthy receivers completed the
primary stream and one completed indexed unicast repairs; all 28 matched
SHA-256. This is **not** physical UEFI deployment or a released replacement.

[Explore NEXT source, tests and roadmap →](docs/NEXT.md)

## Screenshots from the test environment

The following are **actual GOP framebuffer captures from CI #182 / QEMU + OVMF**, reduced for display. They document an earlier tested interface—not a claimed production installation or a guarantee of the current screen layout.

<table>
<tr>
<td width="50%"><img src="assets/screenshots/ci182-server-operations.png" alt="TITAN UEFI server operations cockpit in QEMU" width="100%"/></td>
<td width="50%"><img src="assets/screenshots/ci182-client-verification.png" alt="TITAN UEFI client verification view in QEMU" width="100%"/></td>
</tr>
<tr><td align="center"><b>Server / Operations Cockpit</b></td><td align="center"><b>Client / Verification</b></td></tr>
</table>

## Technical overview

```text
      +----------------------+        ISOLATED PXE LAN
      |  UEFI CONTROL NODE   |--- DHCP/TFTP / EFI boot ------+
      |                      |                               |
      |  Source disk/image   |<-- READY / receiver feedback--|---- Clients
      |  RAM source staging  |---- DATA / ZERO / EOF -------->|    UEFI Block I/O
      |  NACK repair cache   |<-- NACK / write progress ------|    target disks
      +----------------------+                               |
                 |              +----------------------------+
                 +------------->| NEXT WAVE queue: late PXE arrivals
                                +----------------------------+
```

Primary image transport uses UDP port **9000** and multicast group **239.0.0.1** for a frozen fleet cohort. The lab server currently uses **192.168.10.1/24**. Repair traffic and READY control are handled separately. **A DHCP lease is not a disk-write authorization.** Grant, image length, receiver state and disk confirmation are separate gates. See [architecture](docs/ARCHITECTURE.md).

**Late-client behavior today:** PXE services can continue while a transfer is running; late stations can appear as **WAITING / NEXT WAVE**. Independent per-client random-access catch-up during that same transmission is **not yet implemented**.

## Obtain and test a build

1. Read [operator safety](docs/OPERATOR-SAFETY.md) and use only disposable target drives.
2. Check the **exact branch SHA** and its [GitHub Actions run](https://github.com/danielforface/Titan-EFI-NetClone/actions).
3. Use the signed-off **CI build artifact from that same run**—not the old tracked `NetCloneApp.efi` on `main`. **CI-built does not mean cryptographically signed**.
4. Deploy `BOOTX64.EFI` at `EFI/BOOT/BOOTX64.EFI` on compatible FAT32 media or via UEFI PXE; keep server/client protocol versions aligned.
5. Start with [QEMU/OVMF virtual-lab validation](virtual_lab/README.md); on physical hardware stop at disk selection unless the target is disposable.

**Evidence snapshot (2026-11-12):** [CI #196](https://github.com/danielforface/Titan-EFI-NetClone/actions/runs/43229450054) passed Windows, Ubuntu, EDK II and QEMU RAW/Sparse/Unicast end-to-end tests with target SHA-256 equality and Flush acknowledgments. A previous QEMU Sparse preflight error was intermittent; success on rerun is not proof of full firmware reliability. Hardware throughput, late catch-up and 14–50-station operation remain **unqualified**.

## Repository navigation

| Location | Responsibility |
|:---|:---|
| [`next/`](next/) | Independent NEXT research engine and file-only validation |
| [`NetClonePkg/`](NetClonePkg/) | EDK II native UEFI implementation |
| [`server/`](server/) | Optional Windows/Python server helpers |
| [`virtual_lab/`](virtual_lab/) | QEMU/OVMF orchestration and reproducible test output |
| [`docs/`](docs/) | Architecture, field safety, validation, development roadmap |
| [`.github/`](.github/) | CI, CODEOWNERS, review/issue templates and security policy |

## Source availability and governance

**Public repository ≠ open-source license.** TITAN is published for inspection and engineering discussion under **All Rights Reserved**, subject to GitHub's Terms of Service and applicable law. No general rights to run, reproduce, redistribute, commercialize, sublicense or create derivative works are granted. See [LICENSE](LICENSE) and [NOTICE.md](NOTICE.md). In particular, public GitHub visibility does not prevent others from viewing or forking the repository through GitHub.

External code contributions require maintainer review and separate agreed contributor rights **before merge**. See [CONTRIBUTING.md](CONTRIBUTING.md), [GOVERNANCE.md](GOVERNANCE.md) and [SECURITY.md](.github/SECURITY.md).

---

<div align="center"><sub>© 2026 <a href="https://github.com/danielforface">@danielforface</a> · TITAN EFI NETCLONE · Design for safety, measure everything.</sub></div>
