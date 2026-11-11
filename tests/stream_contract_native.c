#define NC_STREAM_HOST_TEST
#include "../NetClonePkg/NetCloneStreamContract.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
  /* Any missing, zero or overflowing size is rejected, even if EOF arrives. */
  assert(!NcStreamValidExpandedBytes(0, 1024, 512));
  assert(!NcStreamValidExpandedBytes(512, 0, 512));
  assert(!NcStreamValidExpandedBytes(512, 512, 0));
  assert(!NcStreamValidExpandedBytes(1025, 2048, 512));
  assert(!NcStreamValidExpandedBytes(2048, 1024, 512));
  assert(NcStreamValidExpandedBytes(1024, 1024, 512));
  assert(NcStreamValidExpandedBytes(1024, 4096, 512));

  assert(!NcStreamEofHasExactLength(0, 0, 0));
  assert(!NcStreamEofHasExactLength(1024, 512, 256));
  assert(!NcStreamEofHasExactLength(1024, 1025, 0));
  assert(!NcStreamEofHasExactLength(1024, 1024, 1));
  assert(NcStreamEofHasExactLength(1024, 512, 512));
  assert(NcStreamEofHasExactLength(1024, 1024, 0));
  assert(!NcStreamEofHasExactLength(UINT64_MAX, UINT64_MAX - 1, 2));
  assert(NcStreamEofHasExactLength(UINT64_MAX, UINT64_MAX - 1, 1));
  assert(!NcStreamDiskHasExactLength(0, 0));
  assert(!NcStreamDiskHasExactLength(1024, 512));
  assert(NcStreamDiskHasExactLength(1024, 1024));
  assert(NC_STREAM_LENGTH_MARKER == 0xFFFFFFFDu);

  /* State-machine regression: an old calibration packet or a duplicated
   * Seq0 cannot roll back the receiver after real writes have started. */
  assert(NcStreamAcceptCalibration(FALSE));
  assert(!NcStreamAcceptCalibration(TRUE));
  assert(NcStreamMayEnterRealFromCalibration(FALSE, 0u, 50u));
  assert(!NcStreamMayEnterRealFromCalibration(FALSE, 0u, 0u));
  assert(!NcStreamMayEnterRealFromCalibration(FALSE, 1u, 50u));
  assert(!NcStreamMayEnterRealFromCalibration(TRUE, 0u, 50u));
  assert(!NcStreamMayEnterRealFromCalibration(TRUE, 0u, UINT64_MAX));
  assert(!NcStreamMayEnterRealFromCalibration(TRUE, 50u, 50u));

  /* Thousands of duplicate stale starts do not change the one-way rule. */
  for (UINT64 OldSeq = 0ull; OldSeq < 2048ull; OldSeq++)
  {
    assert(!NcStreamAcceptCalibration(TRUE));
    assert(!NcStreamMayEnterRealFromCalibration(TRUE, OldSeq, 2048ull));
  }

  puts("NetClone exact stream size contract: PASS");
  return 0;
}
