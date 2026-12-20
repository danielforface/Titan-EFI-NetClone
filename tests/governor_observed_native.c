/* Real production observed controller, including persistent misleading NACKs. */
#define NC_GOV_HOST_TEST
#include "../NetClonePkg/NetCloneGovernor.h"
#include <assert.h>
#include <stdio.h>
static NC_GOV_STATE G;
static UINT32 burst;
static UINT64 head;
static UINT32 nacks;
static void epoch(UINT32 t,UINT64 advance,UINT32 lag,UINT32 pressure,UINT32 dn,UINT32 count) {
  UINT32 k;
  head+=advance;
  nacks+=dn;
  NcGovObserveStream(&G,head,64512u);
  for(k=1u;k<=count;k++)
    assert(NcGovReport(&G,k,t,head-lag,pressure,nacks));
  (void)NcGovTune(&G,t);
  burst=NcGovTuneBurst(&G,t,burst);
}
int main(void) {
  UINT32 t,old;
  head=1000ull;nacks=0u;burst=4u;
  NcGovInit(&G,1000u,26u,20000u);
  epoch(2000u,1000ull,100u,30u,0u,26u);
  /* Field symptom: 1000/1000 diagnostic, but every receiver advances,
   * replay debt stays small. This MUST NOT create a permanent 20ms clamp. */
  for(t=3000u;t<=32000u;t+=1000u)
    epoch(t,200ull,100u,30u,250u,26u);
  assert(G.WorstLossPermille==1000u);
  assert(G.DelayUs==NC_GOV_MIN_DELAY_US && burst==16u);
  printf("OBSERVED_26_PEER_PERSISTENT_NACK_ESCAPE delay=%u burst=%u lossDiagnostic=%u\n",G.DelayUs,burst,G.WorstLossPermille);
  old=G.DelayUs;
  epoch(33000u,1000ull,100u,95u,0u,26u);
  assert(G.DelayUs>old&&burst==4u&&G.DecisionReason==NC_GOV_REASON_PRESSURE);
  for(t=34000u;t<=60000u;t+=1000u)
    epoch(t,1000ull,100u,20u,0u,26u);
  assert(G.DelayUs==NC_GOV_MIN_DELAY_US&&burst==16u);
  old=G.DelayUs;
  epoch(61000u,55000ull,50000u,5u,0u,26u);
  assert(G.DelayUs>old&&G.DecisionReason==NC_GOV_REASON_DEBT);
  /* A stalled or missing station still controls safety. */
  old=G.DelayUs;
  epoch(62000u,1000ull,50000u,5u,0u,25u);
  epoch(63000u,1000ull,50000u,5u,0u,25u);
  epoch(64000u,1000ull,50000u,5u,0u,25u);
  assert(G.StaleClients==1u&&G.DelayUs>old&&burst==4u);
  head=1000ull;nacks=0u;burst=16u;
  NcGovInit(&G,1000u,26u,2000u);
  epoch(2000u,1000ull,100u,20u,0u,26u);
  epoch(3000u,1000ull,100u,20u,0u,26u);
  assert(G.ProbeActive);
  old=G.ProbeBaseDelay;
  epoch(4000u,100ull,100u,20u,0u,26u);
  assert(G.DelayUs==old&&G.DecisionReason==NC_GOV_REASON_ROLLBACK);
  epoch(5000u,1000ull,100u,20u,0u,26u);
  assert(G.ProbeActive&&G.DelayUs<old);
  /* A burst-only probe must restore BOTH actuators, not merely delay. */
  head=1000ull;nacks=0u;burst=4u;
  NcGovInit(&G,1000u,26u,2000u);
  epoch(2000u,1000ull,100u,20u,0u,26u);
  epoch(3000u,1000ull,100u,20u,0u,26u);
  assert(burst==8u&&G.DelayUs==2000u);
  epoch(4000u,100ull,100u,20u,0u,26u);
  assert(burst==4u&&G.DelayUs==2000u&&G.DecisionReason==NC_GOV_REASON_ROLLBACK);
  /* Healthy fast cohort, an advancing receiver with rising backlog,
   * then a fast catch-up. The safety guard would hold at 32256. */
  head=100000ull;nacks=0u;burst=16u;
  NcGovInit(&G,1000u,4u,200u);
  epoch(2000u,5000ull,8000u,10u,0u,4u);
  assert(!G.CreditIntervalUs);
  epoch(3000u,8000ull,12000u,10u,0u,4u);
  assert(G.CreditIntervalUs==1000000u/(4000u+(32256u-12000u)/4u));
  assert(G.CreditEpochs==1u);
  epoch(4000u,18000ull,26000u,10u,0u,4u);
  assert(G.CreditIntervalUs==1000000u/3750u && G.CreditPeakUs==G.CreditIntervalUs);
  epoch(5000u,5000ull,100u,10u,0u,4u);
  assert(!G.CreditIntervalUs && G.CreditEpochs==2u);
  assert(!NcGovCreditUs(7168u,1000ull,900ull,50000ull));
  assert(!NcGovCreditUs(7168u,1000ull,3000ull,0ull));
  assert(NcGovCreditUs(7168u,2000ull,3200ull,1ull)==400u);
  assert(NcGovCreditUs(7168u,2000ull,3200ull,77000ull)==13u);
  NcGovInit(&G,0u,1u,200u);
  assert(!G.CreditPeakUs && !G.CreditEpochs && !G.CreditIntervalUs);
  puts("CREDIT_BEFORE_HARD_HOLD_PASS");
  puts("OBSERVED_PROBE_ROLLBACK_RETRY_PRESSURE_STALE_DEBT_PASS");
  return 0;
}
