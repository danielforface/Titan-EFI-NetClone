/** @file
  NetClone adaptive multicast flow governor.

  Portable core for UEFI and host C regression tests. Feedback is receiver-
  measured buffer occupancy and cumulative NACK count. No global fixed speed
  assumption: the most congested live receiver sets the common send rate.

  This is loss/backpressure control, not an RFC 4654 TFMCC implementation.
  No per-transfer authentication, completion attestation or rollback yet.
**/
#ifndef NETCLONE_GOVERNOR_H
#define NETCLONE_GOVERNOR_H

#ifdef NC_GOV_HOST_TEST
#include <stdint.h>
typedef uint32_t UINT32;
typedef uint64_t UINT64;
typedef unsigned char BOOLEAN;
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#endif

#define NC_GOV_MAX_PEERS 128u
#define NC_GOV_RECENT_REPAIRS 16u
#define NC_GOV_FEEDBACK_VALID_MS 2500u
#define NC_GOV_REPAIR_COOLDOWN_MS 250u
#define NC_GOV_START_DELAY_US 4000u
#define NC_GOV_MIN_DELAY_US 500u
#define NC_GOV_MAX_DELAY_US 20000u
#define NC_GOV_FEEDBACK_MAGIC 0x4E434642u /* NCFB */
#define NC_GOV_FEEDBACK_VERSION 1u
#define NC_GOV_FEEDBACK_BYTES 24u

typedef struct {
  UINT32 Key;
  UINT32 LastReportMs;
  UINT32 LastActivityMs;
  UINT32 BufferUsedPct;
  UINT32 CumulativeNacks;
  UINT32 RecentNacks;
  UINT32 RepairCursor;
  UINT64 ExpectedSeq;
  UINT64 CommittedBytes;
  UINT32 WriteRateKiBps;
  UINT32 LastWriteMs;
  UINT32 ProgressFlags;
  BOOLEAN HasWriteProgress;
  UINT64 RecentRepairSeq[NC_GOV_RECENT_REPAIRS];
  UINT32 RecentRepairMs[NC_GOV_RECENT_REPAIRS];
  BOOLEAN InUse;
  BOOLEAN HasReport;
  BOOLEAN RepairValid[NC_GOV_RECENT_REPAIRS];
} NC_GOV_PEER;

typedef struct {
  NC_GOV_PEER Peers[NC_GOV_MAX_PEERS];
  UINT32 ExpectedClients;
  UINT32 StartMs;
  UINT32 LastTuneMs;
  UINT32 LastIncreaseMs;
  UINT32 DelayUs;
  UINT32 PeakBufferPct;
  UINT32 ReportingClients;
  UINT32 StaleClients;
  UINT32 RecentNacks;
  UINT32 Backoffs;
  UINT32 SuppressedRepairs;
  UINT32 RepairAttempts;
  UINT32 LimitingClientKey;
} NC_GOV_STATE;

static inline UINT32 NcGovMin(UINT32 A, UINT32 B) { return A < B ? A : B; }
static inline UINT32 NcGovMax(UINT32 A, UINT32 B) { return A > B ? A : B; }

static inline void NcGovInit(NC_GOV_STATE *State, UINT32 NowMs,
                              UINT32 ExpectedClients, UINT32 StartDelayUs)
{
  UINT32 i, j;
  if (State == 0)
    return;
  /* Explicit loops keep this header freestanding in host and firmware. */
  for (i = 0; i < NC_GOV_MAX_PEERS; i++) {
    NC_GOV_PEER *P = &State->Peers[i];
    P->Key = P->LastReportMs = P->LastActivityMs = P->BufferUsedPct = 0u;
    P->CumulativeNacks = P->RecentNacks = P->RepairCursor = 0u;
    P->ExpectedSeq = 0u;
    P->CommittedBytes = 0u;
    P->WriteRateKiBps = P->LastWriteMs = P->ProgressFlags = 0u;
    P->HasWriteProgress = FALSE;
    P->InUse = P->HasReport = FALSE;
    for (j = 0; j < NC_GOV_RECENT_REPAIRS; j++) {
      P->RecentRepairSeq[j] = 0u;
      P->RecentRepairMs[j] = 0u;
      P->RepairValid[j] = FALSE;
    }
  }
  State->ExpectedClients = NcGovMin(ExpectedClients, NC_GOV_MAX_PEERS);
  State->StartMs = State->LastTuneMs = State->LastIncreaseMs = NowMs;
  State->DelayUs = NcGovMin(NcGovMax(StartDelayUs, NC_GOV_MIN_DELAY_US), NC_GOV_MAX_DELAY_US);
  State->PeakBufferPct = State->ReportingClients = State->StaleClients = 0u;
  State->RecentNacks = State->Backoffs = State->SuppressedRepairs = State->RepairAttempts = 0u;
  State->LimitingClientKey = 0u;
}

