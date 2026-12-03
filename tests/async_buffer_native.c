#include "../NetClonePkg/NetCloneAsyncBufferContract.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
int main(void)
{
  unsigned char pages[3][4096];
  size_t fill=0,spare=1,reserve=2,held=3;
  uint64_t committed=0,scheduled=0,inflight=0;
  memset(pages,0,sizeof(pages));
  assert(NcAsyncLedgerConsistent(scheduled,committed,inflight));
  memset(pages[fill],0x5a,4096);
  held=fill;fill=spare;spare=reserve;reserve=3;
  scheduled+=4096;inflight=4096;
  assert(NcAsyncLedgerConsistent(scheduled,committed,inflight));
  memset(pages[fill],0xa5,4096);
  assert(pages[held][0]==0x5a&&pages[held][4095]==0x5a);
  assert(!NcAsyncLedgerConsistent(scheduled,scheduled,inflight));
  committed+=inflight;inflight=0;reserve=held;held=3;
  assert(NcAsyncLedgerConsistent(scheduled,committed,inflight));
  held=fill;fill=spare;spare=reserve;reserve=3;
  scheduled+=4096;inflight=4096;
  assert(pages[held][0]==0xa5&&pages[held][4095]==0xa5);
  assert(NcAsyncLedgerConsistent(scheduled,committed,inflight));
  assert(!NcAsyncLedgerConsistent(UINT64_MAX,0,1));
  assert(!NcAsyncLedgerConsistent(4096,4097,0));
  puts("BlockIo2 three-buffer mock ledger/immutability PASS");
  return 0;
}
