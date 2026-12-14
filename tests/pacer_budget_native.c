/* Deterministic virtual clock validates *production* pacing-budget math.
 * No synthetic throughput value is presented as a physical NIC result. */
#define NC_FASTPATH_HOST_TEST
#include "../NetClonePkg/NetCloneFastPath.h"
#include <assert.h>
#include <stdio.h>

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
int main(void) {
  CLOCK C={0};
  UINT64 Actual;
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
