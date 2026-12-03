# Public visibility: mandatory preflight

The repository is public as of 3 December 2026. This checklist is now an ongoing **post-publication audit**; visibility alone does not prove any of the security checks below were performed. Prioritize historical exposure review and remediation.

- [ ] Search **all commit history, other branches, PRs, Actions logs and artifacts**, not only `main`, for secrets, credentials, live disk images, unredacted machine IDs, internal hostnames and personal data.
- [ ] Run a history-aware secret scan (for example `gitleaks git --redact`) and manually review old EFI binaries, test fixtures, screenshots and logs.
- [ ] **Revoke/rotate any exposed secrets**; removing them from current files is not enough.
- [ ] Review third-party licensing, trademarks, GPL/EDK II dependencies and source attribution; preserve required third-party notices.
- [ ] Obtain legal review of the All Rights Reserved notice and planned contributor agreement if strict commercial enforcement is important.
- [ ] Confirm the gallery shows synthetic **QEMU test images**, not private physical hardware metadata.
- [ ] Keep Draft PR #1 open; do not accidentally merge an unqualified development branch into `main`.
- [ ] Add real private vulnerability reporting or an agreed private contact.
- [ ] Configure owner review, branch ruleset and restriction of force-push/deletion.
- [x] Owner switched visibility to public.
- [ ] Recheck the readme/badges, Actions history, security policies and branch rules.

**Important:** public GitHub repositories can be viewed and forked under GitHub's terms even when all software rights are otherwise reserved. Making source public is irreversible as a secrecy decision: third parties can keep previously fetched clones.
