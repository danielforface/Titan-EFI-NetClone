/* Deterministic virtual clock validates *production* pacing-budget math.
 * No synthetic throughput value is presented as a physical NIC result. */
#define NC_FASTPATH_HOST_TEST
#include "../NetClonePkg/NetCloneFastPath.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#define NC_BATCH_HOST_TEST
#include "../NetClonePkg/NetCloneBatchRepair.h"
#include "../NetClonePkg/NetCloneRepairPace.h"

/* Deterministic queue test. A missing run requested by all peers is paid
 * for once. The forward head never moves during the service loop. */
static void repair_fanout(UINT32 peers,UINT32 delay,UINT32 burst) {
  static NC_BATCH_QUEUE q;
  NC_REPAIR_PACE p={0};
  UINT32 i,k,group=NcFastpathPaceGroup(delay,burst);
  UINT64 now=0ull;
  memset(&q,0,sizeof(q));
  p.Forward=TRUE;
  for(k=1u;k<=peers;k++)
    for(i=0u;i<64u;i++)
      assert(NcBatchOffer(&q,1000ull+i,k,0u)==(int)(k==1u));
  assert(q.Count==64u && q.Coalesced==(peers-1u)*64u);
  /* EFI_NOT_READY leaves the head and its credit available. */
  assert(NcRepairPaceAllowance(&p,now,delay,burst,0)==1u);
  assert(NcRepairPaceAllowance(&p,now,delay,burst,0)==1u);
  while(q.Count){
    UINT32 allowance=NcRepairPaceAllowance(&p,now,delay,burst,0);
    assert(allowance<=group);
    for(i=0u;i<allowance && q.Count;i++){
      UINT64 seq;UINT32 key;
      assert(NcBatchPop(&q,&seq,&key));
      assert(seq==1000ull+p.Accepted && key==1u);
      NcBatchFlight(&q,seq);
      NcRepairPaceAccepted(&p,i+1u,0);
      NcBatchDone(&q,seq,(UINT32)(now/1000u),1);
    }
    assert(p.Accepted<=1ull+now*burst/delay);
    if(!q.Count)break;
    now+=(delay*group+burst-1u)/burst;
    assert(now<=64ull*delay);
  }
  assert(p.Accepted==64u && q.InFlight==0u && q.Sent==64u && p.PeakBatch==group);
  printf("REPAIR_WALL_MODEL peers=%u delay=%u burst=%u peak=%u accepted=64 spanUs=%llu\n",
         peers,delay,burst,p.PeakBatch,(unsigned long long)now);
}
static void repair_edges(void) {
  NC_REPAIR_PACE p={0};
  p.Forward=TRUE;
  assert(NcRepairPaceAllowance(&p,0ull,1000u,4u,0)==1u);
  NcRepairPaceAccepted(&p,1u,0);
  assert(!NcRepairPaceAllowance(&p,249ull,1000u,4u,0));
  assert(NcRepairPaceAllowance(&p,250ull,1000u,4u,0)==1u);
  assert(!NcRepairPaceAllowance(&p,251ull,200u,16u,0));
  assert(NcRepairPaceAllowance(&p,100000000000ull,200u,16u,0)==4u);
  for(UINT32 i=1u;i<=4u;i++)NcRepairPaceAccepted(&p,i,0);
  assert(!NcRepairPaceAllowance(&p,100000000000ull,200u,16u,0));
  assert(NcRepairPaceAllowance(&p,100000000000ull,200u,16u,1)==64u);
  NcRepairPaceAccepted(&p,2u,1);
  p.Forward=FALSE;
  assert(NcRepairPaceAllowance(&p,100000000000ull,200u,16u,0)==64u);
  NcRepairPaceAccepted(&p,3u,0);
  assert(p.Accepted==5u && p.DeferredCalls==3u);
}


typedef struct {
  UINT64 NowUs, ServiceUs, PollUs, SleptUs;
  UINT32 ServiceCalls,PollCalls;
} CLOCK;

