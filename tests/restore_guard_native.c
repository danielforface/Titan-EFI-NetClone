#define NC_RESTORE_HOST_TEST
#include "../NetClonePkg/NetCloneRestoreGuard.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
 assert(NcRestoreRawSourceComplete(8388608ull,8388608ull,512u));
 assert(!NcRestoreRawSourceComplete(8388608ull,67108864ull,512u));
 assert(!NcRestoreRawSourceComplete(67108864ull,0ull,512u));
 assert(!NcRestoreRawSourceComplete(0ull,0ull,512u));
 assert(!NcRestoreRawSourceComplete(8388609ull,8388609ull,512u));
 assert(NcRestoreSparseSourceComplete(8388608ull,8388608ull,8388608ull,512u,2u,0u));
 assert(!NcRestoreSparseSourceComplete(8388608ull,67108864ull,67108864ull,512u,2u,0u));
 assert(!NcRestoreSparseSourceComplete(8388608ull,8388608ull,8388608ull,512u,1u,0u));
 assert(!NcRestoreSparseSourceComplete(8388608ull,8388608ull,8388608ull,512u,2u,1u));
 puts("Fail-closed raw/sparse restore guard: PASS");
 return 0;
}
