# Security policy

**Current support status:** engineering preview. No release is certified for unattended production use and no security patch SLA is promised.

## How to report privately

**Do not post exploits or exploitable firmware/PXE/disk-write defects in public Issues or PRs.**

Prefer **GitHub → Security → Advisories → Report a vulnerability** when private vulnerability reporting is enabled for this repository. Otherwise, seek a **private** contact channel through [the repository maintainer's profile](https://github.com/danielforface), and request secure instructions before sharing the details. No email address is assumed or invented here.

Reports should include only necessary sanitized material: exact SHA and EFI hash, target firmware/NIC type, reproducible test setup, impact, controlled proof-of-concept, and suggested mitigation. Never attach a real user disk image, unredacted serial, password, or corporate network inventory.

## Security boundaries

- Use the PXE/DHCP server on an **isolated test VLAN/switch**, not a campus/corporate network.
- A DHCP lease or multicast packet does **not** authorize writing to a disk. Destination confirmation, READY v3 grant and exact length are separate.
- READY/transfer grants are **not cryptographically authenticated**. Sender-authenticated manifests remain on the roadmap.
- FAST means optional SHA/readback is skipped; structural checks and disk bounds must still be enforced.
- `Flush` is not proof of full readback identity. A complete validation report must distinguish the checks performed.
- Do not expose CI or source-image files that contain real-world private material.

Follow coordinated disclosure: allow the maintainer to investigate and privately stage a correction before details are widely distributed. There is no bounty program or guaranteed response time. This policy does not modify [LICENSE](../LICENSE).
