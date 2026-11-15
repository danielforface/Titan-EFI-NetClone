#define NC_FORENSICS_HOST_TEST
#include "../NetClonePkg/NetCloneBootForensicsContract.h"
#include <assert.h>
#include <stdio.h>
int main(void)
{
  assert(NcForensicsRegionValid(1000000ull,0ull,2048ull));
  assert(NcForensicsRegionValid(1000000ull,997952ull,2048ull));
  assert(!NcForensicsRegionValid(1000000ull,999999ull,2048ull));
  assert(!NcForensicsRegionValid(1000000ull,0ull,0ull));
  assert(!NcForensicsRegionValid(1000000ull,1000000ull,1ull));
  assert(!NcForensicsRegionValid(0ull,0ull,1ull));
  assert(!NcForensicsRegionValid(1000000ull,999999ull,~(UINT64)0));
  assert(NcForensicsFileSizeAllowed(32ull*1024ull*1024ull));
  assert(!NcForensicsFileSizeAllowed(32ull*1024ull*1024ull+1ull));
  puts("Boot forensics bounded read contracts PASS");
  return 0;
}
