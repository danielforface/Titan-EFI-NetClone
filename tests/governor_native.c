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

int main(void) {
  verify_capacity_and_dedupe();
  verify_worst_receiver_caps_rate();
  verify_slow_start_and_recovery();
  verify_stale_and_invalid_feedback();
  verify_bounded_slots_and_rate();
  verify_feedback_required_before_gigabit_ramp();
  puts("NetClone 128-client congestion governor: 6/6 PASS");
  return 0;
}