static inline NC_GOV_PEER *NcGovGetPeer(NC_GOV_STATE *S, UINT32 Key, UINT32 NowMs)
{
  UINT32 i;
  NC_GOV_PEER *Vacant = 0;
  if (S == 0 || Key == 0u)
    return 0;
  for (i = 0; i < NC_GOV_MAX_PEERS; i++) {
    NC_GOV_PEER *P = &S->Peers[i];
    if (P->InUse && P->Key == Key)
      return P;
    if (!P->InUse || (UINT32)(NowMs - P->LastActivityMs) > 30000u)
      if (Vacant == 0)
        Vacant = P;
  }
  if (Vacant == 0)
    return 0;
  Vacant->Key = Key;
  Vacant->InUse = TRUE;
  Vacant->HasReport = FALSE;
  Vacant->LastReportMs = 0u;
  Vacant->LastActivityMs = NowMs;
  Vacant->BufferUsedPct = 0u;
  Vacant->CumulativeNacks = Vacant->RecentNacks = 0u;
  Vacant->ExpectedSeq = 0u;
  Vacant->CommittedBytes = 0u;
  Vacant->WriteRateKiBps = Vacant->LastWriteMs = Vacant->ProgressFlags = 0u;
  Vacant->HasWriteProgress = FALSE;
  Vacant->RepairCursor = 0u;
  for (i = 0; i < NC_GOV_RECENT_REPAIRS; i++)
    Vacant->RepairValid[i] = FALSE;
  return Vacant;
}

static inline BOOLEAN NcGovReport(NC_GOV_STATE *S, UINT32 Key, UINT32 NowMs,
                                   UINT64 ExpectedSeq, UINT32 UsedPct, UINT32 CumulativeNacks)
{
  NC_GOV_PEER *P = NcGovGetPeer(S, Key, NowMs);
  UINT32 Delta;
  if (P == 0 || UsedPct > 100u)
    return FALSE;
  if (P->HasReport && ExpectedSeq < P->ExpectedSeq)
    return FALSE; /* out-of-order/stale control packet */
  Delta = P->HasReport ? (UINT32)(CumulativeNacks - P->CumulativeNacks) : 0u;
  Delta = NcGovMin(Delta, 256u); /* wrap/invalid reports cannot overflow */
  P->RecentNacks = NcGovMin(P->RecentNacks + Delta, 10000u);
  P->CumulativeNacks = CumulativeNacks;
  P->ExpectedSeq = ExpectedSeq;
  P->BufferUsedPct = UsedPct;
  P->LastActivityMs = P->LastReportMs = NowMs;
  P->HasReport = TRUE;
  return TRUE;
}

/* Never let a late/reordered report roll an individual station backwards.
 * Bytes are committed BlockIo writes, not merely received UDP payload. */
static inline BOOLEAN NcGovWriteProgress(NC_GOV_STATE *S, UINT32 Key,
                                          UINT32 NowMs, UINT64 Bytes,
                                          UINT32 Flags)
{
  NC_GOV_PEER *P = NcGovGetPeer(S, Key, NowMs);
  UINT64 Delta;
  UINT32 Elapsed;
  if (P == 0 || (Flags & ~1u) != 0u)
    return FALSE;
  if (P->HasWriteProgress && Bytes < P->CommittedBytes)
    return FALSE;
  Delta = P->HasWriteProgress ? Bytes - P->CommittedBytes : 0ull;
  Elapsed = (UINT32)(NowMs - P->LastWriteMs);
  if (P->HasWriteProgress && Elapsed >= 1u) {
    UINT64 Rate = (Delta / 1024ull) * 1000ull / (UINT64)Elapsed;
    P->WriteRateKiBps = Rate > 0xFFFFFFFFull ? 0xFFFFFFFFu : (UINT32)Rate;
  }
  P->CommittedBytes = Bytes;
  P->ProgressFlags = Flags;
  P->LastWriteMs = NowMs;
  P->HasWriteProgress = TRUE;
  P->LastActivityMs = NowMs;
  return TRUE;
}

