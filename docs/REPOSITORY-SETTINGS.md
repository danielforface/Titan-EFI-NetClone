# GitHub settings for TITAN

The current GitHub connector used for writing code **cannot change visibility, repository About metadata, security settings or branch protection**. These must be configured in GitHub by the owner.

## About (repository homepage, pencil icon)

**Description:** UEFI-native disk imaging and PXE fleet deployment. Adaptive multicast/unicast, firmware-side recovery and a safety-first operator cockpit. Source-available engineering preview.

**Topics:** `uefi`, `edk2`, `pxe`, `bare-metal`, `disk-imaging`, `nvme`, `multicast`, `firmware`, `systems-programming`.

**Website:** leave blank until there is an official project site.

## Settings

- **Rules → Rulesets:** protect `main`, require PR review / CODEOWNERS approval, block force-push and branch deletion, and require relevant CI when the checks are configured. CODEOWNERS alone does not enforce approval.
- **Actions:** least-privilege workflow tokens, no secrets available to untrusted external-fork PR jobs, review permissions on first-time contributors.
- **Security / Code security:** enable secret scanning, push protection and private vulnerability reporting if available.
- **General → Pull Requests:** keep auto-merge disabled for the engineering Draft PR until deliberately approved.
- **Visibility:** public as of 3 December 2026. Complete the outstanding [publication audit](PUBLICATION-CHECKLIST.md); do not assume historical content is sanitized.
- **Actions artifacts:** use 1-day retention and capped synthetic packet samples on failures, text reports for evidence, no customer data or disk images. NEXT CI publishes a compact job summary and, only after successful capture qualification, a small EFI candidate with a synthetic JSON report and SHA-256 checksums.

[GitHub's official instructions](https://docs.github.com/en/repositories/managing-your-repositorys-settings-and-features/managing-repository-settings/setting-repository-visibility).
