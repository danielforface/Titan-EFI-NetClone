#define NC_PXE_HOST_TEST
#include "../NetClonePkg/NetClonePxeBootFilter.h"
#include <assert.h>
#include <stdio.h>
int main(void)
{
  const UINT8 Pxe[] = {53,1,1,60,9,'P','X','E','C','l','i','e','n','t',93,2,0,7,255};
  const UINT8 PxeOnly[] = {60,9,'P','X','E','C','l','i','e','n','t',255};
  const UINT8 ArchOnly[] = {93,2,0,9,255};
  const UINT8 Windows[] = {53,1,1,55,2,1,3,255};
  const UINT8 Legacy[] = {60,9,'P','X','E','C','l','i','e','n','t',93,2,0,0,255};
  const UINT8 Bad[] = {60,9,'P',255};
  const UINT8 Wrong[] = {60,9,'N','O','T','P','X','E','X','X','X',255};
  assert(NcPxeBootEligible(Pxe,sizeof(Pxe)));
  assert(NcPxeBootEligible(PxeOnly,sizeof(PxeOnly)));
  assert(NcPxeBootEligible(ArchOnly,sizeof(ArchOnly)));
  assert(!NcPxeBootEligible(Windows,sizeof(Windows)));
  assert(!NcPxeBootEligible(Legacy,sizeof(Legacy)));
  assert(!NcPxeBootEligible(Bad,sizeof(Bad)));
  assert(!NcPxeBootEligible(Wrong,sizeof(Wrong)));
  assert(!NcPxeBootEligible(0,0));
  puts("PXE-only DHCP filter: 8/8 PASS");
  return 0;
}
