/* Repro of 27 synchronized clients retransmitting the SAME gap.
 * The first missing sequence is congestion evidence. Subsequent requests
 * for the same sequence are retries, not 27 new losses every 250 ms.
 * Recovery is permitted only with fresh reports and low buffer usage. */
#define NC_GOV_HOST_TEST
#include "../NetClonePkg/NetCloneGovernor.h"
#include <assert.h>
#include <stdio.h>
static NC_GOV_STATE S;
int main(void) {
  UINT32 i,t,b=4u,FirstDelay;
  NcGovInit(&S,1000u,27u,1000u);
  for(i=1u;i<=27u;i++)
    assert(NcGovReport(&S,i,1100u,5000ull,5u,0u));
  (void)NcGovTune(&S,1500u);
  for(i=1u;i<=27u;i++)
    assert(NcGovReport(&S,i,1700u,5000ull,5u,12u));
  FirstDelay=NcGovTune(&S,1800u);
  assert(FirstDelay>1000u);
  assert(S.RecentNacks==324u);
  /* Twenty-second storm of 27 synchronized retries, 12 per client.
   * No new sequence loss has been detected; the governor MUST recover
   * and keep NACK retry traffic observable, not erase it from metrics. */
  for(t=2050u;t<=22050u;t+=250u) {
    for(i=1u;i<=27u;i++)
      assert(NcGovReport(&S,i,t,5000ull,5u,
             12u+(t-1800u)/250u*12u));
    (void)NcGovTune(&S,t);
    b=NcGovTuneBurst(&S,t,b);
  }
  assert(S.RepeatedNacks>10000ull);
  assert(S.StaleClients==0u);
  assert(S.DelayUs<FirstDelay);
  assert(b>4u);
  /* A genuinely new missing gap at seq 5001 must still back off. */
  for(i=1u;i<=27u;i++)
    assert(NcGovReport(&S,i,22500u,5001ull,5u,2000u));
  {
    UINT32 Before=S.DelayUs;
    (void)NcGovTune(&S,22500u);
    assert(S.DelayUs>Before);
  }
  /* Real RAM pressure always overrides duplicate-loss suppression. */
  for(i=1u;i<=27u;i++)
    assert(NcGovReport(&S,i,23000u,5001ull,95u,2012u));
  {
    UINT32 Before=S.DelayUs;
    (void)NcGovTune(&S,23000u);
    assert(S.DelayUs>Before);
  }
  puts("GOVERNOR_27_CLIENT_REPEAT_NACK_RECOVERY_AND_REAL_PRESSURE_PASS");
  return 0;
}
