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
#define NC_GOV_LOSS_RESPONSE_MS 1000u
#define NC_GOV_POST_LOSS_PROBE_MS 1500u
#define NC_GOV_PROBE_CAUTION_MS 20000u
#define NC_GOV_START_DELAY_US 1000u
#define NC_GOV_MIN_DELAY_US 200u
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
  UINT32 RepeatedNacks;
  UINT32 RecentRetries;
  UINT64 LastMissingGapSeq;
  BOOLEAN MissingGapRecorded;
  UINT32 RecentForwardPackets;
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
  UINT32 LastBurstTuneMs;
  UINT32 LastLossResponseMs;
  UINT32 LastLossSeenMs;
  UINT32 LastCleanDelayUs;
  UINT32 StalledRetryPeers;
  BOOLEAN HasLossResponse;
  BOOLEAN HasSeenLoss;
  UINT32 DelayUs;
  UINT32 WorstLossPermille;
  UINT32 PeakBufferPct;
  UINT32 ReportingClients;
  UINT32 StaleClients;
  UINT32 RecentNacks;
  UINT64 RepeatedNacks;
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
    P->CumulativeNacks = P->RecentNacks = P->RepeatedNacks = P->RecentForwardPackets = P->RepairCursor = 0u;
    P->RecentRetries=0u;
    P->MissingGapRecorded=FALSE;
    P->LastMissingGapSeq=0ull;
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
  State->StartMs = State->LastTuneMs = State->LastIncreaseMs = State->LastBurstTuneMs = NowMs;
  State->DelayUs = NcGovMin(NcGovMax(StartDelayUs, NC_GOV_MIN_DELAY_US), NC_GOV_MAX_DELAY_US);
  State->LastLossResponseMs=State->LastLossSeenMs=NowMs;
  State->LastCleanDelayUs=0u;
  State->StalledRetryPeers=0u;
  State->HasLossResponse=State->HasSeenLoss=FALSE;
  State->PeakBufferPct = State->ReportingClients = State->StaleClients = State->WorstLossPermille = 0u;
  State->RecentNacks = State->Backoffs = State->SuppressedRepairs = State->RepairAttempts = 0u;
  State->RepeatedNacks=0ull;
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
  Vacant->CumulativeNacks = Vacant->RecentNacks = Vacant->RepeatedNacks = Vacant->RecentForwardPackets = 0u;
  Vacant->RecentRetries=0u;
  Vacant->MissingGapRecorded=FALSE;
  Vacant->LastMissingGapSeq=0ull;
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
  UINT64 Progress;
  if (P == 0 || UsedPct > 100u)
    return FALSE;
  if (P->HasReport && ExpectedSeq < P->ExpectedSeq)
    return FALSE; /* out-of-order/stale control packet */
  Progress = P->HasReport ? ExpectedSeq - P->ExpectedSeq : 0ull;
  P->RecentForwardPackets = NcGovMin(
      P->RecentForwardPackets + (UINT32)(Progress > 1000000ull ? 1000000ull : Progress),
      10000000u);
  Delta = P->HasReport ? (UINT32)(CumulativeNacks - P->CumulativeNacks) : 0u;
  Delta = NcGovMin(Delta, 256u); /* wrap/invalid reports cannot overflow */
  /* A repeated NACK for the SAME first-uncommitted sequence is a repair
   * retry, NOT a new lost multicast frame. The old code repeatedly counted
   * it as fresh loss, backing all 27 clients to 20ms/4 indefinitely.
   * Still count the first report for a distinct gap, and independently
   * back off on genuine RAM pressure or stale receiver feedback.
   * Replay-window protection preserves this missing sequence in cache. */
  if(Delta!=0u)
  {
    if(P->MissingGapRecorded && P->LastMissingGapSeq==ExpectedSeq)
    {
      P->RepeatedNacks=NcGovMin(P->RepeatedNacks+Delta,0xFFFFFFFFu);
      S->RepeatedNacks+=Delta;
      P->RecentRetries=NcGovMin(P->RecentRetries+Delta,10000u);
      Delta=0u;
    }
    else
    {
      P->MissingGapRecorded=TRUE;
      P->LastMissingGapSeq=ExpectedSeq;
    }
  }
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

