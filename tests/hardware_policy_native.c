#include "../NetClonePkg/NetCloneHardwarePolicy.h"
#include <assert.h>
#include <stdio.h>

int main(void) {
  /* Critical hardware gate: never reset a firmware-owned NVMe controller. */
  assert(NETCLONE_ALLOW_DIRECT_NVME_MMIO == 0u);
  assert(NETCLONE_ALLOW_BLOCKIO2_PIPELINE == 0u);
  puts("NetClone physical hardware NVMe safety policy: PASS");
  return 0;
}
