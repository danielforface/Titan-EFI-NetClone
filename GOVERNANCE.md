# Governance and maintainer control

**TITAN EFI NETCLONE is founder-maintained.** The sole authoritative repository maintainer is [@danielforface](https://github.com/danielforface). Architecture, release decisions, licensing, rights grants, public communications and final merges require the owner's approval.

Opening an issue, making a contribution, being named in credits, sponsoring the project, or reviewing code does **not** create governance rights, ownership, a partnership or permission to commercialize software.

## Branches and releases

- `main` is the presentation/default branch and currently holds a historical/bootstrap implementation. It should not be represented as the latest released firmware.
- `engineering/network-reliability-001` is the active engineering integration branch and remains under [Draft PR #1](https://github.com/danielforface/Titan-EFI-NetClone/pull/1) until separate release qualification and owner approval.
- Large firmware changes and documentation changes should be reviewed separately. **Never auto-merge an active engineering Draft.**
- A release candidate must pass Windows, Ubuntu, EDK II x64, QEMU/OVMF RAW/Sparse/Unicast disk-SHA checks and the relevant new negative tests. Hardware-specific release claims require **physical** certification as well.
- Only the owner or a reviewer explicitly authorized for that release may publish an official binary, checksum or tag.

## Reviews and protections

The [.github/CODEOWNERS](.github/CODEOWNERS) file routes review ownership, but **does not itself enforce branch protection**. Configure a GitHub ruleset on `main` with review requirements, deletion/force-push restrictions and appropriate required status checks. Keep the final merge decision with the owner.

## Rights and conduct

Code access does not create a software license; see [LICENSE](LICENSE). External code can be merged only after relevant written rights are agreed. Security reports belong to [the private reporting process](.github/SECURITY.md). Participants follow [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md).
