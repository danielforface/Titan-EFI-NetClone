# Public visibility: mandatory preflight

The repository owner must review this before choosing **Settings → Danger Zone → Change repository visibility → Public**.

- [ ] Search **all commit history, other branches, PRs, Actions logs and artifacts**, not only `main`, for secrets, credentials, live disk images, unredacted machine IDs, internal hostnames and personal data.
- [ ] Run a history-aware secret scan (for example `gitleaks git --redact`) and manually review old EFI binaries, test fixtures, screenshots and logs.
- [ ] **Revoke/rotate any exposed secrets**; removing them from current files is not enough.
- [ ] Review third-party licensing, trademarks, GPL/EDK II dependencies and source attribution; preserve required third-party notices.
- [ ] Obtain legal review of the All Rights Reserved notice and planned contributor agreement if strict commercial enforcement is important.
- [ ] Confirm the gallery shows synthetic **QEMU test images**, not private physical hardware metadata.
- [ ] Keep Draft PR #1 open; do not accidentally merge an unqualified development branch into `main`.
- [ ] Add real private vulnerability reporting or an agreed private contact.
- [ ] Configure owner review, branch ruleset and restriction of force-push/deletion.
- [ ] Switch visibility manually, then recheck the readme/badges, Actions history, security policies and branch rules.

**Important:** public GitHub repositories can be viewed and forked under GitHub's terms even when all software rights are otherwise reserved. Making source public is irreversible as a secrecy decision: third parties can keep previously fetched clones.
