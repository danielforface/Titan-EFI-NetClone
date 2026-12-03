#define NC_TX_WINDOW_HOST_TEST
#include "../NetClonePkg/NetCloneTxWindow.h"
#include <assert.h>
#include <stdio.h>
int main(void){
  NC_TX_WINDOW W;
  UINT32 I,Expected;
  NcTxWindowInit(&W,64u);
  assert(W.Capacity==64u&&W.Current==4u);
  for(I=0u;I<4u*4u;I++)NcTxWindowCompletion(&W);
  assert(W.Current==5u);
  assert(W.Peak==5u);
  NcTxWindowNotReady(&W);
  assert(W.Current==3u&&W.Backoffs==1u);
  for(I=0u;I<3u*4u;I++)NcTxWindowCompletion(&W);
  assert(W.Current==4u);
  for(I=0u;I<100000u;I++)NcTxWindowCompletion(&W);
  assert(W.Current==64u&&W.Peak==64u);
  for(I=0u;I<100u;I++)NcTxWindowNotReady(&W);
  assert(W.Current==1u);
  for(I=0u;I<100000u;I++)NcTxWindowCompletion(&W);
  assert(W.Current==64u);
  NcTxWindowInit(&W,7u);
  assert(W.Capacity==7u&&W.Current==4u);
  for(I=0u;I<500u;I++)NcTxWindowCompletion(&W);
  assert(W.Current==7u);
  for(Expected=1u;Expected<=3u;Expected++){
    NcTxWindowInit(&W,Expected);
    assert(W.Current==Expected);
  }
  puts("ADAPTIVE_TX_WINDOW_AIMD_1_TO_64_FIRMWARE_FEEDBACK_PASS");
  return 0;
}
