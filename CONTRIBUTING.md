# Contributing to TITAN EFI NETCLONE

We welcome reproducible bug reports, careful technical discussions and scoped design proposals. See [governance](GOVERNANCE.md), [license](LICENSE) and [security](.github/SECURITY.md).

> [!IMPORTANT]
> This is a **source-available, all-rights-reserved** project, **not** an open-source contribution model. Reading the code does not give you a license to copy or redistribute it. Code changes are accepted **only with maintainer approval and a separate agreed rights grant before merge**. Merely opening a PR is not a copyright transfer or an unrestricted commercial license.

## Participation

- **Bugs:** use the structured [bug-report template](.github/ISSUE_TEMPLATE/bug_report.yml). Include exact commit/EFI SHA, firmware and network context, synthetic reproduction, sanitized logs and expected vs. observed behavior.
- **Design proposals:** use the [proposal template](.github/ISSUE_TEMPLATE/feature_request.yml); explain performance, complexity, correctness and test trade-offs.
- **Security:** do not publish exploitable details. Use the private path in [SECURITY.md](.github/SECURITY.md).
- **Code:** discuss scope in an issue **first**. Do not assume an unsolicited PR will be reviewed or merged.

## Quality bar

1. **No silent data loss.** Missing chunks, early EOF, bad length, overflow, failed Block I/O and Flush are errors; never silently skip corrupted bytes.
2. **Every destructive operation is explicit.** Preserve physical disk identity, authorization and source/destination checks. Treat implicit defaults as unsafe.
3. **Firmware resource ownership is explicit.** An event, UDP4 child, outstanding TX token, buffer and Block I/O operation must have a bounded lifetime and cleanup path.
4. **Stream compatibility is explicit.** When changing a wire format, version it and test old/mixed client/server pairings.
5. **Negative tests are required.** Successful transfer alone is insufficient: exercise abort, missing grant, reordered packets, backpressure, malformed Sparse and limited RAM.
6. **Evidence ties to SHA.** Include Windows and Ubuntu host tests, EDK II x64 build and QEMU/OVMF disk-content checks, plus physical hardware only if genuinely performed.
7. **Metrics are specific.** Distinguish useful data, repair traffic, receiver disk writes, Flush and cryptographic readback. Do not call NACK count a packet-loss rate.
8. **No sensitive materials.** Remove credentials, raw employee data, machine serials, MAC inventories, production disk contents and unapproved images before uploading logs or screenshots.

## Proposed code change workflow

1. Open an issue with a failure model, design boundary and test plan.
2. Wait for the maintainer's explicit approval.
3. For code incorporation, agree an appropriate **written contributor license/rights agreement separately** before merge; obtain legal review where necessary.
4. Open a narrow PR using the [review template](.github/pull_request_template.md).
5. Add the exact HEAD SHA, CI URLs, data-integrity tests and fail-closed scenarios.
6. The owner decides if and when to merge; the production/source branch is not changed automatically.

**IP provenance:** Contributors retain their copyrights unless an agreement says otherwise. Do not contribute third-party code without authority to license it to this project. No project-wide license grant is implied by a README, issue conversation, or PR.