static inline BOOLEAN NcGovShouldRepair(NC_GOV_STATE *S, UINT32 Key,
                                         UINT64 Seq, UINT32 NowMs)
{
  UINT32 i, Slot;
  NC_GOV_PEER *P = NcGovGetPeer(S, Key, NowMs);
  if (P == 0)
    return FALSE; /* full table, do not amplify unregistered traffic */
  for (i = 0; i < NC_GOV_RECENT_REPAIRS; i++) {
    if (P->RepairValid[i] && P->RecentRepairSeq[i] == Seq &&
        (UINT32)(NowMs - P->RecentRepairMs[i]) < NC_GOV_REPAIR_COOLDOWN_MS) {
      S->SuppressedRepairs++;
      return FALSE;
    }
  }
  Slot = P->RepairCursor % NC_GOV_RECENT_REPAIRS;
  P->RecentRepairSeq[Slot] = Seq;
  P->RecentRepairMs[Slot] = NowMs;
  P->RepairValid[Slot] = TRUE;
  P->RepairCursor++;
  P->LastActivityMs = NowMs;
  S->RepairAttempts++;
  return TRUE;
}

static inline UINT32 NcGovTune(NC_GOV_STATE *S, UINT32 NowMs)
{
  UINT32 i, Nacks = 0u, Reports = 0u, Worst = 0u, Limiter = 0u;
  BOOLEAN Congested = FALSE, Mild = FALSE;
  if (S == 0)
    return NC_GOV_START_DELAY_US;
  if ((UINT32)(NowMs - S->LastTuneMs) < 250u)
    return S->DelayUs;
  S->LastTuneMs = NowMs;
  for (i = 0; i < NC_GOV_MAX_PEERS; i++) {
    NC_GOV_PEER *P = &S->Peers[i];
    if (!P->InUse || !P->HasReport ||
        (UINT32)(NowMs - P->LastReportMs) > NC_GOV_FEEDBACK_VALID_MS)
      continue;
    Reports++;
    Nacks += P->RecentNacks;
    P->RecentNacks = 0u;
    if (P->BufferUsedPct >= Worst) {
      Worst = P->BufferUsedPct;
      Limiter = P->Key;
    }
  }
  S->ReportingClients = Reports;
  S->StaleClients = S->ExpectedClients > Reports ? S->ExpectedClients - Reports : 0u;
  S->PeakBufferPct = Worst;
  S->RecentNacks = Nacks;
  S->LimitingClientKey = Limiter;
  Congested = (BOOLEAN)(Worst >= 80u || (Reports != 0u && Nacks >= 3u * Reports));
  Mild = (BOOLEAN)(Worst >= 60u || (Reports != 0u && Nacks >= Reports));
  if (Congested || (S->StaleClients != 0u &&
                    (UINT32)(NowMs - S->StartMs) >= 3000u)) {
    UINT32 Increase = NcGovMax(250u, S->DelayUs / (Congested ? 2u : 4u));
    S->DelayUs = NcGovMin(S->DelayUs + Increase, NC_GOV_MAX_DELAY_US);
    S->Backoffs++;
    S->LastIncreaseMs = NowMs;
  } else if (Mild) {
    S->DelayUs = NcGovMin(S->DelayUs + NcGovMax(125u, S->DelayUs / 4u),
                          NC_GOV_MAX_DELAY_US);
    S->Backoffs++;
    S->LastIncreaseMs = NowMs;
  } else if (Reports >= S->ExpectedClients && Reports != 0u &&
             Worst <= 30u && Nacks == 0u &&
             (UINT32)(NowMs - S->LastIncreaseMs) >= 1000u) {
    UINT32 Delta = NcGovMax(50u, S->DelayUs / 10u);
    S->DelayUs = S->DelayUs > Delta ? NcGovMax(NC_GOV_MIN_DELAY_US, S->DelayUs - Delta) :
                 NC_GOV_MIN_DELAY_US;
    S->LastIncreaseMs = NowMs;
  }
  return S->DelayUs;
}

static inline UINT32 NcGovRateKbps(UINT32 DelayUs, UINT32 Burst, UINT32 PayloadBytes)
{
  if (DelayUs == 0u)
    return 0u;
  return (UINT32)(((UINT64)Burst * (UINT64)(PayloadBytes + 12u) * 8ull * 1000ull) /
                   (UINT64)DelayUs);
}

#endif /* NETCLONE_GOVERNOR_H */
