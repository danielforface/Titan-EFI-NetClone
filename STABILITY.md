# NetClone Stability & Safety Method (UEFI Server + Client)

This document is a developer-facing method for making NetClone stable, predictable, and safe.

NetClone is running inside UEFI (single-threaded firmware environment). That means:
- There is no OS scheduler to “save us” if we block.
- Drivers can be fragile across vendors; resource leaks that an OS would tolerate can break firmware quickly.
- Stability comes from explicit state machines, strict invariants, hard timeouts, and fail-closed behavior.

---

## 1) Stability goals (what “safe” means)

**Server safety goals**
- Never hang forever: every poll/send/receive has a bounded time.
- Never leak firmware resources: every created child/event must be destroyed/closed.
- Never run blind: if the NACK/control channel is down, do not stream.
- Never enter an unstable send rate: keep within a bounded “safe envelope” and back off hard on warning signals.

**Client safety goals**
- Never corrupt disk: never resync forward, never write out-of-order data.
- Never write outside disk bounds: enforce `BytesScheduled + DiskOffset + ThisSize <= DiskTotalBytes`.
- Never continue on overflow conditions: abort if buffers overflow or disk writes fail.
- Never run without progress: detect “no progress” states and abort cleanly.

---

## 2) Core design: explicit state machine (server)

Even if UI is simple, the implementation must behave like a state machine:

- **IDLE**: PXE server running, nothing streaming.
- **CALIBRATING**: send header-only calibration packets, measure NACK behavior.
- **TRANSITION**: stop calibration, flush control traffic, short settle delay.
- **STREAMING**: real image packets + repairs.
- **DRAINING**: stop sending new data, service NACKs for a bounded time.
- **DONE / ABORTED**: return to IDLE with a clear status.

Critical rule: every state has **entry actions**, **exit actions**, and **timeouts**.

---

## 3) What caused “Start after calibrate” instability

UEFI UDP4 uses a Service Binding model: every `CreateChild()` allocates firmware resources.

If we only call `Udp4->Configure(NULL)` but never `DestroyChild()`, then each “send once / calibrate / send again” cycle leaks a UDP4 child. On some firmwares you will get:
- starts that don’t run,
- random failures opening sockets,
- or a complete network stack stall.

Fix approach:
- Every time we open a UDP4 child, we must eventually call `DestroyChild()` on the same controller’s `gEfiUdp4ServiceBindingProtocolGuid`.
- Same for events: always `CloseEvent()`.

---

## 4) Safe envelope: constants + how to calculate them

A stable sender must be bounded by constants, not only “adaptive” logic.

### 4.1 Sender envelope constants (recommended)

- `MIN_DELAY_US = 5`
- `MAX_DELAY_US = 20000` (20ms)
- `MIN_BURST = 4`
- `MAX_BURST = 16` (hard cap for stability)

Those are not “performance” constants; they are **stability guards**.

### 4.2 Storm detection thresholds (signal-based)

Use a short window (ex: 250ms or 500ms) and compute deltas:
- `dNackRx = NackRx(now) - NackRx(prev)`
- `dRetxFail = NackRetxFail(now) - NackRetxFail(prev)`
- `dMiss = NackCacheMiss(now) - NackCacheMiss(prev)`

Define thresholds:
- **Hard fault**: `dRetxFail > 0` in the window ⇒ immediately back off (increase delay, reduce burst). If it repeats N times, abort.
- **Storm**: `dNackRx` above a high threshold (network unstable) ⇒ back off + temporary pause sending new data.
- **Ineffective repair**: `dMiss` grows fast ⇒ cache window too small or seq mismatch ⇒ treat as unsafe and slow/pause.

Why deltas instead of absolute values?
- Absolute counters only grow; deltas tell you what is happening *now*.

### 4.3 Backoff strategy (must be monotonic and bounded)

A stable controller is simple:

- If **any** `dRetxFail > 0` ⇒ `DelayUs += 5`, `Burst -= 1` (clamped).
- Else if `dNackRx` high ⇒ `DelayUs += 2`, `Burst -= 1`.
- Else if stable for N windows ⇒ `Burst += 1` (to MAX_BURST), and only then maybe reduce delay slowly.

Never jump burst by large steps. Never go beyond MAX_BURST.

---

## 5) Safety for the client (disk integrity)

The client must be fail-closed:

- No forward resync: if packets arrive ahead of window, NACK missing seq and ignore out-of-window.
- No disk overrun: abort if stream exceeds disk size.
- Abort on Tank overflow: dropping RX data means corruption risk.
- Abort on disk write failure.

Also: keep calibration logic separate from real stream logic, or provide an explicit reset marker.

---

## 6) Operational “safe process” (how to run reliably)

1. Boot clients, choose restore option.
2. On server choose image.
3. Run calibration to find a stable envelope (low `dNackRx`, zero `dRetxFail`).
4. Start real send.
5. If storm is detected during real send, sender backs off and may pause. If it cannot recover within bounded time, abort and return to IDLE.

Key idea: the operator should never be required to “guess”; the code enforces safe bounds.

---

## 7) Engineering rules (C developer discipline)

- Every allocation has one owner and one cleanup path.
- Every loop has an exit condition.
- Every asynchronous token has a completion timeout.
- Every protocol open has a close that destroys the child.
- Any situation that risks corruption results in abort, not “continue”.
