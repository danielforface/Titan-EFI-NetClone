/** Receiver observations only. No field in this structure grants credit,
 * requests a repair, accepts data or changes a retransmit timer.
 * Each real request is for [ExpectedSeq,ExpectedSeq+255], or ExpectedSeq
 * itself on a tail probe. ExpectedSeq never decreases within a real epoch.
 * Thus a new absolute sequence reusing a slot makes the old one permanently
 * ineligible for another request. The tags also deduplicate across formats.
 */
#ifndef NETCLONE_RX_DIAGNOSTICS_H
#define NETCLONE_RX_DIAGNOSTICS_H
#include "NetCloneBatchRepair.h"

typedef struct {
  UINT64 Seq[NC_BATCH_BITS], Hits[NC_BATCH_BITS];
  UINT64 First, Repeat, FirstSeq, LastNew, LastRepeat;
  UINT64 MaxRepeats, MostRepeated, NewRuns, NewRun, MaxRun, MaxRunStart;
  UINT64 Probes, MaxAhead, OutOfWindow, ReorderPeak;
  UINT64 StartUs, LastWorkerUs, WorkerGapUs;
} NC_RX_DIAGNOSTICS;

static inline void NcRxDiagRequest(NC_RX_DIAGNOSTICS *D,UINT64 Seq)
{
  UINT32 I=(UINT32)(Seq%NC_BATCH_BITS);
  if(D->Hits[I] && D->Seq[I]==Seq) {
    D->Repeat++;
    D->LastRepeat=Seq;
    if(D->Hits[I]>D->MaxRepeats) {
      D->MaxRepeats=D->Hits[I];
      D->MostRepeated=Seq;
    }
    D->Hits[I]++;
    return;
  }
  D->Seq[I]=Seq;
  D->Hits[I]=1ull;
  /* Runs refer to adjacent FIRST requests in request order, even across
   * bitmap boundaries. Repeated requests do not break a first-only run. */
  if(!D->First)D->FirstSeq=Seq;
  if(!D->First || Seq<=D->LastNew || Seq-D->LastNew!=1ull) {
    D->NewRuns++;
    D->NewRun=0ull;
  }
  D->LastNew=Seq;
  D->First++;
  if(++D->NewRun>D->MaxRun) {
    D->MaxRun=D->NewRun;
    D->MaxRunStart=Seq-(D->NewRun-1ull);
  }
}

static inline void NcRxDiagBitmap(NC_RX_DIAGNOSTICS *D,const UINT8 *Msg)
{
  UINT64 Base=NcBatchBase(Msg);
  UINT32 Bit;
  for(Bit=0;Bit<NC_BATCH_BITS;Bit++) {
    if((Bit&7u)==0u && !Msg[12u+(Bit>>3)]){Bit+=7u;continue;}
    if(NcBatchWanted(Msg,Bit) && Base<=~0ull-Bit)
      NcRxDiagRequest(D,Base+Bit);
  }
}

static inline void NcRxDiagWorker(NC_RX_DIAGNOSTICS *D,UINT64 Now)
{
  if(D->LastWorkerUs && Now>=D->LastWorkerUs &&
     Now-D->LastWorkerUs>D->WorkerGapUs)D->WorkerGapUs=Now-D->LastWorkerUs;
  D->LastWorkerUs=Now;
}
#endif
