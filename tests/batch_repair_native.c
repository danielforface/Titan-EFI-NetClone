#define NC_BATCH_HOST_TEST
#define NC_REPLAY_HOST_TEST
#define NC_GOV_HOST_TEST
#include "../NetClonePkg/NetCloneBatchRepair.h"
#include "../NetClonePkg/NetCloneReplayWindow.h"
#include "../NetClonePkg/NetCloneGovernor.h"
#include <assert.h>
#include <stdio.h>
static NC_BATCH_QUEUE Q;
static NC_GOV_STATE G;
int main(void){
  UINT8 Msg[NC_BATCH_BYTES];UINT64 Seq;UINT32 Key,i,k;
  NcBatchEncode(Msg,100000ull);
  assert(NcBatchBase(Msg)==100000ull);
  for(i=0;i<256u;i+=2u)NcBatchSet(Msg,i);
  for(k=1;k<=26u;k++)for(i=0;i<256u;i++)
    if(NcBatchWanted(Msg,i))NcBatchOffer(&Q,100000ull+i,k,100u);
  assert(Q.Count==128u&&Q.Coalesced==3200u);
  for(i=0;i<128u;i++){assert(NcBatchPop(&Q,&Seq,&Key));assert(Seq==100000ull+2ull*i);NcBatchDone(&Q,Seq,101u,1);}
  assert(Q.Count==0u&&Q.Sent==128u);
  assert(NcBatchOffer(&Q,100000ull,2u,110u)==0);
  assert(NcBatchOffer(&Q,100000ull,2u,122u)==1);
  assert(NcBatchPop(&Q,&Seq,&Key)&&Key==2u);
  NcBatchDone(&Q,Seq,123u,0);
  assert(NcBatchOffer(&Q,100000ull,2u,124u)==1);
  assert(NcBatchOffer(&Q,100000ull+NC_BATCH_QUEUE_SLOTS,2u,125u)==-1);
  assert(NcBatchPop(&Q,&Seq,&Key)&&Seq==100000ull);
  assert(NcBatchOffer(&Q,100000ull+NC_BATCH_QUEUE_SLOTS,2u,126u)==1);
  assert(NcBatchPeek(&Q,&Seq,&Key)&&Seq==100000ull+NC_BATCH_QUEUE_SLOTS);
  assert(NcBatchPop(&Q,&Seq,&Key));
  NcBatchFlight(&Q,Seq);
  assert(Q.InFlight==1u && Q.Count==0u);
  assert(NcBatchOffer(&Q,Seq,9u,130u)==0);
  assert(NcBatchOffer(&Q,Seq+NC_BATCH_QUEUE_SLOTS,9u,130u)==-1);
  NcBatchDone(&Q,Seq,135u,1);
  assert(Q.InFlight==0u&&Q.AsyncSent==1u);
  assert(NcBatchOffer(&Q,Seq,9u,134u)==0);
  assert(NcBatchOffer(&Q,Seq,9u,156u)==1);
  assert(NcBatchPop(&Q,&Seq,&Key));NcBatchFlight(&Q,Seq);
  NcBatchDone(&Q,Seq,157u,0);
  assert(Q.AsyncFailed==1u&&Q.InFlight==0u);
  assert(NcBatchOffer(&Q,Seq,9u,158u)==1);
  assert(NcReplayEffectiveSlots(65536u,8192u)==8192u);
  assert(NcReplayNeedsCatchup(4000ull,0ull,8192u,1024u,0));
  assert(!NcReplayNeedsCatchup(1000ull,0ull,8192u,1024u,1));
  assert(NcReplayNeedsCatchup(42019ull,0ull,65536u,1024u,0));
  assert(NcReplayNeedsCatchup(18000ull,0ull,65536u,1024u,1));
  assert(!NcReplayNeedsCatchup(15000ull,0ull,65536u,1024u,1));
  NcGovInit(&G,0u,26u,1000u);
  for(k=1u;k<=26u;k++){
    assert(NcGovReport(&G,k,100u,10ull,10u,0u));
    NcGovReportWindow(&G,k,100u,k==26u?16384u:65536u);
    if(k<26u)assert(G.ReceiveWindowSlots==8192u);
  }
  assert(G.ReceiveWindowSlots==16384u);
  NcGovReportWindow(&G,26u,200u,65536u);
  assert(G.ReceiveWindowSlots==16384u);
  NcGovReportWindow(&G,1u,200u,12345u);
  assert(G.ReceiveWindowSlots==16384u);
  assert(NcBatchRetryUs(0u,1u)==20000u);
  assert(NcBatchRetryUs(8000u,2u)==40000u);
  assert(NcBatchRetryUs(35000u,1u)==70000u);
  assert(NcBatchRetryUs(35000u,3u)==100000u);
  assert(NcBatchRetryUs(0u,16u)==100000u);
  assert(NcBatchRttUpdate(10000u,18000u)==11000u);
  assert(NcBatchRttUpdate(11000u,200000u)==11000u);
  /* Model a frozen 27-peer cohort with a 16K outstanding suffix.
   * Repeated bitmap reports cannot turn one recovery span into a storm. */
  {
    UINT64 Base=90000000ull;UINT32 ms,peer;
    static NC_BATCH_QUEUE R;
    NcBatchRecoverySet(&R,Base);
    assert(NcBatchOffer(&R,Base-1ull,1u,100u)==0);
    assert(NcBatchOffer(&R,Base+NC_BATCH_RECOVERY_CREDIT,1u,100u)==0);
    for(i=0;i<NC_BATCH_BITS;i++)assert(NcBatchOffer(&R,Base+i,1u,100u)==1);
    while(NcBatchPop(&R,&Seq,&Key))NcBatchDone(&R,Seq,101u,1);
    for(ms=102u;ms<601u;ms+=10u)
      for(peer=1u;peer<=27u;peer++)
        for(i=0u;i<NC_BATCH_BITS;i++)
          assert(NcBatchOffer(&R,Base+i,peer,ms)==0);
    assert(R.Count==0u&&R.Sent==NC_BATCH_BITS);
    assert(NcBatchOffer(&R,Base,1u,601u)==1);
    assert(NcBatchPop(&R,&Seq,&Key));NcBatchDone(&R,Seq,602u,1);
    assert(NcBatchOffer(&R,Base,1u,1000u)==0);
    assert(NcBatchOffer(&R,Base+NC_BATCH_BITS,1u,1000u)==1);
    NcBatchRecoverySet(&R,Base+NC_BATCH_BITS);
    assert(!NcBatchRecoveryAllows(&R,Base));
    assert(NcBatchRecoveryAllows(&R,Base+NC_BATCH_BITS));
    assert(NcBatchOffer(&R,Base+NC_BATCH_BITS,2u,1001u)==0);
    NcBatchRecoveryClear(&R);
    assert(NcBatchOffer(&R,Base,1u,1001u)==1);
    assert(NcBatchRecoveryAllows(&R,Base+20000ull));
  }
  puts("RECOVERY_CREDIT_27_PEER_REPAIR_STORM_PASS");
  puts("BATCH_26_PEER_COALESCING_RETRY_CREDIT_PASS");
  return 0;
}
