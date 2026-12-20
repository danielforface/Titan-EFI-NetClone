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
  UINT32 RxWindowSlots;
  UINT32 CumulativeNacks;
  UINT32 RecentNacks;
  UINT32 RepeatedNacks;
  UINT32 RecentRetries;
  UINT64 LastMissingGapSeq;
  BOOLEAN MissingGapRecorded;
  UINT32 RecentForwardPackets;
  UINT32 RepairCursor;
  UINT64 ExpectedSeq;
  UINT64 EpochExpectedSeq;
  UINT64 ReportLag;
  UINT64 PreviousEpochLag;
  UINT32 LastForwardMs;
  BOOLEAN EpochValid;
  UINT64 CommittedBytes;
  UINT64 WriteSampleBytes;
  UINT32 WriteSampleMs;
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
  /* Production controller: actual sender head and retained replay capacity. */
  UINT64 StreamHead;
  UINT32 ReplayBudget;
  UINT32 ReceiveWindowSlots;
  UINT32 LastDecisionMs;
  UINT32 ProbeBaseDelay;
  UINT32 ProbeBaseBurst;
  UINT32 ObservedBurst;
  UINT64 ProbeBaseProgress;
  UINT64 ProbeBaseLag;
  UINT64 MinEpochProgress;
  UINT64 MaxReportLag;
  UINT32 CreditIntervalUs,CreditPeakUs,CreditEpochs;
  UINT32 DecisionReason;
  BOOLEAN ProbeActive;
} NC_GOV_STATE;

static inline UINT32 NcGovMin(UINT32 A, UINT32 B) { return A < B ? A : B; }
static inline UINT32 NcGovMax(UINT32 A, UINT32 B) { return A > B ? A : B; }

static inline UINT32 NcGovStagePressure(UINT32 Percent,UINT64 Capacity,UINT64 FlushAt)
{
  /* The ordinary two-half cycle peaks at 50%. A fallback with only
   * one slice per buffer uses the full allocation before a normal swap. */
  if(Capacity && FlushAt==Capacity && Percent<100u)return Percent/2u;
  return Percent;
}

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
    P->RxWindowSlots=0u;
    P->CumulativeNacks = P->RecentNacks = P->RepeatedNacks = P->RecentForwardPackets = P->RepairCursor = 0u;
    P->RecentRetries=0u;
    P->MissingGapRecorded=FALSE;
    P->LastMissingGapSeq=0ull;
    P->ExpectedSeq = 0u;
    P->EpochExpectedSeq=P->ReportLag=P->PreviousEpochLag=0ull;
    P->LastForwardMs=NowMs;
    P->EpochValid=FALSE;
    P->CommittedBytes = 0u;
    P->WriteSampleBytes = P->WriteSampleMs = 0u;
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
  State->StreamHead=0ull;
  State->ReplayBudget=0u;
  State->ReceiveWindowSlots=8192u;
  State->LastDecisionMs=NowMs;
  State->ProbeBaseDelay=0u;
  State->ProbeBaseBurst=State->ObservedBurst=4u;
  State->ProbeBaseLag=State->ProbeBaseProgress=State->MinEpochProgress=State->MaxReportLag=0ull;
  State->CreditIntervalUs=State->CreditPeakUs=State->CreditEpochs=0u;
  State->DecisionReason=0u;
  State->ProbeActive=FALSE;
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
  Vacant->RxWindowSlots=0u;
  Vacant->CumulativeNacks = Vacant->RecentNacks = Vacant->RepeatedNacks = Vacant->RecentForwardPackets = 0u;
  Vacant->RecentRetries=0u;
  Vacant->MissingGapRecorded=FALSE;
  Vacant->LastMissingGapSeq=0ull;
  Vacant->ExpectedSeq = 0u;
  Vacant->EpochExpectedSeq=Vacant->ReportLag=Vacant->PreviousEpochLag=0ull;
  Vacant->LastForwardMs=NowMs;
  Vacant->EpochValid=FALSE;
  Vacant->CommittedBytes = 0u;
  Vacant->WriteSampleBytes = Vacant->WriteSampleMs = 0u;
  Vacant->WriteRateKiBps = Vacant->LastWriteMs = Vacant->ProgressFlags = 0u;
  Vacant->HasWriteProgress = FALSE;
  Vacant->RepairCursor = 0u;
  for (i = 0; i < NC_GOV_RECENT_REPAIRS; i++)
    Vacant->RepairValid[i] = FALSE;
  return Vacant;
}

