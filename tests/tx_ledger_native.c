#define NC_TX_LEDGER_HOST_TEST
#include "../NetClonePkg/NetCloneTxLedger.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
  NC_TX_LEDGER Q;
  UINT32 index[NC_TX_LEDGER_CAPACITY], i, x;
  UINT64 gen[NC_TX_LEDGER_CAPACITY], g;
  NcTxLedgerInit(&Q,4u);
  assert(NcTxLedgerDrained(&Q));
  for(i=0;i<4u;i++) {
    assert(NcTxLedgerReserve(&Q,100u+i,1460u,&index[i],&gen[i]));
    assert(NcTxLedgerSubmit(&Q,index[i],gen[i],10ull+i));
    assert(!NcTxLedgerRelease(&Q,index[i],gen[i])); /* no premature buffer reuse */
  }
  assert(!NcTxLedgerReserve(&Q,200u,1u,&x,&g)); /* saturation/backpressure */
  assert(!NcTxLedgerDrained(&Q));
  assert(NcTxLedgerComplete(&Q,index[2],gen[2],1)); /* out-of-order completion */
  assert(NcTxLedgerRelease(&Q,index[2],gen[2]));
  assert(!NcTxLedgerComplete(&Q,index[2],gen[2],1)); /* stale callback */
  assert(NcTxLedgerReserve(&Q,300u,2u,&x,&g));
  assert(g!=gen[2] && x==index[2]); /* ABA-safe generation */
  assert(!NcTxLedgerComplete(&Q,x,g,1)); /* not submitted */
  assert(NcTxLedgerRelease(&Q,x,g)); /* rejected submit */
  assert(NcTxLedgerCancelRequested(&Q,index[0],gen[0]));
  assert(!NcTxLedgerRelease(&Q,index[0],gen[0])); /* Cancel != completion */
  assert(NcTxLedgerComplete(&Q,index[0],gen[0],0)); /* EFI_ABORTED */
  assert(NcTxLedgerRelease(&Q,index[0],gen[0]));
  assert(NcTxLedgerComplete(&Q,index[3],gen[3],1));
  assert(NcTxLedgerComplete(&Q,index[1],gen[1],1));
  assert(NcTxLedgerRelease(&Q,index[3],gen[3]));
  assert(NcTxLedgerRelease(&Q,index[1],gen[1]));
  assert(Q.CompletedBytes==3ull*1460ull);
  assert(NcTxLedgerDrained(&Q));
  NcTxLedgerInit(&Q,2u);
  assert(NcTxLedgerReserve(&Q,1,10,&x,&g));
  assert(NcTxLedgerSubmit(&Q,x,g,10));
  assert(NcTxLedgerCancelRequested(&Q,x,g));
  assert(!NcTxLedgerDrained(&Q)); /* firmware timeout must fail stopped */
  assert(!NcTxLedgerRelease(&Q,x,g));
  assert(NcTxLedgerComplete(&Q,x,g,0));
  assert(NcTxLedgerRelease(&Q,x,g));
  assert(NcTxLedgerDrained(&Q));
  puts("bounded TX ownership: saturation, OOO, cancel, stale-token, fail-stop PASS");
  return 0;
}