static UINT64 pace_budget(CLOCK *C,UINT32 BudgetUs,
                          UINT32 ServiceUs,UINT32 PollUs) {
  UINT64 Beginning=C->NowUs;
  UINT32 Remaining=BudgetUs;
  while(Remaining!=0u) {
    UINT32 Step;
    C->NowUs+=ServiceUs;C->ServiceUs+=ServiceUs;C->ServiceCalls++;
    C->NowUs+=PollUs;C->PollUs+=PollUs;C->PollCalls++;
    Remaining=NcFastpathPaceRemainingUs(BudgetUs,C->NowUs-Beginning);
    if(!Remaining)break;
    Step=Remaining>200u?200u:Remaining;
    C->NowUs+=Step;C->SleptUs+=Step;
    Remaining=NcFastpathPaceRemainingUs(BudgetUs,C->NowUs-Beginning);
  }
  return C->NowUs-Beginning;
}
static UINT64 old_double_charge(UINT32 BudgetUs,UINT32 ServiceUs,UINT32 PollUs) {
  UINT32 Remaining=BudgetUs;
  UINT64 NowUs=0ull;
  while(Remaining) {
    UINT32 Step=Remaining>200u?200u:Remaining;
    NowUs+=(UINT64)ServiceUs+(UINT64)PollUs+(UINT64)Step;
    Remaining-=Step;
  }
  return NowUs;
}
static void measured_loss(void) {
  static NC_BATCH_QUEUE q;
  NC_REPAIR_PACE p={0};
  UINT64 seq,head=0ull,now=1000ull;
  UINT32 key,i;
  p.Forward=TRUE;
  assert(NcBatchOffer(&q,0ull,27u,0u)==1);
  assert(NcBatchSampleGap(&q,0ull));
  assert(!NcBatchSampleGap(&q,0ull));
  assert(NcBatchPop(&q,&seq,&key));
  NcBatchDone(&q,seq,5u,0);
  assert(NcBatchOffer(&q,0ull,1u,30u)==1);
  assert(!NcBatchSampleGap(&q,0ull));
  assert(NcBatchPop(&q,&seq,&key));
  assert(NcBatchOffer(&q,65536ull,1u,50u)==1);
  assert(NcBatchSampleGap(&q,65536ull));
  NcRepairSample(&p,now,head);
  p.NewGaps=16ull;
  NcRepairSample(&p,now+=125000ull,head+=5000ull);
  assert(!p.Cuts && !p.MinIntervalUs);
  p.NewGaps+=64ull;
  NcRepairSample(&p,now+=125000ull,head+=1000ull);
  assert(p.Cuts==1ull && p.MinIntervalUs==141u);
  assert(NcRepairDelay(&p,200u,16u)==2256u);
  assert(NcRepairDelay(&p,10000u,4u)==10000u);
  p.Accepted=100ull;
  assert(NcRepairJointBudget(&p,141u,2256u,16u)==282u);
  assert(p.Accepted-p.Charged<=16ull);
  p.NewGaps+=64ull;
  NcRepairSample(&p,now+=125000ull,head+=1000ull);
  assert(p.Cuts==1ull);
  for(i=0u;i<480u;i++)NcRepairSample(&p,now+=125000ull,head+=1000ull);
  assert(p.Cuts==1ull && p.Probes && !p.MinIntervalUs);
  p.NewGaps+=1000ull;
  NcRepairSample(&p,now+2000000ull,head+2000ull);
  assert(p.Cuts==1ull);
  memset(&p,0,sizeof(p));
  NcRepairSample(&p,1000ull,0ull);
  p.NewGaps=32ull;
  NcRepairSample(&p,50999ull,384ull);
  assert(!p.Cuts);
  NcRepairSample(&p,51000ull,384ull);
  assert(p.Cuts==1ull && p.MinIntervalUs>130u);
  /* Sparse isolated gap, quick release only when the repair pipe
   * has gone quiet. Dense loss retains the longer observation window. */
  memset(&p,0,sizeof(p));
  NcRepairSample(&p,1000ull,100000ull);
  p.NewGaps=32ull;
  NcRepairSample(&p,126000ull,101000ull);
  assert(p.Cuts==1ull && p.MinIntervalUs==141u);
  for(i=1;i<=6u;i++) {
    p.Accepted++;
    NcRepairSample(&p,126000ull+i*125000ull,101000ull+i*1000ull);
  }
  assert(p.Probes==0ull);
  NcRepairSample(&p,1001000ull,108000ull);
  assert(p.Probes==1ull && p.MinIntervalUs==123u);
  puts("NC_MEASURED_LOSS_SHARED_BUDGET_PASS");
}
int main(void) {
  CLOCK C={0};
  UINT64 Actual;
  measured_loss();
  repair_edges();
  repair_fanout(1u,1000u,4u);
  repair_fanout(2u,1000u,8u);
  repair_fanout(2u,1000u,16u);
  repair_fanout(28u,200u,16u);
  repair_fanout(128u,20000u,4u);
  Actual=pace_budget(&C,1000u,250u,100u);
  assert(Actual==1000ull);
  assert(C.ServiceCalls==2u&&C.PollCalls==2u);
  assert(C.ServiceUs==500ull&&C.PollUs==200ull&&C.SleptUs==300ull);
  assert(old_double_charge(1000u,250u,100u)==2750ull);
  printf("PACE_CAUSAL serviceUs=250 pollUs=100 targetUs=1000 oldWallUs=2750 newWallUs=%llu\\n",
         (unsigned long long)Actual);
  C=(CLOCK){0};
  Actual=pace_budget(&C,1000u,950u,200u);
  assert(Actual==1150ull&&C.SleptUs==0ull);
  assert(old_double_charge(1000u,950u,200u)==6750ull);
  C=(CLOCK){0};
  Actual=pace_budget(&C,200u,0u,0u);
  assert(Actual==200ull&&C.ServiceCalls==1u);
  puts("NC_PACER_DOUBLE_CHARGE_ELIMINATION_PASS");
  return 0;
}
