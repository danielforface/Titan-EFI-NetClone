/** @file
 * Prevent irrevocable retransmission-cache eviction while a frozen receiver
 * cohort is stalled behind a missing multicast sequence.
 *
 * Note: "next" is the next UNASSIGNED stream sequence, Expected is the
 * receiver's first uncommitted sequence. This policy never skips lost data.
 */
#ifndef NETCLONE_REPLAY_WINDOW_H
#define NETCLONE_REPLAY_WINDOW_H
#ifdef NC_REPLAY_HOST_TEST
#include <stdint.h>
typedef uint32_t UINT32;
typedef uint64_t UINT64;
#endif
#define NC_REPLAY_RESERVE_SLOTS 1024u
#define NC_REPLAY_WATCHDOG_US 120000000ull
#define NC_REPLAY_CHECK_INTERVAL 64u
#define NC_RECOVERY_HEAD_INTERVAL_US 100000ull
#define NC_RECOVERY_SEED_INTERVAL_US 50000ull
#define NC_RECOVERY_SEED_MAX 256u
#define NC_FINAL_QUIET_US 1000000ull
#define NC_RECOVERY_MIN_ADVANCE 256ull
/* A tag is published only after the data record is retained in the tank.
 * A live receive window cannot contain two sequences aliasing one tag.
 * Zero-initialized tags encode seq+1, never seq alone. */
#define NC_RX_ADMIT 0u
#define NC_RX_OLD 1u
#define NC_RX_DUPLICATE 2u
static inline UINT32 NcRxIngressDecision(const UINT64 *Tags,UINT32 Slots,
                                         UINT64 Floor,UINT64 Seq)
{
  if(Seq<Floor)return NC_RX_OLD;
  if(Tags && Slots && (Slots&(Slots-1u))==0u &&
     Seq-Floor<(UINT64)Slots && Seq!=~0ull &&
     Tags[(UINT32)Seq&(Slots-1u)]==Seq+1ull)return NC_RX_DUPLICATE;
  return NC_RX_ADMIT;
}
static inline void NcRxIngressRetained(UINT64 *Tags,UINT32 Slots,
                                      UINT64 Floor,UINT64 Seq)
{
  if(Tags && Slots && (Slots&(Slots-1u))==0u &&
     Seq>=Floor && Seq-Floor<(UINT64)Slots && Seq!=~0ull)
    Tags[(UINT32)Seq&(Slots-1u)]=Seq+1ull;
}
/* A fresh receiver reporting a stationary cumulative sequence despite
 * an issued suffix needs a head hint before the cache is half full. */
#define NC_EARLY_REPLAY_STALL_MS 750u
#define NC_EARLY_REPLAY_ENTER 2048ull
#define NC_EARLY_REPLAY_EXIT 512ull
static inline int NcReplayEarlyHold(UINT64 Next,UINT64 Expected,
                                    UINT32 NoAdvanceMs,int Holding)
{
  if(Expected>Next)return 0;
  return Next-Expected>=(Holding?NC_EARLY_REPLAY_EXIT:NC_EARLY_REPLAY_ENTER) &&
         (Holding || NoAdvanceMs>=NC_EARLY_REPLAY_STALL_MS);
}
/* Give the last write/feedback a bounded opportunity to arrive before
 * speculative suffix repair. Explicit NACKs are still served immediately.
 * An EOF-only gap uses the EOF repeat path, not a full recovery burst. */
static inline int NcFinalRecoveryDue(UINT64 Now,UINT64 LastAdvance,
                                    UINT64 Expected,UINT64 EofSeq)
{
  return Expected<EofSeq && Now>=LastAdvance &&
         Now-LastAdvance>=NC_FINAL_QUIET_US;
}
/* An ACK can be one heartbeat behind even without loss. During a
 * protective hold, announce the issued head immediately but allow one
 * existing head period for feedback before sending unsolicited data.
 * Repeated heartbeats at the same sequence do not renew LastForwardMs.
 * Unsigned subtraction tolerates wrap of the governor's 32-bit clock. */
static inline int NcReplaySeedGrace(int HasReport,UINT64 Expected,
                                    UINT32 NowMs,UINT32 LastForwardMs)
{
  return HasReport && Expected!=0ull &&
         (UINT32)(NowMs-LastForwardMs)<NC_RECOVERY_HEAD_INTERVAL_US/1000ull;
}
#define NC_RECOVERY_MIN_BYTES (8ull*1024ull*1024ull)
/* An exclusive head describes only sequences already issued.
 * Bound requests by actual receive credit and never fabricate a sequence. */
static inline UINT64 NcRecoveryBoundHead(UINT64 Expected,UINT64 Head,UINT32 Slots)
{
  if(Head<=Expected)return Expected;
  return Head-Expected>(UINT64)Slots?Expected+(UINT64)Slots:Head;
}
static inline UINT32 NcRecoverySpan(UINT64 Expected,UINT64 Head)
{
  if(Head<=Expected)return 0u;
  return Head-Expected>NC_RECOVERY_SEED_MAX?NC_RECOVERY_SEED_MAX:(UINT32)(Head-Expected);
}
static inline int NcRecoveryMeaningful(UINT64 Expected,UINT64 Base,
                                       UINT64 Bytes,UINT64 BaseBytes)
{
  return (Expected>=Base && Expected-Base>=NC_RECOVERY_MIN_ADVANCE) ||
         (Bytes>=BaseBytes && Bytes-BaseBytes>=NC_RECOVERY_MIN_BYTES);
}
/* Sender credit must fit both sender cache and receiver reorder ring.
 * Enter catchup at half of safe capacity and release at one quarter;
 * retained space covers feedback age and outstanding TX submissions. */
static inline UINT32 NcReplayEffectiveSlots(UINT32 Cache,UINT32 Reorder) {
  return Cache<Reorder?Cache:Reorder;
}
static inline int NcReplayNeedsCatchup(UINT64 Next,UINT64 Expected,
                                     UINT32 Slots,UINT32 Reserve,int Holding) {
  UINT64 Budget;
  if(Slots<=Reserve || Expected>Next)return 1;
  Budget=(UINT64)(Slots-Reserve);
  return Next-Expected >= (Holding?Budget/4ull:Budget/2ull);
}
static inline int NcReplayUnsafe(UINT64 Next,UINT64 Expected,
                                 UINT32 CacheSlots,UINT32 Reserve) {
  UINT64 Distance;
  if(CacheSlots<=Reserve || Expected>Next)return 1;
  Distance=Next-Expected;
  return Distance>=(UINT64)(CacheSlots-Reserve);
}
#endif