/* Advertised allocation is immutable for a transfer. Missing/legacy
 * capability means 8192; never grant unadvertised receive credit. */
static inline int NcGovValidRxWindow(UINT32 Slots) {
  return Slots>=8192u && Slots<=65536u && (Slots&(Slots-1u))==0u;
}
static inline void NcGovReportWindow(NC_GOV_STATE *S,UINT32 Key,UINT32 NowMs,UINT32 Slots)
{
  UINT32 I,Seen=0u,Min=65536u;
  NC_GOV_PEER *P;
  if(!NcGovValidRxWindow(Slots))return;
  P=NcGovGetPeer(S,Key,NowMs);
  if(!P || !P->HasReport)return;
  P->RxWindowSlots=P->RxWindowSlots==0u?Slots:NcGovMin(P->RxWindowSlots,Slots);
  for(I=0u;I<NC_GOV_MAX_PEERS;I++)
    if(S->Peers[I].InUse && S->Peers[I].HasReport)
    {
      Seen++;
      Min=NcGovMin(Min,S->Peers[I].RxWindowSlots?S->Peers[I].RxWindowSlots:8192u);
    }
  S->ReceiveWindowSlots=Seen<S->ExpectedClients?8192u:Min;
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
  if(!P->HasReport || Progress!=0ull)P->LastForwardMs=NowMs;
  P->ReportLag=S->StreamHead>=ExpectedSeq?S->StreamHead-ExpectedSeq:0ull;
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
  /* A delayed frontier may have the same byte count as a receipt.
   * Keep durability monotonic within this job, including reordered UDP. */
  if (P->HasWriteProgress && (Bytes < P->CommittedBytes ||
      (P->ProgressFlags==1u && Flags!=1u)))
    return FALSE;
  /* Disk commits arrive in large bursts. At 20+ reports/s the last
   * packet delta alone alternates between zero and a fictitious peak.
   * Sample a full second independently of the heartbeat cadence. Keep
   * every accepted byte/flush update visible immediately below. */
  Elapsed = (UINT32)(NowMs - P->WriteSampleMs);
  if (!P->HasWriteProgress || Elapsed >= 1000u) {
    if (P->HasWriteProgress) {
      UINT64 Rate;
      Delta = Bytes - P->WriteSampleBytes;
      Rate = (Delta / 1024ull) * 1000ull / (UINT64)Elapsed;
      P->WriteRateKiBps = Rate > 0xFFFFFFFFull ? 0xFFFFFFFFu : (UINT32)Rate;
    }
    P->WriteSampleMs = NowMs;
    P->WriteSampleBytes = Bytes;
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

/* The legacy NACK/forward ratio is diagnostic ONLY when the actual
 * sender head is available. It can reach 1000 merely because a feedback
 * report arrived before its matching progress report. A receiver can
 * experience repairs and still deliver excellent useful throughput.
 *
 * Production control uses bounded replay debt, cohort freshness, actual
 * buffer pressure and measured advancement of the slowest receiver.
 * It probes even during repair traffic, validates the result, and rolls
 * back a failed probe. The independent replay guard remains authoritative.
 * Sequence advancement is a packet metric, NOT a disk byte-rate claim:
 * sparse extents can have different expanded lengths.
 */
#define NC_GOV_REASON_PROBE 1u
#define NC_GOV_REASON_PRESSURE 2u
#define NC_GOV_REASON_STALE 3u
#define NC_GOV_REASON_DEBT 4u
#define NC_GOV_REASON_NO_PROGRESS 5u
#define NC_GOV_REASON_ROLLBACK 6u
#define NC_GOV_REASON_HOLD 7u
#define NC_GOV_REASON_LIMIT 8u
static inline void NcGovObserveStream(NC_GOV_STATE *S,UINT64 Head,
                                      UINT32 ReplayBudget)
{
  if(!S)return;
  if(Head>=S->StreamHead)S->StreamHead=Head;
  S->ReplayBudget=ReplayBudget;
}
/* The independent replay guard stops new data at HALF the usable
 * window. Waiting until a half-window of debt to react is too late.
 * When a peer is falling behind, admit its measured rate plus at most
 * one quarter of remaining credit per second. Above 3/8 let the peer
 * drain 1/16 of its measured rate. Use each peer's own lag and service
 * together, rather than pairing unrelated extrema from two stations.
 * This extra pacing term expires every epoch, cannot exceed 400 us per
 * record, and does not replace hard holds, stale-peer or pressure logic. */
static inline UINT32 NcGovCreditUs(UINT32 Budget,UINT64 Previous,UINT64 Lag,
                                    UINT64 Rate)
{
  UINT64 Limit,Us;
  if(!Budget || !Rate || Lag<(UINT64)Budget/8ull ||
     (Lag<(UINT64)Budget/4ull && Lag<=Previous))return 0u;
  if(Lag>=(UINT64)Budget*3ull/8ull)Limit=Rate-Rate/16ull;
  else Limit=Rate+((UINT64)Budget/2ull-Lag)/4ull;
  Us=1000000ull/Limit;
  return Us>400ull?400u:(UINT32)Us;
}
static inline UINT32 NcGovTuneObserved(NC_GOV_STATE *S,UINT32 NowMs)
{
  UINT32 i,Elapsed=(UINT32)(NowMs-S->LastDecisionMs);
  UINT64 MinAdvance=~0ull,MaxLag=0ull;
  BOOLEAN Debt=FALSE,Stalled=FALSE,Ready=TRUE;
  BOOLEAN Fresh=(BOOLEAN)(S->ReportingClients>=S->ExpectedClients &&
                          S->ReportingClients!=0u);
  /* Genuine pressure can preempt a probe. Only one backoff per decision
   * epoch; do not repeatedly react to the same heartbeat every packet. */
  if(Elapsed<1000u &&
     !(S->PeakBufferPct>=80u && S->DecisionReason!=NC_GOV_REASON_PRESSURE))
    return S->DelayUs;
  S->LastDecisionMs=NowMs;
  S->CreditIntervalUs=0u;
  for(i=0u;i<NC_GOV_MAX_PEERS;i++)
  {
    NC_GOV_PEER *P=&S->Peers[i];
    UINT64 Advance,Lag;
    if(!P->InUse || !P->HasReport ||
       (UINT32)(NowMs-P->LastReportMs)>NC_GOV_FEEDBACK_VALID_MS)continue;
    Lag=P->ReportLag;
    if(Lag>MaxLag)MaxLag=Lag;
    if(Lag>=(UINT64)S->ReplayBudget*3ull/4ull ||
       (P->EpochValid && Lag>=(UINT64)S->ReplayBudget/2ull &&
        Lag>P->PreviousEpochLag+(UINT64)S->ReplayBudget/16ull))
      Debt=TRUE;
    if(Lag>32ull && (UINT32)(NowMs-P->LastForwardMs)>=1500u)
      Stalled=TRUE;
    if(!P->EpochValid)Ready=FALSE;
    Advance=P->EpochValid?P->ExpectedSeq-P->EpochExpectedSeq:0ull;
    /* Normalize across delayed scheduling epochs. */
    Advance=Elapsed!=0u?Advance*1000ull/Elapsed:0ull;
    if(Advance<MinAdvance)MinAdvance=Advance;
    if(P->EpochValid && Fresh)
      S->CreditIntervalUs=NcGovMax(S->CreditIntervalUs,
          NcGovCreditUs(S->ReplayBudget,P->PreviousEpochLag,Lag,Advance));
    P->EpochExpectedSeq=P->ExpectedSeq;
    P->PreviousEpochLag=Lag;
    P->EpochValid=TRUE;
  }
  if(MinAdvance==~0ull)MinAdvance=0ull;
  if(S->CreditIntervalUs) {
    S->CreditEpochs++;
    S->CreditPeakUs=NcGovMax(S->CreditPeakUs,S->CreditIntervalUs);
  }
  S->MinEpochProgress=MinAdvance;
  S->MaxReportLag=MaxLag;
  if(S->PeakBufferPct>=60u ||
     (!Fresh && (UINT32)(NowMs-S->StartMs)>=3000u) || Debt || Stalled)
  {
    UINT32 Before=S->DelayUs;
    UINT32 Increase=NcGovMax(50u,Before/(S->PeakBufferPct>=80u?2u:4u));
    UINT32 Target=NcGovMax(Before+Increase,S->ProbeActive?S->ProbeBaseDelay:0u);
    S->DelayUs=NcGovMin(Target,NC_GOV_MAX_DELAY_US);
    S->ProbeActive=FALSE;
    S->Backoffs++;
    S->DecisionReason=S->PeakBufferPct>=60u?NC_GOV_REASON_PRESSURE:
                       !Fresh?NC_GOV_REASON_STALE:
                       Debt?NC_GOV_REASON_DEBT:NC_GOV_REASON_NO_PROGRESS;
    return S->DelayUs;
  }
  if(!Fresh || !Ready || MinAdvance==0ull)
  {
    S->ProbeActive=FALSE;
    S->DecisionReason=NC_GOV_REASON_HOLD;
    return S->DelayUs;
  }
  /* Compare a completed rate probe against the preceding useful-progress
   * epoch. Even high NACK counts cannot block another probe forever if
   * all receivers keep advancing and replay debt remains bounded. */
  if(S->ProbeActive && (MinAdvance*10ull<S->ProbeBaseProgress*8ull ||
      (MinAdvance<=S->ProbeBaseProgress && MaxLag>S->ProbeBaseLag+(UINT64)S->ReplayBudget/16ull)))
  {
    S->DelayUs=S->ProbeBaseDelay;
    S->ProbeActive=FALSE;
    S->DecisionReason=NC_GOV_REASON_ROLLBACK;
    return S->DelayUs;
  }
  S->ProbeActive=FALSE;
  if(S->DelayUs<=NC_GOV_MIN_DELAY_US && S->ObservedBurst>=16u)
  {
    S->DecisionReason=NC_GOV_REASON_LIMIT;
    return S->DelayUs;
  }
  S->ProbeBaseProgress=MinAdvance;
  S->ProbeBaseLag=MaxLag;
  S->ProbeBaseDelay=S->DelayUs;
  S->ProbeBaseBurst=S->ObservedBurst;
  S->ProbeActive=TRUE;
  S->DecisionReason=NC_GOV_REASON_PROBE;
  /* Recover rapidly from artificial 20ms clamps; finer steps near line
   * rate. No hard throughput assertion is made from the pacing envelope. */
  /* Probe one actuator at a time. A burst increase must also be
   * reversible, otherwise rollback to the old delay can retain 4x rate. */
  if(S->ObservedBurst>=16u)
    S->DelayUs=NcGovMax(NC_GOV_MIN_DELAY_US,
        S->DelayUs-(S->DelayUs>=4000u?S->DelayUs/2u:
                    NcGovMax(20u,S->DelayUs/5u)));
  return S->DelayUs;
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
  if(S->ReplayBudget!=0u)return NcGovTuneObserved(S,NowMs);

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
  if(S->ReplayBudget!=0u)
  {
    if(S->ReportingClients<S->ExpectedClients || S->ReportingClients==0u ||
       S->PeakBufferPct>=80u)Burst=4u;
    else if(S->DecisionReason==NC_GOV_REASON_ROLLBACK)
      Burst=S->ProbeBaseBurst;
    else if(S->PeakBufferPct<60u &&
            S->DecisionReason==NC_GOV_REASON_PROBE)
      Burst=NcGovMin(16u,S->ProbeBaseBurst*2u);
    S->ObservedBurst=Burst;
    return Burst;
  }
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
