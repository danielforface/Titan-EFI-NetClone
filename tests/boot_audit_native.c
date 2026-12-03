#define NC_BOOT_AUDIT_HOST_TEST
#include "../NetClonePkg/NetCloneBootAuditContract.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
int main(void)
{
  const unsigned char *S=(const unsigned char *)"123456789";
  assert(NcBootAuditCrc32(S,9u)==0xCBF43926u);
  assert(NcBootAuditTableGeometry(1023ull,2ull,128u,128u,512u));
  assert(!NcBootAuditTableGeometry(1023ull,1024ull,128u,128u,512u));
  assert(!NcBootAuditTableGeometry(40ull,39ull,128u,128u,512u));
  assert(!NcBootAuditTableGeometry(1023ull,2ull,0u,128u,512u));
  assert(!NcBootAuditTableGeometry(1023ull,2ull,65536u,128u,512u));
  assert(!NcBootAuditTableGeometry(1023ull,2ull,128u,127u,512u));
  assert(!NcBootAuditTableGeometry(1023ull,2ull,128u,128u,513u));
  assert(!NcBootAuditTableGeometry(1023ull,2ull,4096u,512u,512u));
  puts("BOOT_AUDIT native CRC/geometry PASS");
  return 0;
}
