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
- **Danger Zone → Change repository visibility:** only after the [publication checklist](PUBLICATION-CHECKLIST.md) is complete, change to **Public** and accept GitHub's warnings.

[GitHub's official instructions](https://docs.github.com/en/repositories/managing-your-repositorys-settings-and-features/managing-repository-settings/setting-repository-visibility).
