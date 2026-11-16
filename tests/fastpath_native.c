#define NC_FASTPATH_HOST_TEST
#include "../NetClonePkg/NetCloneFastPath.h"
#include <assert.h>
#include <stdio.h>
int main(void)
{
  UINT64 i;
  for(i=1ull;i<=8000ull;i++)
    assert(NcFastpathControlDue(i,FALSE,0u)==(i%8ull==0ull));
  assert(NcFastpathControlDue(1ull,TRUE,0u));
  assert(NcFastpathControlDue(3ull,FALSE,95u));
  assert(!NcFastpathControlDue(7ull,FALSE,40u));
  assert(NcFastpathNominalKiBps(1460u,4u,1000u)==5703u);
  assert(NcFastpathNominalKiBps(1460u,16u,250u)==91250u);
  assert(NcFastpathNominalKiBps(1460u,4u,0u)==0u);
  assert(NcFastpathMeasuredKiBps(8ull*1024ull*1024ull,1000000ull)==8192u);
  assert(NcFastpathMeasuredKiBps(0ull,0ull)==0u);
  puts("NC_FASTPATH_POLICY_PASS");
  return 0;
}
