# TITAN Recovery / Throughput Engineering — 27 Receivers

Draft PR #1 only. Do not merge or replace the running classroom firmware.

## Evidence
On November 27 a physical server image displayed REAL TX = 282 KiB/s,
NACK REQUESTS = 21,294,033. After about 20h, the 27 stations reportedly
had similar progress. Four 1460-byte payloads every 20000us gives a
nominal 285.16 KiB/s. This strongly matches the firmware governor
20ms / burst-four clamp, but does not prove WHY it clamped.
Previous 28-client classroom was stable with the older field-proven EFI.

## Architecture implemented
1. Receiver-keyed selective-NACK phase jitter from 0 to 38ms; repeat
   burst jitter is bounded. Every missing sequence remains repairable.
2. Server NACK control servicing uses both 16-item and 2000us budgets,
   while preserving at least one service opportunity per call.
   One blocking firmware call can still exceed this cooperative budget.
3. Distinct receivers requesting the same cached sequence within 125ms
   trigger a shared repair after the first two individual unicasts.
   Rejected multicast retries fall back to unicast. Repeated requests
   remain eligible after the brief suppression window expires.
4. Governor classifies repeated requests for the SAME missing sequence
   separately from genuinely NEW loss. Real RAM pressure and stale
   reports still force fail-safe backoff. Complete fresh receiver
   feedback is required for sustained acceleration.
5. Mandatory replay-window guard stops new transmissions before the
   oldest missing sequence falls out of the 8192-frame cache (1024
   reserved slots). While holding it continues control and NACK repairs.
   A 120s no-progress situation aborts fail-closed, without reporting
   false successful cloning. NO on-disk resume is implemented.
6. TX resource capacity up to 64 event tokens, but ACTIVE window starts
   at four, grows on observed terminal EFI callbacks, and shrinks on
   EFI_NOT_READY. Buffer memory is released only after terminal
   completion and EFI event callback. Allocation can degrade safely
   to fewer events; minimal allocation failure retains the serial path.
7. The streaming GUI now shows delay, burst, fresh/stale receiver reports,
   NACK/s and cache misses. Pressing G during a send can switch to the
   causal console without interrupting the disk transfer.
   Diagnostic logs include NET_PERF_5S, NET_CAUSAL_5S,
   NET_CAUSAL_DETAIL_5S, NET_REPAIR_5S and REPLAY_WINDOW_HOLD/ABORT.

## Regression evidence required
Native Linux and Windows: selective-jitter, 27-peer repeated-gap
deduplication, 3-peer group-repair quorum and fallback, rolling-cache
no-eviction, adaptive TX windows, mock EFI callback/ownership,
source-image integrity and GUI keyboard contracts.
EDK II X64 RELEASE build.
QEMU/OVMF RAW 2-client, SPARSE 2-client, and single-client UNICAST:
byte-exact source/destination restoration and disk flush.
Do not confuse emulator speed or modeled pacer ceiling with measured
physical 1Gbps throughput.

## Field rollout
Keep the old 28-station-proven EFI and logs. Do not interrupt or
replace the firmware of the current 20-hour classroom; the new code
cannot change an already-running transfer and there is no safe resume.
Test the new candidate on an expendable disk: one receiver, then two,
then a small fleet, and finally 27/28 stations only after verified
disk writes and physically measured Goodput improvements. Prefer
VERIFY/readback on validation disks. FAST/NO-SHA merely confirms
structural and disk flush contracts, not bytewise SHA identity.
Rollback immediately on undrained TX, missing completion, repeated
cache misses, or any failed receiver. No merge before field sign-off.

## Remaining limitations
No physical NIC saturation benchmark yet. Grouped repairs on heterogeneous
UEFI network stacks and the 27-client cohort require field qualification.
An unrepairable cache miss beyond the protected window cannot be silently
ignored. Receiver disk performance, negotiated PHY speeds and switch
forwarding still require measurements before claiming maximum Goodput.
