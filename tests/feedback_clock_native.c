/* Deterministic feedback/credit model, not a measured link or a UEFI run.
 * Saturated source, no data loss or disk stalls, 8 records every 100 us,
 * 1 ms controls, optional loss of every 17th periodic report per receiver.
 * Recovery run isolates a saturated queue below a known exclusive head.
 */
#define NC_BATCH_HOST_TEST
#define NC_REPAIR_HOST_TEST
#define NC_REPLAY_HOST_TEST
#include "../NetClonePkg/NetCloneFeedbackClock.h"
#include <stdio.h>
#include <assert.h>

typedef struct {
  NC_FEEDBACK_CLOCK Clock;
  UINT64 LastUs, AtServer, Pending, Due;
} RECEIVER;

typedef struct {
  UINT32 Ticks, Held, Reports;
} TRIAL;

static NC_BATCH_QUEUE Q;

static TRIAL model(UINT32 Peers,UINT32 Slots,int Recovery,int Early,int Drop)
{
  RECEIVER Rx[128]={0};
  TRIAL Result={0};
  UINT64 Seq=0ull,Head=Recovery?24576ull:0ull;
  UINT32 I,Holding=0u;
  for(I=0u;I<Peers;I++) {
    NcFeedbackInit(&Rx[I].Clock,Slots,0xC0A80A64u+I);
    NcFeedbackResult(&Rx[I].Clock,0ull,0ull,1,0);
  }
  while(Seq<(Recovery?Head:65536ull)) {
    UINT64 Now=(UINT64)Result.Ticks*100ull;
    UINT64 Floor=Seq;
    assert(++Result.Ticks<100000u);
    for(I=0u;I<Peers;I++) {
      RECEIVER *R=Rx+I;
      NC_FEEDBACK_CLOCK *F=&R->Clock;
      UINT64 Delta=Now-R->LastUs;
      if(R->Due && Now>=R->Due) {
        R->AtServer=R->Pending;
        R->Due=0ull;
      }
      if(Delta>=50000ull || (Early && NcFeedbackEarly(F,Delta,Seq,Head))) {
        assert(!R->Due && Delta>=2000ull);
        R->LastUs=Now;
        NcFeedbackResult(F,Seq,0ull,1,Delta<50000ull);
        Result.Reports++;
        if(!Drop || F->DeliveredLocally%17ull!=3ull) {
          R->Due=Now+1000ull;
          R->Pending=Seq;
        }
      }
      if(Floor>R->AtServer)Floor=R->AtServer;
    }
    if(Recovery) {
      NcBatchRecoverySet(&Q,Floor);
      Holding=!NcBatchRecoveryAllows(&Q,Seq);
    } else if((Seq%NC_REPLAY_CHECK_INTERVAL)==0u) {
      Holding=NcReplayNeedsCatchup(Seq,Floor,Slots,
                                     NC_REPLAY_RESERVE_SLOTS,Holding);
    }
    if(Holding)Result.Held++;
    else Seq+=8ull;
  }
  return Result;
}

int main(void)
{
  const UINT32 Sizes[]={1,2,4,8,14,28,32,64,128};
  NC_FEEDBACK_CLOCK F;
  UINT32 I,J;
  for(I=0u;I<128u;I++) {
    NcFeedbackInit(&F,8192u,0xC0A80A64u+I);
    assert(F.NormalStep>=1344u && F.NormalStep<=1568u);
    assert(F.RecoveryStep>=384u && F.RecoveryStep<=448u);
    NcFeedbackResult(&F,20,5,1,0);
    assert(!NcFeedbackEarly(&F,1000,3000,0));
    assert(NcFeedbackEarly(&F,5000,20+F.NormalStep,0));
    assert(NcFeedbackEarly(&F,5000,20+F.RecoveryStep,3000));
    assert(NcFeedbackEarly(&F,5000,21,21));
    assert(!NcFeedbackEarly(&F,5000,20,3000));
    assert(!NcFeedbackEarly(&F,5000,19,3000));
    NcFeedbackResult(&F,3000,200,0,1);
    assert(F.LastSeq==20 && F.Errors==1 && F.Early==0 && F.TotalUs==205);
    assert(!NcFeedbackEarly(&F,9000,3000,3000));
    assert(NcFeedbackEarly(&F,15000,3000,3000));
    NcFeedbackResult(&F,3000,10,1,1);
    assert(F.LastSeq==3000 && F.PeakUs==200 && F.Early==1 && !F.RetryPending);
    assert(!NcFeedbackEarly(&F,49999,3000,3000));
    NcFeedbackInit(&F,65536u,I);
    NcFeedbackAtHead(&F,1,I);
    assert(F.NormalStep>8192u);
    NcFeedbackAtHead(&F,3584,I);
    assert(F.NormalStep<=1568u && F.LastSeq==0u);
  }
  for(I=0u;I<sizeof(Sizes)/sizeof(Sizes[0]);I++) {
    for(J=0u;J<2u;J++) {
      int Recovery;
      for(Recovery=0;Recovery<=1;Recovery++) {
        UINT32 Slots=Recovery?65536u:8192u;
        TRIAL Old=model(Sizes[I],Slots,Recovery,0,J);
        TRIAL New=model(Sizes[I],Slots,Recovery,1,J);
        assert(Old.Held>0u && New.Held==0u);
        if(Sizes[I]==28u)
          printf("FEEDBACK_MODEL peers=28 slots=%u repair=%d loss=%u oldTicks=%u newTicks=%u oldHeld=%u newHeld=%u oldReports=%u newReports=%u\n",
            Slots,Recovery,J,Old.Ticks,New.Ticks,Old.Held,New.Held,Old.Reports,New.Reports);
      }
    }
  }
  {TRIAL Large=model(28u,65536u,0,1,0);
   assert(Large.Held==0u && Large.Reports<=28u*17u);}
  puts("FEEDBACK_CREDIT_PHASE_ERROR_REPLAY_SCALE_PASS");
  return 0;
}
