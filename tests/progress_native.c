#define NC_PROGRESS_HOST_TEST
#include "../NetClonePkg/NetCloneProgress.h"
#include <assert.h>
#include <limits.h>
#include <stdio.h>

static void ordinary_image(void) {
  UINT64 total = 8ull * 1024ull * 1024ull;
  UINT32 pct;
  assert(NcProgressPercent(0, total) == 0);
  assert(NcProgressPercent(total, total) == 100);
  assert(NcProgressPercent(total / 2, total) == 50);
  for (pct = 1; pct <= 99u; pct++) {
    UINT64 before = (total * pct) / 100u;
    if (before > 0u)
      assert(NcProgressPercent(before - 1u, total) < pct);
    assert(NcProgressPercent(before + (total % 100u ? 1u : 0u), total) >= pct);
  }
}
static void tiny_and_enormous_image(void) {
  assert(NcProgressPercent(0, 1) == 0);
  assert(NcProgressPercent(1, 1) == 100);
  assert(NcProgressPercent(1, 3) == 33);
  assert(NcProgressPercent(2, 3) == 66);
  assert(NcProgressPercent(UINT64_MAX - 1ull, UINT64_MAX) == 99);
  assert(NcProgressPercent(UINT64_MAX, UINT64_MAX) == 100);
  assert(NcProgressPercent(100, 0) == 0);
  assert(NcProgressPercent(999, 100) == 100);
}
static void durability_is_not_integrity(void) {
  assert(!NcProgressIsFlushed(100, 100, 0));
  assert(NcProgressIsFlushed(100, 100, NC_PROGRESS_FLUSHED));
  assert(!NcProgressIsFlushed(99, 100, NC_PROGRESS_FLUSHED));
  assert(!NcProgressIsFlushed(100, 0, NC_PROGRESS_FLUSHED));
}
static void fifty_and_128_station_pagination(void) {
  UINT32 n;
  assert(NcProgressPage(0, 1000) == 0);
  assert(NcProgressPage(50, 0) == 0);
  assert(NcProgressPage(50, 5000) == 1);
  assert(NcProgressPage(50, 30000) == 6);
  assert(NcProgressPage(50, 35000) == 0);
  for (n = 0; n < 100000; n += 109u)
    assert(NcProgressPage(128, n) < 16u);
}
int main(void) {
  ordinary_image();
  tiny_and_enormous_image();
  durability_is_not_integrity();
  fifty_and_128_station_pagination();
  puts("NetClone per-station progress, 1% and 128-client pager: PASS");
  return 0;
}
