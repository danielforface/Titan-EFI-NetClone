#define NC_BATCH_HOST_TEST
#define NC_REPLAY_HOST_TEST
#include "../NetClonePkg/NetCloneBatchRepair.h"
#include "../NetClonePkg/NetCloneReplayWindow.h"
#include <assert.h>
#include <stdio.h>
static NC_BATCH_QUEUE Q;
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
  assert(NcReplayEffectiveSlots(65536u,8192u)==8192u);
  assert(NcReplayNeedsCatchup(4000ull,0ull,8192u,1024u,0));
  assert(!NcReplayNeedsCatchup(1000ull,0ull,8192u,1024u,1));
  assert(NcReplayNeedsCatchup(42019ull,0ull,65536u,1024u,0));
  assert(NcReplayNeedsCatchup(18000ull,0ull,65536u,1024u,1));
  assert(!NcReplayNeedsCatchup(15000ull,0ull,65536u,1024u,1));
  puts("BATCH_26_PEER_COALESCING_RETRY_CREDIT_PASS");
  return 0;
}
