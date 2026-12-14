#define NC_CAPTURE_PLAN_HOST_TEST
#include "../NetClonePkg/NetCloneCapturePlan.h"
#include <assert.h>
#include <stdio.h>
int main(void){
  NC_CAPTURE_MAP M={0};int Z;UINT64 S=32ull;
  M.FirstUsable=34ull;M.LastUsable=999966ull;
  assert(NcCaptureAddRange(&M,500000ull,700000ull));
  assert(NcCaptureAddRange(&M,2048ull,300000ull));
  assert(!NcCaptureAddRange(&M,299999ull,400000ull));
  assert(!NcCaptureAddRange(&M,1ull,33ull));
  assert(NcCaptureSpan(&M,0ull,10000ull,&Z)==34ull&&!Z);
  assert(NcCaptureSpan(&M,34ull,10000ull,&Z)==2014ull&&Z);
  assert(NcCaptureSpan(&M,2048ull,500000ull,&Z)==297953ull&&!Z);
  assert(NcCaptureSpan(&M,300001ull,400000ull,&Z)==199999ull&&Z);
  assert(NcCaptureSpan(&M,700001ull,400000ull,&Z)==299966ull&&Z);
  assert(NcCaptureSpan(&M,999967ull,33ull,&Z)==33ull&&!Z);
  assert(NcCaptureSpan(0,0ull,8192ull,&Z)==8192ull&&!Z);
  assert(NcCaptureCount(&S,4096ull,8ull,1)&&S==40ull);
  assert(NcCaptureCount(&S,4096ull,8ull,0)&&S==4144ull);
  S=~0ull-1ull;assert(!NcCaptureCount(&S,4096ull,8ull,0));
  assert(NcCaptureFits(200ull<<30,237ull<<30,4095ull<<20,32768ull));
  assert(!NcCaptureFits(300ull<<30,237ull<<30,4095ull<<20,32768ull));
  assert(!NcCaptureFits(237ull<<30,237ull<<30,4095ull<<20,32768ull));
  assert(!NcCaptureFits(1000ull*(4095ull<<20),~0ull,4095ull<<20,32768ull));
  puts("CAPTURE_GPT_GAPS_EXACT_COUNT_CAPACITY_PASS");return 0;
}
