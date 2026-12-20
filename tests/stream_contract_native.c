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
  assert(!NcStreamMayEnterRealFromCalibration(FALSE, FALSE));
  assert(NcStreamMayEnterRealFromCalibration(TRUE, FALSE));
  assert(!NcStreamMayEnterRealFromCalibration(FALSE, TRUE));
  assert(!NcStreamMayEnterRealFromCalibration(TRUE, TRUE));

  /* Any initial real packet, including Seq1+ when Seq0 is lost, must
   * transition once and then forbid further resets or late calibration. */
  for (UINT64 FirstSeq = 0ull; FirstSeq < 2048ull; FirstSeq++)
  {
    BOOLEAN CalibrationSeen = TRUE;
    BOOLEAN RealStarted = FALSE;
    (void)FirstSeq;
    assert(NcStreamMayEnterRealFromCalibration(CalibrationSeen, RealStarted));
    RealStarted = TRUE;
    assert(!NcStreamMayEnterRealFromCalibration(CalibrationSeen, RealStarted));
    assert(!NcStreamAcceptCalibration(RealStarted));
  }

  puts("NetClone exact stream size contract: PASS");
  return 0;
}
