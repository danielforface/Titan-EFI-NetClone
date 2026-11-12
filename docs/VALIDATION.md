# Validation and qualification

TITAN treats data correctness as a set of **explicitly evidenced properties**. A green badge or UI percentage cannot replace target-disk readback.

| Gate | Evidence required |
|:---|:---|
| Windows host tests | Protocol, framing, bounds, corruption and recovery contracts |
| Ubuntu host tests | Cross-platform protocol safety, native C guards |
| EDK II | Real x64 UEFI application build, not only simulated code |
| QEMU + OVMF | Successful boot; RAW, Sparse and single-client Unicast end-to-end transfers |
| Integrity | Independent SHA-256 of the restored **virtual target disk** equals intended content; Flush is acknowledged |
| Physical deployment | Separate prospective firmware/NIC/SSD qualification—not yet complete |

**Last verified sample:** [CI #196](https://github.com/danielforface/Titan-EFI-NetClone/actions/runs/43229450054), SHA `1da71efb...`, 4/4 gates. Synthetic test disk sizes are small (~24MiB). This does not demonstrate real-world 512GB speed or 50-client resilience.

## Field benchmark contract

Publish: sender/client HEAD and EFI SHA; physical network topology and negotiated link speed; drive/NIC/UEFI model with sensitive identifiers redacted; RAW/Sparse and logical byte count; FAST/VERIFY policy; useful payload MiB/s; retransmission MiB/s; NACK/s and cache misses; RAM pressure; source read latency; physical committed-write MiB/s; Flush result and target readback when applicable.

**NACK count is not Ethernet packet loss rate.** Duplicate repair requests inflate it. A QEMU transfer speed is not a physical-wire benchmark.

## Mandatory negative cases

Malformed/early EOF, mismatched byte count, truncated multipart file, extra Sparse data, missing READY grant, incorrect target size, failed writes/Flush, stalled transfer, stale PXE client and exhausted repair cache must all **fail closed**. Never skip bytes to paper over a bad source.

Always match the **EFI binary to its CI HEAD**. Do not distribute the bootstrap `NetCloneApp.efi` from `main` as if it is the current feature build.
