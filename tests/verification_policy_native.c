#include "../NetClonePkg/NetCloneVerificationPolicy.h"
#include <assert.h>
#include <stdio.h>
int main(void){
 assert(NcVerifyValid(NC_VERIFY_FAST) && NcVerifyValid(NC_VERIFY_FULL));
 assert(!NcVerifyValid(0u) && !NcVerifyValid(3u));
 assert(!NcVerifyEnabled(NC_VERIFY_FAST) && NcVerifyEnabled(NC_VERIFY_FULL));
 puts("verification policies PASS");
 return 0;
}
