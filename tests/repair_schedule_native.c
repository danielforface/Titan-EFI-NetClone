/* Host regression of real portable repair scheduling policy. */
#define NC_REPAIR_HOST_TEST
#include "../NetClonePkg/NetCloneRepairSchedule.h"
#include <assert.h>
#include <stdio.h>
static UINT32 key(unsigned int x){return (192u<<24)|(168u<<16)|(10u<<8)|x;}
int main(void){
  unsigned int i,bins[10]={0},max=0,nonempty=0;
  UINT64 seq=123456789ull;
  assert(NcRepairFirstRequestAfterUs(key(100),seq)>=10000ull);
  assert(NcRepairFirstRequestAfterUs(key(100),seq)<=48000ull);
  assert(NcRepairJitterUs(key(100),seq)==NcRepairJitterUs(key(100),seq));
  for(i=100u;i<127u;i++){
    UINT32 t=NcRepairJitterUs(key(i),seq);
    assert(t<=NC_REPAIR_MAX_JITTER_US);
    bins[t/4000u]++;
  }
  for(i=0u;i<10u;i++){
    if(bins[i])nonempty++;
    if(bins[i]>max)max=bins[i];
  }
  assert(nonempty>=6u); /* 27 simultaneous peers are not one synchronized wave */
  assert(max<15u);
  assert(NcRepairCanContinue(0u,1000000ull)); /* first pending RX gets service */
  assert(NcRepairCanContinue(1u,1999ull));
  assert(!NcRepairCanContinue(1u,2000ull));
  assert(!NcRepairCanContinue(NC_REPAIR_CTRL_RX_MAX,0ull));
  puts("REPAIR_STAGGER_27_CLIENTS_AND_BOUNDED_SERVICE_PASS");
  return 0;
}
