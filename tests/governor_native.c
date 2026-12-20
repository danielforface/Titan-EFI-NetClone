#define NC_GOV_HOST_TEST
#include "../NetClonePkg/NetCloneGovernor.h"
#include <assert.h>
#include <stdio.h>

static NC_GOV_STATE G; /* memory-intensive cohort table stays out of stack */

static void verify_capacity_and_dedupe(void) {
  UINT32 i;
  NcGovInit(&G, 1000u, 64u, 4000u);
  for (i = 1; i <= 64u; i++)
    assert(NcGovReport(&G, i, 1200u, 200ull, 10u, 0u));
  assert(NcGovTune(&G, 1500u) <= 4000u);
  assert(G.ReportingClients == 64u && G.StaleClients == 0u);
  assert(NcGovShouldRepair(&G, 1u, 99ull, 1510u));
  assert(!NcGovShouldRepair(&G, 1u, 99ull, 1530u));
  assert(NcGovShouldRepair(&G, 2u, 99ull, 1530u)); /* independent peers */
  assert(NcGovShouldRepair(&G, 1u, 99ull, 1810u)); /* expiry */
  assert(G.SuppressedRepairs == 1u);
}
static void verify_worst_receiver_caps_rate(void) {
  UINT32 i, before;
  NcGovInit(&G, 1000u, 64u, 4000u);
  for (i = 1; i <= 64u; i++)
    assert(NcGovReport(&G, i, 1200u, 100u, 10u, 0u));
  before = NcGovTune(&G, 1500u);
  assert(NcGovReport(&G, 37u, 1700u, 101u, 90u, 12u));
  assert(NcGovTune(&G, 1800u) > before);
  assert(G.PeakBufferPct == 90u && G.LimitingClientKey == 37u);
  assert(G.RecentNacks == 12u);
}
static void verify_slow_start_and_recovery(void) {
  UINT32 i, before;
  NcGovInit(&G, 1000u, 64u, 4000u);
  assert(NcGovTune(&G, 3000u) == 4000u); /* no-feedback -> no acceleration */
  assert(NcGovTune(&G, 4500u) > 4000u); /* expected peers absent -> backoff */
  before = G.DelayUs;
  for (i = 1; i <= 64u; i++)
    assert(NcGovReport(&G, i, 4600u, 100u, 5u, 0u));
  assert(NcGovTune(&G, 6000u) < before); /* recent clear reports -> recovery */
}
static void verify_stale_and_invalid_feedback(void) {
  NcGovInit(&G, 0u, 1u, 4000u);
  assert(!NcGovReport(&G, 1u, 10u, 10u, 101u, 0u));
  assert(NcGovReport(&G, 1u, 20u, 10u, 20u, 3u));
  assert(!NcGovReport(&G, 1u, 30u, 9u, 0u, 3u));
  assert(NcGovTune(&G, 3500u) > 4000u);
  assert(G.StaleClients == 1u);
}
static void verify_bounded_slots_and_rate(void) {
  UINT32 i;
  NcGovInit(&G, 100u, 128u, 4000u);
  for (i = 1; i <= 128u; i++)
    assert(NcGovReport(&G, i, 200u, (UINT64)i, 5u, 0u));
  assert(!NcGovReport(&G, 129u, 300u, 0u, 5u, 0u));
  assert(NcGovRateKbps(4000u, 4u, 1460u) == 11776u);
  for (i = 0; i < 500u; i++) {
    NcGovTune(&G, 5000u + i * 250u);
    assert(G.DelayUs >= NC_GOV_MIN_DELAY_US && G.DelayUs <= NC_GOV_MAX_DELAY_US);
  }
}
static void verify_feedback_required_before_gigabit_ramp(void) {
  UINT32 t, prior;
  NcGovInit(&G, 1000u, 2u, NC_GOV_START_DELAY_US);
  assert(NcGovTune(&G, 3000u) == NC_GOV_START_DELAY_US);
  assert(NcGovTune(&G, 4250u) > NC_GOV_START_DELAY_US);
  for (t = 4500u; t <= 21000u; t += 250u) {
    assert(NcGovReport(&G, 1u, t, t, 5u, 0u));
    assert(NcGovReport(&G, 2u, t, t, 5u, 0u));
    (void)NcGovTune(&G, t);
  }
  assert(G.DelayUs < NC_GOV_START_DELAY_US);
  assert(G.DelayUs >= NC_GOV_MIN_DELAY_US);
  prior = G.DelayUs;
  assert(NcGovReport(&G, 2u, 21500u, 21500u, 95u, 11u));
  assert(NcGovTune(&G, 21500u) > prior);
  assert(G.LimitingClientKey == 2u);
}


