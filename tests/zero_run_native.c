#define NC_STREAM_HOST_TEST
#include "../NetClonePkg/NetCloneStreamContract.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
int main(void) {
  assert(NC_STREAM_ZERO_1M_MARKER != NC_STREAM_LENGTH_MARKER);
  assert(NC_STREAM_ZERO_1M_BYTES == 1048576u);
  assert(NcStreamZeroRunFits(8388608u,0u,0u));
  assert(NcStreamZeroRunFits(8388608u,7340032u,0u));
  assert(!NcStreamZeroRunFits(8388608u,7340033u,0u));
  assert(!NcStreamZeroRunFits(8388608u,8388608u,0u));
  assert(!NcStreamZeroRunFits(8388608u,UINT64_MAX,0u));
  assert(!NcStreamZeroRunFits(8388608u,0u,UINT64_MAX));
  assert(NcStreamValidExpandedBytes(8388608u,8388608u,512u));
  puts("NetClone zero-run v2 framing bounds/length: PASS");
  return 0;
}
