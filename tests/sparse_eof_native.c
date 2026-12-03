#define NC_SPARSE_EOF_HOST_TEST
#include "../NetClonePkg/NetCloneSparseEofGuard.h"
#include <assert.h>
#include <stdio.h>
int main(void)
{
  const UINT64 S=24ull*1024ull*1024ull;
  assert(NcSparseEofAccept(2u,0u,S,S));
  assert(!NcSparseEofAccept(2u,8u,S,S));
  assert(!NcSparseEofAccept(0u,0u,S,S));
  assert(!NcSparseEofAccept(1u,0u,S,S));
  assert(!NcSparseEofAccept(2u,0u,S-512ull,S));
  assert(!NcSparseEofAccept(2u,0u,S+512ull,S));
  assert(!NcSparseEofAccept(2u,0u,0ull,0ull));
  assert(NC_SPARSE_EOF_REREADS==2u);
  puts("Sparse strict FAST/VERIFY EOF native PASS");
  return 0;
}
