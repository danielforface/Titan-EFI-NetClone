/* Host reference ledger for successful NCBM and tail-probe requests. */
#define NC_BATCH_HOST_TEST
#include "../NetClonePkg/NetCloneRxDiagnostics.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static NC_RX_DIAGNOSTICS D;
static UINT32 Seen[200000];

int main(void)
{
  UINT8 Msg[NC_BATCH_BYTES];
  UINT64 First=0,Repeat=0,Base=0;
  UINT32 I,J,Seed=0xabcdef01u;
  NcBatchEncode(Msg,0);
  for(I=0;I<NC_BATCH_BITS;I++)NcBatchSet(Msg,I);
  NcRxDiagBitmap(&D,Msg);
  NcRxDiagRequest(&D,0); /* tail probe overlapping a prior bitmap */
  NcRxDiagRequest(&D,0);
  assert(D.First==256 && D.Repeat==2 && D.FirstSeq==0 && D.MaxRepeats==2);
  NcBatchEncode(Msg,128);
  for(I=0;I<NC_BATCH_BITS;I++)NcBatchSet(Msg,I);
  NcRxDiagBitmap(&D,Msg);
  assert(D.First==384 && D.Repeat==130 && D.MaxRun==384 && D.LastRepeat==255);
  assert(D.MostRepeated==0 && D.MaxRunStart==0 && D.NewRuns==1);
  NcBatchEncode(Msg,384);
  NcBatchSet(Msg,3);
  NcBatchSet(Msg,4);
  NcRxDiagBitmap(&D,Msg);
  assert(D.NewRuns==2 && D.NewRun==2 && D.MaxRun==384 && D.LastNew==388);
  NcRxDiagWorker(&D,100);
  NcRxDiagWorker(&D,1000);
  NcRxDiagWorker(&D,1010);
  assert(D.WorkerGapUs==900 && D.LastRepeat==255);
  memset(&D,0,sizeof D);
  NcBatchEncode(Msg,UINT64_MAX-1ull);
  NcBatchSet(Msg,0);
  NcBatchSet(Msg,1);
  NcBatchSet(Msg,2);
  NcRxDiagBitmap(&D,Msg);
  assert(D.First==2 && D.Repeat==0 && D.LastNew==UINT64_MAX);
  memset(&D,0,sizeof D);
  for(I=0;I<10000u;I++) {
    Seed=1664525u*Seed+1013904223u;
    Base+=(Seed>>16)%16u;
    NcBatchEncode(Msg,Base);
    for(J=0;J<NC_BATCH_BITS;J++) {
      Seed=1664525u*Seed+1013904223u;
      if((Seed>>24)<16u) {
        NcBatchSet(Msg,J);
        if(Seen[Base+J]++)Repeat++;else First++;
      }
    }
    NcRxDiagBitmap(&D,Msg);
    if((Seed&3u)==0u) {
      NcRxDiagRequest(&D,Base);
      if(Seen[Base]++)Repeat++;else First++;
    }
    assert(D.First==First && D.Repeat==Repeat);
  }
  puts("RX_DIAGNOSTICS_FIRST_REPEAT_WRAP_CROSS_FRAME_10000_PASS");
  return 0;
}
