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

  puts("NetClone exact stream size contract: PASS");
  return 0;
}
