#define NC_REPLAY_HOST_TEST
#include "../NetClonePkg/NetCloneReplayWindow.h"
#define NC_GOV_HOST_TEST
#include "../NetClonePkg/NetCloneGovernor.h"
#include <assert.h>
#include <stdio.h>
static void test_feedback_grace(void) {
  NC_GOV_STATE g;
  NC_GOV_PEER *p;
  UINT32 i,offers=0u,deferred=0u;
  NcGovInit(&g,0u,28u,200u);
  /* A 50ms heartbeat at 80k records/s can trail the stream head by
   * 4000 records. The 8192-slot fallback must still protect at 3584. */
  assert(!NcReplayNeedsCatchup(3583ull,0ull,8192u,1024u,0));
  assert(NcReplayNeedsCatchup(3584ull,0ull,8192u,1024u,0));
  assert(!NcReplaySeedGrace(0,3584ull,5u,4u));
  assert(!NcReplaySeedGrace(1,0ull,5u,4u));
  /* One fresh, advancing cohort per epoch. No losses and no requests.
   * Count only speculative offer candidates, never network deliveries. */
  for(i=1u;i<=20u;i++){
    UINT32 k;
    UINT64 ack=(UINT64)i*3584ull,next=ack+3584ull;
    for(k=1u;k<=28u;k++)assert(NcGovReport(&g,k,i*50u,ack,0u,0u));
    p=NcGovGetPeer(&g,1u,i*50u+45u);
    assert(p && NcReplayNeedsCatchup(next,p->ExpectedSeq,8192u,1024u,0));
    offers+=NcRecoverySpan(p->ExpectedSeq,next);
    if(NcReplaySeedGrace(p->HasReport,p->ExpectedSeq,i*50u+45u,p->LastForwardMs))
      deferred+=NcRecoverySpan(p->ExpectedSeq,next);
    assert(!NcReplayNeedsCatchup(next,next,8192u,1024u,1));
  }
  assert(offers==5120u && deferred==offers);
  /* A receiver repeating a stale sequence cannot extend the grace. */
  p=NcGovGetPeer(&g,1u,1000u);
  assert(p && p->LastForwardMs==1000u);
  assert(NcGovReport(&g,1u,1099u,p->ExpectedSeq,0u,11u));
  assert(NcReplaySeedGrace(p->HasReport,p->ExpectedSeq,1099u,p->LastForwardMs));
  assert(NcGovReport(&g,1u,1100u,p->ExpectedSeq,0u,12u));
  assert(!NcReplaySeedGrace(p->HasReport,p->ExpectedSeq,1100u,p->LastForwardMs));
  assert(NcReplaySeedGrace(1,100ull,48u,0xffffffceu));
  assert(!NcReplaySeedGrace(1,100ull,50u,0xffffffceu));
  printf("REPLAY_FRESH_GRACE_28_PEER_MODEL offers=%u deferred=%u stalledSeedsAllowed=1\n",offers,deferred);
}
int main(void) {
  test_feedback_grace();
  UINT64 next=0,slow=0;
  assert(!NcReplayUnsafe(0ull,0ull,8192u,1024u));
  assert(!NcReplayUnsafe(7167ull,0ull,8192u,1024u));
  assert(NcReplayUnsafe(7168ull,0ull,8192u,1024u));
  assert(NcReplayUnsafe(9999ull,1000ull,8192u,1024u));
  assert(!NcReplayUnsafe(9999ull,4000ull,8192u,1024u));
  assert(NcReplayUnsafe(2ull,3ull,8192u,1024u)); /* invalid forward expectation */
  assert(NcReplayUnsafe(0ull,0ull,1024u,1024u)); /* no safe margin */
  /* Model 27 equal receivers: one loses seq0 while 26 advance.
   * The stalled client's missing frame must NEVER be evicted. */
  for(next=0;next<7168ull;next+=NC_REPLAY_CHECK_INTERVAL)
    assert(!NcReplayUnsafe(next,slow,8192u,NC_REPLAY_RESERVE_SLOTS));
  assert(NcReplayUnsafe(7168ull,slow,8192u,NC_REPLAY_RESERVE_SLOTS));
  slow=7160ull; /* NACK repair advances the laggard */
  assert(!NcReplayUnsafe(7168ull,slow,8192u,NC_REPLAY_RESERVE_SLOTS));
  /* Recreate the physical silent-suffix stall: no new multicast,
   * reorder empty, 16K retained records. Only issued sequences are
   * requested, in bounded batches, until hysteresis releases the hold. */
  next=89742400ull;slow=89725999ull;
  assert(NcReplayNeedsCatchup(next,slow,65536u,1024u,1));
  {
    UINT32 rounds=0u;UINT64 base=slow;
    while(NcReplayNeedsCatchup(next,slow,65536u,1024u,1))
    {
      UINT32 n=NcRecoverySpan(slow,NcRecoveryBoundHead(slow,next,65536u));
      assert(n>0u && n<=256u && slow+n<=next);
      slow+=n;rounds++;
    }
    assert(rounds==2u && NcRecoveryMeaningful(slow,base,0ull,0ull));
    assert(!NcRecoveryMeaningful(base+60ull,base,0ull,0ull));
    assert(NcRecoveryMeaningful(base+1ull,base,8ull*1024ull*1024ull,0ull));
  }
  assert(NcRecoverySpan(100u,100u)==0u);
  assert(NcRecoverySpan(100u,101u)==1u);
  assert(NcRecoverySpan(100u,99u)==0u);
  assert(NcRecoveryBoundHead(100u,100000u,8192u)==8292u);
  /* Terminal feedback latency is not evidence of data loss. */
  assert(!NcFinalRecoveryDue(1000000ull,500000ull,99ull,100ull));
  assert(NcFinalRecoveryDue(1500000ull,500000ull,99ull,100ull));
  assert(!NcFinalRecoveryDue(1500000ull,500000ull,100ull,100ull));
  assert(!NcFinalRecoveryDue(1500000ull,500000ull,101ull,100ull));
  assert(!NcFinalRecoveryDue(499999ull,500000ull,99ull,100ull));
  {
    UINT64 Tags[8]={0};
    assert(NcRxIngressDecision(Tags,8u,0ull,0ull)==NC_RX_ADMIT);
    NcRxIngressRetained(Tags,8u,0ull,0ull);
    assert(NcRxIngressDecision(Tags,8u,0ull,0ull)==NC_RX_DUPLICATE);
    assert(NcRxIngressDecision(Tags,8u,1ull,0ull)==NC_RX_OLD);
    assert(NcRxIngressDecision(Tags,8u,1ull,8ull)==NC_RX_ADMIT);
    NcRxIngressRetained(Tags,8u,1ull,8ull);
    assert(NcRxIngressDecision(Tags,8u,1ull,8ull)==NC_RX_DUPLICATE);
    assert(NcRxIngressDecision(Tags,8u,1ull,16ull)==NC_RX_ADMIT);
    NcRxIngressRetained(Tags,8u,1ull,16ull);
    assert(NcRxIngressDecision(Tags,8u,1ull,8ull)==NC_RX_DUPLICATE);
    assert(NcRxIngressDecision(Tags,0u,9ull,8ull)==NC_RX_OLD);
    assert(NcRxIngressDecision(Tags,0u,9ull,9ull)==NC_RX_ADMIT);
  }
  assert(!NcReplayEarlyHold(3000ull,0ull,749u,0));
  assert(NcReplayEarlyHold(3000ull,0ull,750u,0));
  assert(NcReplayEarlyHold(3000ull,2488ull,0u,1));
  assert(!NcReplayEarlyHold(3000ull,2489ull,0u,1));
  assert(!NcReplayEarlyHold(3000ull,2990ull,1000u,0));
  puts("RX_INGRESS_RETAINED_DEDUP_AND_EARLY_STALL_PASS");
  puts("FINAL_FEEDBACK_GRACE_AND_EOF_ONLY_GAP_PASS");
  puts("SILENT_SUFFIX_RECOVERY_CREDIT_AND_WATCHDOG_PASS");
  puts("REPLAY_WINDOW_27_CLIENTS_NO_EVICTION_PASS");
  return 0;
}
