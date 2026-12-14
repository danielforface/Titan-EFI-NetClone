#include <assert.h>
#include <stdio.h>
#include "../NetClonePkg/NetCloneCaptureName.h"
static int test(const unsigned short *s,unsigned int cap){
 return NcCaptureNameValid(s,cap);
}
int main(void){
  const unsigned short ok[]={'S','C','H','O','O','L','_','2','0','2','6',0};
  const unsigned short badSlash[]={'a','/', 'b',0};
  const unsigned short badBackslash[]={'a','\\','b',0};
  const unsigned short badDot[]={'.','.',0};
  const unsigned short badSuffix[]={'a','.','i','m','g',0};
  const unsigned short badSpace[]={'x',' ','y',0};
  const unsigned short empty[]={0};
  unsigned short max[NC_CAPTURE_MAX_NAME+1u];
  unsigned short overflow[NC_CAPTURE_MAX_NAME+2u];
  unsigned int i;
  assert(test(ok,12u));
  assert(!test(empty,1u));
  assert(!test(badSlash,4u));
  assert(!test(badBackslash,4u));
  assert(!test(badDot,3u));
  assert(!test(badSuffix,6u));
  assert(!test(badSpace,4u));
  for(i=0;i<NC_CAPTURE_MAX_NAME;i++) max[i]='A';
  max[NC_CAPTURE_MAX_NAME]=0;
  assert(test(max,NC_CAPTURE_MAX_NAME+1u));
  for(i=0;i<NC_CAPTURE_MAX_NAME+1u;i++) overflow[i]='z';
  overflow[NC_CAPTURE_MAX_NAME+1u]=0;
  assert(!test(overflow,NC_CAPTURE_MAX_NAME+2u));
  assert(NcCaptureNameChar('_')&&NcCaptureNameChar('-'));
  assert(!NcCaptureNameChar(':')&&!NcCaptureNameChar(0));
  puts("CAPTURE_NAME_VALIDATION_PASS");
  return 0;
}