/* Tune using loss relative to REAL forward sequence progress rather than
 * raw NACK count. A client repeatedly asking for the same gap must not
 * multiply backoffs every 256 packets until the link is effectively dead.
 * No external time assumptions: all timestamps are monotonic milliseconds. */
static inline UINT32 NcGovTune(NC_GOV_STATE *S, UINT32 NowMs)
{
  UINT32 i, Reports = 0u, Worst = 0u, Limiter = 0u, Nacks = 0u;
  UINT32 WorstLoss = 0u, StalledRetries=0u;
  BOOLEAN Congested, Mild, Fresh, LossCongested, LossMild;
  if (S == 0) return NC_GOV_START_DELAY_US;
  if ((UINT32)(NowMs - S->LastTuneMs) < 250u) return S->DelayUs;
  S->LastTuneMs = NowMs;
  for (i = 0u; i < NC_GOV_MAX_PEERS; i++) {
    NC_GOV_PEER *P = &S->Peers[i];
    UINT32 Loss;
    if (!P->InUse || !P->HasReport ||
        (UINT32)(NowMs - P->LastReportMs) > NC_GOV_FEEDBACK_VALID_MS)
      continue;
    Reports++;
    /* Rate in parts per thousand. No forward progress with NACK traffic is
     * a stalled receiver rather than a tiny percentage of a big image. */
    if (P->RecentNacks == 0u)
      Loss = 0u;
    else if (P->RecentForwardPackets == 0u)
      Loss = 1000u;
    else {
      UINT64 Ratio = ((UINT64)P->RecentNacks * 1000ull) /
                     ((UINT64)P->RecentForwardPackets);
      Loss = Ratio > 1000ull ? 1000u : (UINT32)Ratio;
    }
    if (Loss > WorstLoss) WorstLoss = Loss;
    Nacks += P->RecentNacks;
    if(P->RecentRetries!=0u && P->RecentForwardPackets==0u)StalledRetries++;
    P->RecentRetries=0u;
    P->RecentNacks = 0u;
    P->RecentForwardPackets = 0u;
    if (P->BufferUsedPct >= Worst) {
      Worst = P->BufferUsedPct;
      Limiter = P->Key;
    }
  }
  S->ReportingClients = Reports;
  S->StaleClients = S->ExpectedClients > Reports ? S->ExpectedClients - Reports : 0u;
  S->PeakBufferPct = Worst;
  S->WorstLossPermille = WorstLoss;
  S->RecentNacks = Nacks;
  S->LimitingClientKey = Limiter;
  S->StalledRetryPeers=StalledRetries;

  Fresh=(BOOLEAN)(Reports>=S->ExpectedClients && Reports!=0u);
  Congested=(BOOLEAN)(Worst>=80u ||
      (!Fresh && (UINT32)(NowMs-S->StartMs)>=3000u));
  Mild=(BOOLEAN)(Worst>=60u);
  LossCongested=(BOOLEAN)(Nacks!=0u && WorstLoss>=150u);
  LossMild=(BOOLEAN)(Nacks!=0u && WorstLoss>=100u);
  /* Hard capacity/feedback safety is independent of the NACK estimator.
   * A repair storm is delayed feedback, not repeated proof that we must
   * cut both burst and rate every 250ms. One rate response per 1s epoch
   * leaves time for the repair and the next fresh heartbeat to arrive. */
  if(Congested || Mild) {
    UINT32 Increase=NcGovMax(Congested?250u:125u,
                             S->DelayUs/(Congested?2u:4u));
    S->DelayUs=NcGovMin(S->DelayUs+Increase,NC_GOV_MAX_DELAY_US);
    S->LastIncreaseMs=NowMs;
    S->Backoffs++;
    S->LastCleanDelayUs=0u; /* capacity constraint invalidates prior safe rate */
  } else if(LossCongested || LossMild) {
    S->LastLossSeenMs=NowMs;
    S->HasSeenLoss=TRUE;
    if(!S->HasLossResponse ||
       (UINT32)(NowMs-S->LastLossResponseMs)>=NC_GOV_LOSS_RESPONSE_MS) {
      UINT32 Increase=NcGovMax(50u,S->DelayUs/(LossCongested?4u:8u));
      UINT32 Target=NcGovMax(S->DelayUs+Increase,S->LastCleanDelayUs);
      S->DelayUs=NcGovMin(Target,NC_GOV_MAX_DELAY_US);
      S->LastLossResponseMs=NowMs;
      S->HasLossResponse=TRUE;
      S->LastIncreaseMs=NowMs;
      S->Backoffs++;
    }
  } else if(Fresh && Worst<=50u && WorstLoss<=20u && StalledRetries==0u) {
    BOOLEAN Cautious=(BOOLEAN)(S->HasSeenLoss &&
       (UINT32)(NowMs-S->LastLossSeenMs)<NC_GOV_PROBE_CAUTION_MS);
    UINT32 ProbeMs=Cautious?NC_GOV_POST_LOSS_PROBE_MS:
                             (WorstLoss==0u?1000u:2000u);
    if((UINT32)(NowMs-S->LastIncreaseMs)>=ProbeMs &&
       (!S->HasSeenLoss || (UINT32)(NowMs-S->LastLossSeenMs)>=ProbeMs)) {
      UINT32 Delta=NcGovMax(Cautious?10u:50u,S->DelayUs/(Cautious?20u:10u));
      /* A full quiet epoch at this delay is the rollback point. */
      S->LastCleanDelayUs=S->DelayUs;
      S->DelayUs=S->DelayUs>Delta?NcGovMax(NC_GOV_MIN_DELAY_US,S->DelayUs-Delta):
                                 NC_GOV_MIN_DELAY_US;
      S->LastIncreaseMs=NowMs;
    }
  }
  return S->DelayUs;
}

