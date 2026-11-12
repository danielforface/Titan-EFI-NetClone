#define NC_PERF_HOST_TEST
#include "../NetClonePkg/NetClonePerfTelemetry.h"
#include <stdio.h>
#include <assert.h>
int main(void)
{
  NC_PERF_TRACKER T = {0};
  NC_PERF_DELTA O = {0};
  assert(!NcPerfCollect(&T,&O,100u,0u,0u,0u,0u,0u));
  assert(!NcPerfCollect(&T,&O,3000u,1024ull*1024ull,0u,2u,2u,0u));
  assert(NcPerfCollect(&T,&O,5100u,10ull*1024ull*1024ull,
                       30ull*1024ull*1024ull,100u,90u,3u));
  assert(O.WindowMs == 5000u);
  assert(O.NewDataKiBps == 2048u);
  assert(O.LogicalKiBps == 8192u);
  assert(O.NacksPerSec == 20u);
  assert(O.RepairsPerSec == 18u);
  assert(O.MissesPerSec == 0u);
  assert(O.NacksPer1000Packets > 0u);
  assert(!NcPerfCollect(&T,&O,5200u,10ull*1024ull*1024ull,
                        30ull*1024ull*1024ull,100u,90u,3u));
  assert(!NcPerfCollect(&T,&O,9000u,1u,0u,0u,0u,0u));
  assert(T.WireBytes == 1u);
  NcPerfReset(&T);
  assert(!T.Armed);
  puts("NetClone performance metrics 5-second window: PASS");
  return 0;
}
