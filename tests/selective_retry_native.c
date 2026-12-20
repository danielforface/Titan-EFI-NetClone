/* Native receiver bitmap tests. No simulated disk or network rate claims. */
#define NC_BATCH_HOST_TEST
#define NC_REPLAY_HOST_TEST
#include "../NetClonePkg/NetCloneSelectiveRetry.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum { SLOTS=512 };
static NC_SELECTIVE_RETRY State;
static UINT8 Msg[NC_BATCH_BYTES], Valid[SLOTS];
static UINT64 Seq[SLOTS], Tags[SLOTS];

static UINT32 build(UINT64 First, UINT64 Limit, UINT64 Head, UINT64 Now)
{
  return NcSelectiveBuild(&State,Msg,First,Limit,Head,
      (UINT32)(First % SLOTS),SLOTS,Seq,Valid,Tags,SLOTS,First,Now,0u);
}

static void reset(void)
{
  memset(&State,0,sizeof(State));
  memset(Seq,0,sizeof(Seq));
  memset(Valid,0,sizeof(Valid));
  memset(Tags,0,sizeof(Tags));
}

static void retained_and_unavailable(void)
{
  UINT64 First=511ull;
  reset();
  Valid[0]=1u;
  Seq[0]=First+1ull; /* reorder ring wrapped */
  NcRxIngressRetained(Tags,SLOTS,First,First+2ull);
  assert(build(First,First+4ull,0ull,0ull)==2u);
  assert(NcBatchWanted(Msg,0u) && NcBatchWanted(Msg,3u));
  assert(!NcBatchWanted(Msg,1u) && !NcBatchWanted(Msg,2u));
  assert(!NcBatchWanted(Msg,4u));
  /* Failed TX omits NcSelectiveSent. Pending holes stay eligible. */
  assert(build(First,First+4ull,0ull,1ull)==2u);
  assert(!State.Frames && !State.Requested);
  assert(NcSelectiveBuild(&State,Msg,First,First+4ull,0ull,
      511u,SLOTS,Seq,Valid,NULL,0u,First,1ull,0u)==3u);
  assert(NcBatchWanted(Msg,2u));
  assert(build(First+SLOTS,First+SLOTS+4ull,0ull,2ull)==4u);
  assert(build(First,First,0ull,3ull)==0u);
  assert(build(~0ull-2ull,~0ull,0ull,4ull)==2u);
  assert(NcBatchBase(Msg)==~0ull-2ull);
}

static void rolling_overlap(void)
{
  reset();
  assert(build(0ull,1000ull,0ull,0ull)==NC_BATCH_BITS);
  assert(NcSelectiveSent(&State,Msg,0ull)==1u);
  assert(NcSelectiveFrameGapUs(&State,1ull,0u,0u)==2000u);
  /* Newly exposed sequence 256 aliases slot zero. Still due immediately. */
  assert(build(1ull,1000ull,0ull,8000ull)==1u);
  assert(NcBatchWanted(Msg,255u) && !NcBatchWanted(Msg,0u));
  assert(NcSelectiveSent(&State,Msg,8000ull)==0u);
  assert(NcSelectiveFrameGapUs(&State,1ull,0u,0u)==20000u);
  assert(NcSelectiveFrameGapUs(&State,2ull,0u,0u)==2000u);
  assert(build(1ull,1000ull,0ull,19999ull)==0u);
  assert(build(1ull,1000ull,0ull,20000ull)==255u);
  assert(NcSelectiveSent(&State,Msg,20000ull)==2u);
  assert(State.Requested==512ull && State.Repeated==255ull);
  assert(build(257ull,513ull,0ull,20001ull)==NC_BATCH_BITS);
  assert(NcSelectiveSent(&State,Msg,20001ull)==1u);
  assert(State.Repeated==255ull);
  /* Independent job, same stream offsets, no stale timers. */
  reset();
  assert(build(0ull,256ull,0ull,1ull)==NC_BATCH_BITS);
}

