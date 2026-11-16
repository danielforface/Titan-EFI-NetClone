#define NC_FASTPATH_HOST_TEST
#include "../NetClonePkg/NetCloneFastPath.h"
#include <assert.h>
#include <stdio.h>
int main(void)
{
  UINT64 i;
  for(i=1ull;i<=8000ull;i++)
    assert(NcFastpathControlDue(i,FALSE,0u));
  assert(NcFastpathControlDue(1ull,TRUE,0u));
  assert(NcFastpathControlDue(3ull,FALSE,95u));
  /* CI #220 rejected relaxed control servicing: serial packet delivery
   * must continue polling the RX/NACK control path for EVERY packet,
   * even when there is no signaled callback and memory pressure is low.
   * This test must track the fail-safe policy, not the reverted 8-packet
   * experimental optimization.
   */
  assert(NcFastpathControlDue(7ull,FALSE,40u));
  assert(NcFastpathControlDue(8ull,FALSE,40u));
  assert(NcFastpathControlDue(127ull,FALSE,0u));
  assert(NcFastpathControlDue(0ull,FALSE,0u));
  assert(NcFastpathNominalKiBps(1460u,4u,1000u)==5703u);
  assert(NcFastpathNominalKiBps(1460u,16u,250u)==91250u);
  assert(NcFastpathNominalKiBps(1460u,4u,0u)==0u);
  assert(NcFastpathMeasuredKiBps(8ull*1024ull*1024ull,1000000ull)==8192u);
  assert(NcFastpathMeasuredKiBps(0ull,0ull)==0u);
  puts("NC_FASTPATH_POLICY_PASS");
  return 0;
}
