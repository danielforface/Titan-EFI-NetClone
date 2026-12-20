/** Nonblocking repair pacing for a stream still issuing forward records.
 * The FIFO and TX ledger keep ownership. A pending repair may consume
 * wall-clock credit even when the forward head has stopped moving.
 */
#ifndef NETCLONE_REPAIR_PACE_H
#define NETCLONE_REPAIR_PACE_H
#include "NetCloneFastPath.h"
typedef struct {
  UINT64 LastUs, Credit;
  UINT64 Accepted, DeferredCalls;
  UINT32 DelayUs, Burst, PeakBatch;
  UINT64 WindowStartUs, WindowHead, WindowRepairs, NewGaps, WindowGaps;
  UINT64 LastCutUs, LastProbeUs, Charged, Cuts, Probes;
  UINT32 MinIntervalUs, PeakIntervalUs;
  BOOLEAN Forward;
} NC_REPAIR_PACE;

/* Compare NEW admitted cache gaps to issued records in a short epoch.
 * Never use the number of stations asking for a sequence, stale NACKs,
 * plausible policy KiB/s or a backlog of retries as a new loss sample.
 * All valid forward TX still pass the independent replay window guard.
 * The guard, read stalls and idle periods cannot become a permanent cap.
 */
static inline void NcRepairSample(NC_REPAIR_PACE *P,UINT64 NowUs,UINT64 Head)
{
  UINT64 Dt=NowUs-P->WindowStartUs,Data,Frames,Gaps;
  UINT32 Sample,Step;
  /* A dense first burst need not wait 2.5 heartbeats. Retain the
   * full observation epoch for sparse damage and all upward probes. */
  if(P->WindowStartUs && Dt<125000ull &&
     (Dt<50000ull || P->NewGaps-P->WindowGaps<16ull ||
      (P->NewGaps-P->WindowGaps)*25ull<Head-P->WindowHead))return;
  Data=Head-P->WindowHead;
  Frames=Data+P->Accepted-P->WindowRepairs;
  Gaps=P->NewGaps-P->WindowGaps;
  if(P->WindowStartUs && Dt<=375000ull && Data>=64ull) {
    /* Require a run's worth of damage AND a material fraction. Charge
     * a cut at most twice a second to let the existing queue drain.
     * Derive the interval from observed service including repairs, not
     * a nominal policy that may be many times faster than real TX. */
    if(Gaps>=16ull && Gaps*100ull>=Data &&
       (!P->Cuts || NowUs-P->LastCutUs>=500000ull)) {
      Sample=(UINT32)((Dt+Frames-1ull)/Frames);
      Step=(Sample+7u)/8u;
      Sample+=Step;
      if(Sample>400u)Sample=400u;
      if(Sample>P->MinIntervalUs)P->MinIntervalUs=Sample;
      if(P->MinIntervalUs>P->PeakIntervalUs)P->PeakIntervalUs=P->MinIntervalUs;
      P->Cuts++;
      P->LastCutUs=P->LastProbeUs=NowUs;
    } else if(P->MinIntervalUs && !Gaps && P->Accepted==P->WindowRepairs &&
              P->NewGaps<=Head/400ull && NowUs-P->LastCutUs>=750000ull &&
              NowUs-P->LastProbeUs>=500000ull) {
      /* An isolated burst in an otherwise clean stream must not buy
       * several seconds of backoff. Release only the loss term when
       * fewer than one in 400 records needed first-time repair.
       * The receiver-credit bound and pressure governor still apply. */
      P->MinIntervalUs-=(P->MinIntervalUs+7u)/8u;
      if(P->MinIntervalUs<12u)P->MinIntervalUs=0u;
      P->Probes++;
      P->LastProbeUs=NowUs;
    } else if(P->MinIntervalUs && NowUs-P->LastCutUs>=2000000ull &&
              NowUs-P->LastProbeUs>=1000000ull) {
      /* A bounded probe recovers automatically. The independent
       * governor may always impose a slower pace for real pressure. */
      P->MinIntervalUs-=(P->MinIntervalUs+15u)/16u;
      if(P->MinIntervalUs<12u)P->MinIntervalUs=0u;
      P->Probes++;
      P->LastProbeUs=NowUs;
    }
  }
  P->WindowStartUs=NowUs;
  P->WindowHead=Head;
  P->WindowRepairs=P->Accepted;
  P->WindowGaps=P->NewGaps;
}

/* Use the stricter of the replay governor and the measured loss bound.
 * The latter can expire regardless of the former's probe decisions. */
static inline UINT32 NcRepairDelay(const NC_REPAIR_PACE *P,UINT32 Delay,UINT32 Burst)
{
  UINT32 Measured=P->MinIntervalUs*Burst;
  return Measured>Delay?Measured:Delay;
}

/* One shared budget for accepted repairs and regular data. Pay at
 * most one extra group per beat. Spare time never builds burst credit.
 * Repair calls inside the wait are charged at the next boundary, so
 * repair pressure cannot extend this wait indefinitely. */
static inline UINT32 NcRepairJointBudget(NC_REPAIR_PACE *P,UINT32 Budget,
                                         UINT32 Delay,UINT32 Burst)
{
  UINT64 Owed=P->Accepted-P->Charged;
  UINT32 Group,N;
  if(!Owed || !Burst || !Delay || !P->Forward)return Budget;
  Group=NcFastpathPaceGroup(Delay,Burst);
  N=Owed>Group?Group:(UINT32)Owed;
  P->Charged+=N;
  /* Discard excess beyond a bounded backlog, e.g. after a control
   * burst. Recovery and final drain never pay or accrue this debt. */
  if(P->Accepted-P->Charged>16ull)P->Charged=P->Accepted-16ull;
  return Budget+(N*Delay+Burst-1u)/Burst;
}

/* Credit in microseconds times burst. The active forward pacing group
 * bounds savings during idle time. A clean transfer does no clock work
 * here. Returning zero never pops the FIFO or changes a retry counter. */
static inline UINT32 NcRepairPaceAllowance(NC_REPAIR_PACE *P,UINT64 NowUs,
    UINT32 DelayUs,UINT32 Burst,int Recovering)
{
  UINT64 Limit,Elapsed;
  if(!P->Forward || Recovering || !DelayUs || !Burst)return 64u;
  Limit=(UINT64)NcFastpathPaceGroup(DelayUs,Burst)*DelayUs;
  if(P->DelayUs!=DelayUs || P->Burst!=Burst) {
    /* Never bank spare credits across a policy change. The first
     * repair can go immediately, without waiting for a data packet. */
    P->Credit=P->DelayUs==0u?(UINT64)DelayUs:0ull;
    P->DelayUs=DelayUs;
    P->Burst=Burst;
  } else {
    Elapsed=NowUs-P->LastUs;
    if(Elapsed>=DelayUs)P->Credit=Limit;
    else {
      P->Credit+=Elapsed*Burst;
      if(P->Credit>Limit)P->Credit=Limit;
    }
  }
  P->LastUs=NowUs;
  if(P->Credit<DelayUs){P->DeferredCalls++;return 0u;}
  return (UINT32)(P->Credit/DelayUs);
}

/* Only an accepted TX consumes credit. Local acceptance says nothing
 * about receipt, durable storage or end-to-end success. */
static inline void NcRepairPaceAccepted(NC_REPAIR_PACE *P,UINT32 InBatch,
                                       int Recovering)
{
  if(!P->Forward || Recovering)return;
  if(P->Credit>=P->DelayUs)P->Credit-=P->DelayUs;
  if(P->PeakBatch<InBatch)P->PeakBatch=InBatch;
  P->Accepted++;
}
#endif