/* Burst tuning is independent from delay, but governed by the SAME peer
 * feedback. Only a complete and fresh READY cohort permits ramp-up.
 * Persistent modest packet loss causes a HOLD, not exponential slowdown. */
static inline UINT32 NcGovTuneBurst(NC_GOV_STATE *S, UINT32 NowMs, UINT32 Current)
{
  UINT32 Burst = NcGovMin(NcGovMax(Current, 4u), 16u);
  if (S == 0) return 4u;
  if (S->ReportingClients < S->ExpectedClients || S->ReportingClients == 0u)
    return 4u;
  if (S->PeakBufferPct >= 80u)
    return 4u;
  /* Loss-only response already changed delay; changing burst too would
   * multiply the backoff. Repeated unresolved gaps do not probe up. */
  if(S->WorstLossPermille>=100u || S->StalledRetryPeers!=0u)return Burst;
  if ((UINT32)(NowMs - S->LastBurstTuneMs) < 500u)
    return Burst;
  S->LastBurstTuneMs = NowMs;
  if (S->PeakBufferPct >= 60u)
    return Burst > 4u ? Burst - 1u : 4u;
  if (S->PeakBufferPct >= 50u || S->WorstLossPermille > 20u)
    return Burst; /* mild steady loss: HOLD rather than repeated slowdown */
  return NcGovMin(Burst + 1u, 16u);
}

static inline UINT32 NcGovRateKbps(UINT32 DelayUs, UINT32 Burst, UINT32 PayloadBytes)
{
  if (DelayUs == 0u)
    return 0u;
  return (UINT32)(((UINT64)Burst * (UINT64)(PayloadBytes + 12u) * 8ull * 1000ull) /
                   (UINT64)DelayUs);
}

#endif /* NETCLONE_GOVERNOR_H */