static void verify_nack_progress_ratio_prevents_permanent_collapse(void) {
  UINT32 tick, delay;
  UINT64 seq = 1000ull;
  UINT32 nacks = 0u;
  NcGovInit(&G, 1000u, 1u, 1000u);
  assert(NcGovReport(&G, 1u, 1100u, seq, 10u, nacks));
  for (tick = 1500u; tick <= 40000u; tick += 250u) {
    seq += 400ull;
    nacks += 16u; /* 4% of unique forward packets is persistent loss */
    assert(NcGovReport(&G, 1u, tick, seq, 10u, nacks));
    delay = NcGovTune(&G, tick);
    assert(delay <= 1500u); /* must NOT blow up to 20000us */
    assert(G.WorstLossPermille <= 40u);
  }
  assert(delay <= 1000u);
}
static void verify_severe_stall_and_ram_pressure_backoff(void) {
  UINT32 old;
  NcGovInit(&G, 1000u, 1u, 1000u);
  assert(NcGovReport(&G, 1u, 1200u, 5000u, 10u, 0u));
  assert(NcGovTune(&G, 1500u) == 1000u);
  old=G.DelayUs;
  assert(NcGovReport(&G, 1u, 1750u, 5000u, 10u, 12u));
  assert(NcGovTune(&G, 1800u) > old); /* no progress and many NACKs */
  old=G.DelayUs;
  assert(NcGovReport(&G, 1u, 2100u, 5500u, 96u, 12u));
  assert(NcGovTune(&G, 2150u) > old); /* queue saturation never ignored */
}
static void verify_burst_ramps_only_with_uncongested_cohort(void) {
  UINT32 t, burst = 4u;
  NcGovInit(&G, 1000u, 2u, 1000u);
  assert(NcGovTuneBurst(&G, 1500u, 16u) == 4u);
  for(t=1500u; t<=12000u; t+=250u) {
    assert(NcGovReport(&G, 1u, t, t*4u, 5u, 0u));
    assert(NcGovReport(&G, 2u, t, t*4u, 5u, 0u));
    (void)NcGovTune(&G,t);
    burst=NcGovTuneBurst(&G,t,burst);
  }
  assert(burst == 16u);
  assert(NcGovReport(&G,1u,12250u,49000u,90u,1200u));
  (void)NcGovTune(&G,12250u);
  assert(NcGovTuneBurst(&G,12250u,burst)==4u);
}

static void verify_disk_rate_independent_of_feedback(void) {
  UINT32 i,step,start=0xFFFFFE00u;
  for(step=5u;step<=50u;step*=10u) {
    NC_GOV_PEER *p;
    NcGovInit(&G,start,1u,1000u);
    assert(NcGovWriteProgress(&G,1u,start,0,0));
    p=NcGovGetPeer(&G,1u,start);
    assert(p && !p->WriteRateKiBps);
    /* Four 8 MiB commits per second, including a counter wrap. */
    for(i=step;i<=2000u;i+=step) {
      UINT64 bytes=(UINT64)(i/250u)*8u*1024u*1024u;
      assert(NcGovWriteProgress(&G,1u,start+i,bytes,0));
      assert(p->CommittedBytes==bytes && p->LastWriteMs==start+i);
      assert(p->WriteRateKiBps==(i<1000u?0u:32768u));
    }
    assert(!NcGovWriteProgress(&G,1u,start+2400u,1ull,0));
    assert(NcGovWriteProgress(&G,1u,start+3000u,p->CommittedBytes,1u));
    assert(p->WriteRateKiBps==0u && p->ProgressFlags==1u);
    assert(!NcGovWriteProgress(&G,1u,start+3010u,p->CommittedBytes,0u));
    assert(p->ProgressFlags==1u);
    assert(NcGovWriteProgress(&G,1u,start+3020u,p->CommittedBytes,1u));
  }
}

int main(void) {
  assert(NcGovStagePressure(94u,4u,4u)==47u);
  assert(NcGovStagePressure(49u,8u,4u)==49u);
  assert(NcGovStagePressure(100u,4u,4u)==100u);
  assert(NcGovMax(90u,NcGovStagePressure(99u,4u,4u))==90u);
  verify_disk_rate_independent_of_feedback();
  assert(NC_GOV_MIN_DELAY_US==200u);
  assert(NcGovRateKbps(NC_GOV_MIN_DELAY_US,16u,1460u)==942080u);
  verify_capacity_and_dedupe();
  verify_worst_receiver_caps_rate();
  verify_slow_start_and_recovery();
  verify_stale_and_invalid_feedback();
  verify_bounded_slots_and_rate();
  verify_feedback_required_before_gigabit_ramp();
  verify_nack_progress_ratio_prevents_permanent_collapse();
  verify_severe_stall_and_ram_pressure_backoff();
  verify_burst_ramps_only_with_uncongested_cohort();
  puts("NetClone 128-client congestion governor: 10/10 PASS");
  return 0;
}
