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
  BOOLEAN Forward;
} NC_REPAIR_PACE;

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
