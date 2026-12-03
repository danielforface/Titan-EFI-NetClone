/* CI numerical reconstruction of the actual production Governor and
 * multicast pacer. Not a synthetic speed benchmark or evidence of physical
 * NIC throughput. Compile with strict warnings, no firmware dependency. */
#define NC_GOV_HOST_TEST
#define NC_FASTPATH_HOST_TEST
#include "../NetClonePkg/NetCloneGovernor.h"
#include "../NetClonePkg/NetCloneFastPath.h"
#include <assert.h>
#include <stdio.h>

static NC_GOV_STATE G;
static void absent_feedback(UINT32 Fleet) {
  UINT32 d;
  NcGovInit(&G,1000u,Fleet,1000u);
  d=NcGovTune(&G,1500u);
  assert(d==1000u);
  assert(NcGovTuneBurst(&G,1500u,16u)==4u);
  /* Lack of fresh reports is not a safe signal for acceleration. */
  d=NcGovTune(&G,5000u);
  assert(d>1000u);
  assert(G.ReportingClients==0u);
  assert(G.StaleClients==Fleet);
  printf("FEEDBACK_ABSENT fleet=%u actualGovernorDelay=%u burst=4 (fail-closed)\n",Fleet,d);
}
static void fresh_feedback(UINT32 Fleet) {
  UINT32 t,b=4u,i,d;
  UINT64 seq=1000ull;
  NcGovInit(&G,1000u,Fleet,1000u);
  for(t=1250u;t<=30000u;t+=250u) {
    seq+=256ull;
    for(i=1u;i<=Fleet;i++)
      assert(NcGovReport(&G,i,t,seq,5u,0u));
    d=NcGovTune(&G,t);
    b=NcGovTuneBurst(&G,t,b);
  }
  assert(d==NC_GOV_MIN_DELAY_US);
  assert(b==16u);
  assert(G.ReportingClients==Fleet&&G.StaleClients==0u);
  printf("FEEDBACK_HEALTHY fleet=%u delayUs=%u burst=%u nominalPayloadKiBps=%u\n",
         Fleet,d,b,NcFastpathNominalKiBps(1460u,b,d));
}
static void one_missing_in_28(void) {
  UINT32 t,i,b=4u;
  UINT64 seq=1000ull;
  NcGovInit(&G,1000u,28u,1000u);
  /* 27 machines look excellent; ONE missing report keeps global
   * multicast burst clamped to four under the current safety policy. */
  for(t=1500u;t<=12000u;t+=250u) {
    seq+=256ull;
    for(i=1u;i<=27u;i++)
      assert(NcGovReport(&G,i,t,seq,5u,0u));
    (void)NcGovTune(&G,t);
    b=NcGovTuneBurst(&G,t,b);
    assert(b==4u);
  }
  assert(G.ReportingClients==27u && G.StaleClients==1u);
  assert(G.DelayUs>1000u);
  printf("ONE_STALE_OF_28 reports=%u stale=%u delayUs=%u burst=%u nominalKiBps=%u\\n",
         G.ReportingClients,G.StaleClients,G.DelayUs,b,
         NcFastpathNominalKiBps(1460u,b,G.DelayUs));
}
static void fake_async_pressure_destroys_rate(void) {
  UINT32 t,i,b=4u;
  UINT64 seq=0ull;
  NcGovInit(&G,1000u,28u,1000u);
  for(t=1250u;t<=12000u;t+=250u) {
    seq+=256ull;
    for(i=1u;i<=28u;i++)
      assert(NcGovReport(&G,i,t,seq,65u,0u));
    (void)NcGovTune(&G,t);
    b=NcGovTuneBurst(&G,t,b);
  }
  assert(G.ReportingClients==28u && G.StaleClients==0u);
  assert(G.DelayUs==NC_GOV_MAX_DELAY_US && b==4u);
  printf("BUG_REPRO_BLOCKIO2_FAKE_65PCT delayUs=%u burst=%u nominalPayloadKiBps=%u\\n",
      G.DelayUs,b,NcFastpathNominalKiBps(1460u,b,G.DelayUs));
  NcGovInit(&G,1000u,28u,1000u);
  seq=0ull;b=4u;
  for(t=1250u;t<=30000u;t+=250u) {
    seq+=256ull;
    for(i=1u;i<=28u;i++)
      assert(NcGovReport(&G,i,t,seq,5u,0u));
    (void)NcGovTune(&G,t);
    b=NcGovTuneBurst(&G,t,b);
  }
  assert(G.DelayUs==NC_GOV_MIN_DELAY_US && b==16u);
  printf("FIX_REAL_5PCT_28_CLIENTS delayUs=%u burst=%u nominalPayloadKiBps=%u\\n",
      G.DelayUs,b,NcFastpathNominalKiBps(1460u,b,G.DelayUs));
}
int main(void) {
  const UINT32 nominal=NcFastpathNominalKiBps(1460u,4u,1000u);
  const UINT32 theoretical=(UINT32)((4ull*1460ull*1000000ull)/(1000ull*1024ull));
  assert(nominal==5703u&&theoretical==5703u);
  /* One multicast stream, irrespective of READY cohort size. */
  printf("PACE_BASELINE payloadBytes=1460 burst=4 delayUs=1000 nominalKiBps=%u\n",nominal);
  absent_feedback(1u);absent_feedback(28u);
  one_missing_in_28();
  fake_async_pressure_destroys_rate();
  fresh_feedback(1u);fresh_feedback(28u);
  /* A 5s real-world observation of 0.7-7 MiB/s cannot be explained
   * by theoretical PHY capacity alone: we need separate measured time
   * in pacing vs EFI Poll vs client feedback, not raw arrival counts. */
  puts("NC_28_CLIENT_CAUSAL_GOVERNOR_PASS");
  return 0;
}
