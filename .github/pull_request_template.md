## Approved issue and scope

<!-- Link the approved discussion issue. Unsolicited code patches may be declined. -->

## Engineering invariant

- Which forbidden state is prevented (unauthorized target, missing chunk, bad EOF, stalled TX, overflow)?
- Firmware resource ownership and cleanup:
- Backpressure / memory limits / timeout rules:
- On-wire compatibility and versioning:

## Required evidence

- Exact commit SHA and EFI SHA-256:
- Windows tests:
- Ubuntu tests:
- EDK II UEFI x64:
- QEMU OVMF RAW/Sparse/Unicast target SHA + Flush:
- Negative tests:
- Hardware test if performed (topology, synthetic data, transfer rate):

## Review checklist

- [ ] No credentials, private serials, raw user images or sensitive logs
- [ ] Disk-identity and operator authorization gates remain intact
- [ ] Errors fail closed; truncated data and malformed EOF cannot be called success
- [ ] Every outstanding EFI resource and async operation has bounded cleanup
- [ ] Reported verification properties match the tests actually executed
- [ ] Documentation, changelog and interface changes are scoped correctly
- [ ] Third-party material and licensing provenance reviewed
- [ ] I have read [CONTRIBUTING.md](../CONTRIBUTING.md) and understand that a separate rights agreement is required before outside code is merged

> A proposed PR is not a copyright transfer or an open-source licensing grant. The owner retains final merge and release authority.
