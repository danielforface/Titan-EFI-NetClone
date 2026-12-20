/* Reconstruct field-observed governor inputs; no claim of physical speed.
 * Tests the actual production controller, not a separate controller model. */
#define NC_GOV_HOST_TEST
#define NC_FASTPATH_HOST_TEST
#include "../NetClonePkg/NetCloneGovernor.h"
#include "../NetClonePkg/NetCloneFastPath.h"
#include <assert.h>
#include <stdio.h>
static NC_GOV_STATE G;
static void report_all(UINT32 t,UINT64 seq,UINT32 pressure,UINT32 nacks){
  UINT32 i;
  for(i=1u;i<=26u;i++)
    assert(NcGovReport(&G,i,t,seq,pressure,nacks));
}
static void test_field_loss_epoch(void){
  UINT32 t,b=16u,old=3709u,oldBurst=16u;
  UINT64 seq=10000ull;
  UINT32 nacks=0u;
  NcGovInit(&G,1000u,26u,3709u);
  report_all(1250u,seq,14u,0u);
  (void)NcGovTune(&G,1250u);
  for(t=1500u;t<=2250u;t+=250u){
    seq+=100ull;nacks+=63u;
    report_all(t,seq,30u,nacks);
    (void)NcGovTune(&G,t);
    b=NcGovTuneBurst(&G,t,b);
    /* Reproduce old severe-loss policy: +50% per tick plus burst=4. */
    old=NcGovMin(old+NcGovMax(250u,old/2u),NC_GOV_MAX_DELAY_US);
    oldBurst=4u;
  }
  assert(G.WorstLossPermille==630u);
  assert(G.DelayUs==4636u && b==16u);
  assert(G.Backoffs==1u);
  printf("FIELD_EPOCH_26_CLIENTS oldDelay=%u oldBurst=%u newDelay=%u newBurst=%u oldNominalKiBs=%u newNominalKiBs=%u\n",old,oldBurst,G.DelayUs,b,NcFastpathNominalKiBps(1460u,oldBurst,old),NcFastpathNominalKiBps(1460u,b,G.DelayUs));
  for(t=2500u;t<=6000u;t+=250u){
    seq+=1000ull;
    report_all(t,seq,35u,nacks);
    (void)NcGovTune(&G,t);
    b=NcGovTuneBurst(&G,t,b);
  }
  assert(G.DelayUs<4636u && b==16u && G.StaleClients==0u);
  /* Fresh 95% pressure from ONE station still overrides loss hysteresis. */
  assert(NcGovReport(&G,1u,6250u,seq,95u,nacks));
  {
    UINT32 before=G.DelayUs;
    (void)NcGovTune(&G,6250u);
    b=NcGovTuneBurst(&G,6250u,b);
    assert(G.DelayUs>before && b==4u);
  }
}
static void test_smooth_pacing(void){
  UINT32 i,total=0u,groups=0u;
  assert(NcFastpathPaceGroup(3709u,16u)==1u);
  assert(NcFastpathPaceGroup(200u,16u)==4u);
  assert(NcFastpathPaceGroup(800u,16u)==2u);
  for(i=1u;i<=16u;i++){
    UINT32 budget=NcFastpathSpreadBudgetUs(3709u,16u,i);
    assert(budget==232u);
    total+=budget;groups++;
  }
  assert(groups==16u && total>=3709u && total<=3725u);
  total=groups=0u;
  for(i=1u;i<=16u;i++){
    UINT32 budget=NcFastpathSpreadBudgetUs(200u,16u,i);
    if(budget){assert(budget==50u);groups++;}
    total+=budget;
  }
  assert(total==200u && groups==4u);
  assert(NcFastpathSpreadBudgetUs(0u,16u,1ull)==0u);
  assert(NcFastpathSpreadBudgetUs(200u,0u,1ull)==0u);
  puts("SMOOTH_PACER_MAX_GROUP_4_RATE_CAP_PRESERVED_PASS");
}
int main(void){
  test_field_loss_epoch();
  test_smooth_pacing();
  puts("FIELD_GOVERNOR_LOSS_EPOCH_RECOVERY_PASS");
  return 0;
}
