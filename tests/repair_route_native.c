#define NC_REPAIR_ROUTE_HOST_TEST
#include "../NetClonePkg/NetCloneRepairRoute.h"
#define NC_BATCH_HOST_TEST
#include "../NetClonePkg/NetCloneBatchRepair.h"
#include <assert.h>
#include <stdio.h>

static void limits(void)
{
  NC_REPAIR_ROUTE r;
  const UINT64 end = UINT64_MAX;
  NcRepairRouteInit(&r, 0u, end);
  assert(!NcRepairRouteTarget(&r, 0, 0, 0));
  NcRepairRouteInit(&r, 1u, end);
  NcRepairRouteObserve(&r, 11u, 0, 1);
  assert(!NcRepairRouteTarget(&r, 0, 11u, 0));
  NcRepairRouteInit(&r, 2u, end);
  NcRepairRouteObserve(&r, 11u, end - 2, 1);
  assert(!NcRepairRouteTarget(&r, end - 1, 11u, 0)); /* missing peer */
  NcRepairRouteObserve(&r, 12u, end, 1);
  assert(NcRepairRouteTarget(&r, end - 2, 11u, 0));
  assert(NcRepairRouteTarget(&r, end - 1, 11u, 0));
  assert(!NcRepairRouteTarget(&r, end, 11u, 0));
  assert(!NcRepairRouteTarget(&r, end - 3, 11u, 0));
  assert(!NcRepairRouteTarget(&r, end - 1, 11u, 1)); /* retry */
  assert(!NcRepairRouteTarget(&r, end - 1, 12u, 0));
  assert(!NcRepairRouteTarget(&r, end - 1, 13u, 0));
  NcRepairRouteObserve(&r, 13u, end, 1);
  assert(!NcRepairRouteTarget(&r, end - 1, 11u, 0)); /* extra report */

  for (UINT32 bad = 0; bad < 4; bad++) {
    NcRepairRouteInit(&r, 2u, 10);
    NcRepairRouteObserve(&r, 11u, 0, bad != 0);
    NcRepairRouteObserve(&r, bad == 1 ? 0 : 12u, bad == 2 ? 11 : 10, bad != 3);
    assert(!NcRepairRouteTarget(&r, 0, 11u, 0));
  }
}

static void fleet(UINT32 count)
{
  NC_REPAIR_ROUTE r;
  const UINT64 base = (UINT64_C(1) << 32) - 32;
  const UINT64 head = base + 256;
  /* Every station takes a turn as the only laggard. Exercise both table
   * orders, ties at the minimum and a second, partially overlapping gap. */
  for (UINT32 laggard = 1; laggard <= count; laggard++) {
    for (UINT32 mode = 0; mode < 3; mode++) {
      UINT64 second = mode == 0 ? head : (mode == 1 ? base : base + 64);
      UINT32 other = laggard == count ? 1 : laggard + 1;
      NcRepairRouteInit(&r, count, head);
      for (UINT32 key = 1; key <= count; key++) {
        UINT64 expected = key == laggard ? base : key == other ? second : head;
        NcRepairRouteObserve(&r, key, expected, 1);
      }
      for (UINT64 seq = base - 1; seq <= head + 1; seq++) {
        int isolated = count > 1 && seq >= base && seq < second;
        assert(NcRepairRouteTarget(&r, seq, laggard, 0) == isolated);
        assert(!NcRepairRouteTarget(&r, seq, other, 0));
        assert(!NcRepairRouteTarget(&r, seq, laggard, 1));
      }
    }
  }
}

static void retry(void)
{
  static NC_BATCH_QUEUE q;
  UINT64 seq;
  UINT32 key;
  assert(NcBatchOffer(&q,0,11,1)==1);
  assert(!NcBatchForceStream(&q,0));
  assert(NcBatchOffer(&q,0,11,2)==0);
  assert(!NcBatchForceStream(&q,0));
  assert(NcBatchOffer(&q,0,12,3)==0);
  assert(NcBatchForceStream(&q,0)); /* queued by two distinct stations */
  NcBatchRouteAttempt(&q,0,0);
  assert(NcBatchPop(&q,&seq,&key));
  NcBatchDone(&q,0,5,1);
  for(UINT32 i=0;i<4;i++) {
    UINT32 ms=100u*(i+1u);
    assert(NcBatchOffer(&q,0,11,ms)==1);
    assert(NcBatchForceStream(&q,0)==(int)(i%2u));
    NcBatchRouteAttempt(&q,0,i%2u==0u);
    assert(NcBatchPop(&q,&seq,&key));
    NcBatchFlight(&q,seq);
    assert(NcBatchOffer(&q,0,11,ms+1u)==0);
    NcBatchDone(&q,0,ms+2u,i!=0u); /* first completion fails */
  }
  assert(q.InFlight==0 && q.TargetedAttempts==2 && q.StreamAttempts==3);
  assert(q.TargetedFallbacks==2 && q.AsyncSent==3 && q.AsyncFailed==1);
  assert(NcBatchOffer(&q,0,11,600)==1);
  NcBatchRouteAttempt(&q,0,1);
  assert(NcBatchPop(&q,&seq,&key));
  NcBatchDone(&q,0,601,0);
  assert(NcBatchOffer(&q,NC_BATCH_QUEUE_SLOTS,11,602)==1);
  assert(!NcBatchForceStream(&q,NC_BATCH_QUEUE_SLOTS)); /* new sequence at same index */
}

int main(void)
{
  limits();
  retry();
  for (UINT32 n = 1; n <= 128; n++)
    fleet(n);
  puts("REPAIR_ROUTE_1_TO_128_ISOLATED_SHARED_RETRY_BOUNDARIES_PASS");
  return 0;
}