static void bounded_retry_and_promotion(void)
{
  UINT32 i;
  UINT64 First=0x100000000ull;
  reset();
  for(i=0u;i<2u;i++) {
    assert(build(First,First+4ull,First+3ull,20000ull*i)==4u);
    assert(NcSelectiveSent(&State,Msg,20000ull*i)==i+1u);
  }
  /* Same head, retry the oldest and the bit OUTSIDE the exclusive head.
   * Other outstanding bits were already requested twice. */
  assert(build(First,First+4ull,First+3ull,60000ull)==2u);
  assert(NcBatchWanted(Msg,0u) && NcBatchWanted(Msg,3u));
  assert(!NcBatchWanted(Msg,1u) && !NcBatchWanted(Msg,2u));
  assert(NcSelectiveSent(&State,Msg,60000ull)==3u);
  /* A background bit immediately regains ordinary cadence as oldest. */
  assert(build(First+1ull,First+3ull,First+3ull,60001ull)==1u);
  assert(NcBatchWanted(Msg,0u) && !NcBatchWanted(Msg,1u));
  assert(build(First+1ull,First+3ull,0ull,60001ull)==2u);
  assert(build(First+1ull,First+3ull,First+3ull,270000ull)==2u);
  for(i=1u;i<=16u;i++) {
    assert(NcSelectiveDelayUs(0u,i,0)==NcBatchRetryUs(0u,i));
    assert(NcSelectiveDelayUs(100000u,i,0)<=100000u);
    assert(NcSelectiveDelayUs(100000u,i,1)<=NC_BATCH_RECOVERY_RETRY_MAX_MS*1000u);
  }
  assert(NcSelectiveDelayUs(0u,16u,1)==NC_BATCH_RECOVERY_RETRY_MAX_MS*1000u);
}

static void moving_gap_fleet(void)
{
  static const UINT32 sizes[]={1u,2u,4u,8u,14u,28u,32u,64u,128u};
  UINT32 i,peer,step;
  for(i=0;i<sizeof(sizes)/sizeof(sizes[0]);i++) {
    UINT64 requested=0ull,legacy=0ull;
    for(peer=0;peer<sizes[i];peer++) {
      reset();
      /* One contiguous sequence recovered per 10 ms. At every scan
       * another 256 are absent. A gap-only timer resets on each shift.
       * Each call models an eligible scan after the initial gap grace. */
      for(step=0u;step<512u;step++) {
        UINT64 now=10000ull*step+peer;
        UINT32 n=build(step,2048ull,2048ull,now);
        assert(n>0u && NcBatchWanted(Msg,255u));
        (void)NcSelectiveSent(&State,Msg,now);
        legacy+=NC_BATCH_BITS;
      }
      assert(State.Requested-State.Repeated==511ull+NC_BATCH_BITS);
      assert(State.Frames==512ull);
      requested+=State.Requested;
    }
    assert(requested<legacy);
    printf("SELECTIVE_ROLLING_GAP peers=%u scansPerPeer=512 legacyBits=%llu requestedBits=%llu\n",
        sizes[i],(unsigned long long)legacy,(unsigned long long)requested);
  }
}

static void stalled_sender(UINT64 recovery)
{
  /* The KVM run stalled at 60631 with 114 consecutive missing records. */
  UINT64 base=60631ull,now=10000ull,last=0ull;
  UINT32 attempts=0u;
  reset();
  while(now<120000000ull) {
    UINT32 count=build(base,base+114ull,recovery,now);
    if(State.Frames>=3ull) assert(count==1u && NcBatchWanted(Msg,0u));
    else assert(count>0u && count<=114u);
    attempts=NcSelectiveSent(&State,Msg,now);
    last=now;
    if(State.Frames>=3ull) {
      assert(NcSelectiveProbeFresh(&State,base,now,2000000ull));
      assert(!NcSelectiveProbeFresh(&State,base+1ull,now,2000000ull));
    }
    now+=NcSelectiveFrameGapUs(&State,base,0u,attempts);
  }
  assert(State.Frames<=70ull && State.Requested<=409ull);
  assert(!NcSelectiveProbeFresh(&State,base,last+2000000ull,2000000ull));
  assert(NcSelectiveFrameGapUs(&State,base+1ull,0u,0u)==2000u);
  assert(build(base+1ull,base+114ull,0ull,now)==113u);
  (void)NcSelectiveSent(&State,Msg,now);
  assert(!NcSelectiveProbing(&State,base+1ull));
  printf("STALLED_120S frames=%llu bits=%llu\n",
      (unsigned long long)(State.Frames-1ull),(unsigned long long)(State.Requested-113ull));
}

int main(void)
{
  stalled_sender(0ull);
  stalled_sender(60631ull+114ull);
  retained_and_unavailable();
  rolling_overlap();
  bounded_retry_and_promotion();
  moving_gap_fleet();
  puts("SELECTIVE_RETRY_PASS");
  return 0;
}

