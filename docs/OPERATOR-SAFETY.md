# Operator safety · do not skip

> [!CAUTION]
> TITAN can **irreversibly erase an entire physical storage device**. Do not test against valuable data or a production workstation.

1. Use an isolated switch/VLAN; prevent competing DHCP services and unauthorized clients.
2. Use a **matched server/client EFI build** from a completed CI run; verify the file checksum and READY protocol version.
3. Image the source drive to separate backup storage; inspect the full multipart set.
4. Identify every target by model, serial, capacity **and UEFI hardware path**. Never use disk index/size alone.
5. Disconnect unrelated drives. If source and destination might be the same device, **abort**.
6. Only confirm `W` on a disposable drive. Never bypass safety prompts.
7. Prefer VERIFY/readback if correctness is important; FAST does **not** mean SHA verification.
8. Track packet counts, useful data, NACK rate, receiver RAM and actual committed bytes instead of interpreting percentages alone.
9. A client that arrived after the current cohort began must remain WAITING until a separate grant. DHCP and Multicast membership are not proof of admission.
10. Start with **one disposable client**. Scale up only when hardware proofs justify it.

## Fault response

If a write fails, image size mismatches, EOF is malformed, identity changes, the program stalls, or NACK repair stops forward progress, stop the experiment. Do not assume the destination is intact. Preserve redacted client/server logs, CI run, SHA and exact steps.

**UEFI limitations:** firmware GOP, UDP4, FAT and Block I/O behavior may differ significantly between machines. Even a complete QEMU SHA check cannot prove behavior under real power loss or on unknown devices.

Never publish real disk images, private device serials, MAC inventories, staff data or credentials. Use [SECURITY.md](../.github/SECURITY.md) for sensitive vulnerabilities.
