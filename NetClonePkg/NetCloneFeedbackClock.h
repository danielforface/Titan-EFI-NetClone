/** @file
 * Schedule existing cumulative NCFB v3 reports. No ledger advances here.
 * The wall-clock heartbeat stays authoritative for a stationary receiver.
 */
#ifndef NETCLONE_FEEDBACK_CLOCK_H
#define NETCLONE_FEEDBACK_CLOCK_H
#include "NetCloneRepairSchedule.h"
#include "NetCloneReplayWindow.h"
#include "NetCloneBatchRepair.h"

typedef struct {
  UINT64 LastSeq, DeliveredLocally, Errors, Early, TotalUs, PeakUs;
  UINT32 NormalStep, RecoveryStep, PhaseUs, RetryPending;
} NC_FEEDBACK_CLOCK;

/* A single dropped report should leave another report opportunity before
 * credit exhaustion. Vary the spacing by peer between 6/16 and 7/16 of
 * the applicable limit. Remaining headroom is for in-flight packets and
 * service latency. Large application stalls are still covered by replay. */
static inline UINT32 NcFeedbackStep(UINT32 Limit, UINT32 Mix)
{
  return Limit*6u/16u + Mix%(Limit/16u+1u);
}

static inline void NcFeedbackInit(NC_FEEDBACK_CLOCK *F, UINT32 ReceiverSlots,
                                   UINT32 Key)
{
  UINT32 Mix=NcRepairMix32(Key);
  UINT32 Slots=ReceiverSlots>=8192u && ReceiverSlots<=65536u?ReceiverSlots:8192u;
  F->LastSeq=F->DeliveredLocally=F->Errors=F->Early=F->TotalUs=F->PeakUs=0ull;
  F->RetryPending=0u;
  F->PhaseUs=Mix%25000u;
  F->NormalStep=NcFeedbackStep((Slots-NC_REPLAY_RESERVE_SLOTS)/2u,Mix);
  F->RecoveryStep=NcFeedbackStep(NC_BATCH_RECOVERY_CREDIT,Mix);
}

/* The server does not advertise its cache size. Seeing a valid hold head
 * exactly at a receiver's frontier with a large unreported advance can
 * indicate a smaller sender window. Fall back to the common minimum only
 * for this run. A marker never grants credit or advances sequence state. */
static inline void NcFeedbackAtHead(NC_FEEDBACK_CLOCK *F,UINT64 Expected,
                                    UINT32 Key)
{
  UINT32 SmallStep=NcFeedbackStep((8192u-NC_REPLAY_RESERVE_SLOTS)/2u,
                                  NcRepairMix32(Key));
  if(Expected>=F->LastSeq && Expected-F->LastSeq>=SmallStep &&
     F->NormalStep>SmallStep)F->NormalStep=SmallStep;
}

static inline int NcFeedbackEarly(const NC_FEEDBACK_CLOCK *F,UINT64 ElapsedUs,
                                  UINT64 Expected,UINT64 Head)
{
  /* One immediate first report, bounded retries even on local TX errors,
   * and a phase shift on the next periodic report to break lockstep. */
  if(F->RetryPending)return ElapsedUs>=10000ull+(F->PhaseUs%5000u);
  if(F->DeliveredLocally==1ull && ElapsedUs>=25000ull+F->PhaseUs)return 1;
  if(Expected<=F->LastSeq || ElapsedUs<2000ull+(F->PhaseUs%2000u))return 0;
  if(Head>F->LastSeq)
    return Expected>=Head || Expected-F->LastSeq>=F->RecoveryStep;
  return Expected-F->LastSeq>=F->NormalStep;
}

static inline void NcFeedbackResult(NC_FEEDBACK_CLOCK *F,UINT64 Expected,
                                     UINT64 DurationUs,int Success,int Early)
{
  F->TotalUs+=DurationUs;
  if(DurationUs>F->PeakUs)F->PeakUs=DurationUs;
  F->RetryPending=Success?0u:1u;
  if(!Success){F->Errors++;return;}
  if(Early)F->Early++;
  F->LastSeq=Expected;
  F->DeliveredLocally++;
}
#endif
