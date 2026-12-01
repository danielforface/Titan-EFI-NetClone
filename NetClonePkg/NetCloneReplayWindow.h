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
/* Give the last write/feedback a bounded opportunity to arrive before
 * speculative suffix repair. Explicit NACKs are still served immediately.
 * An EOF-only gap uses the EOF repeat path, not a full recovery burst. */
static inline int NcFinalRecoveryDue(UINT64 Now,UINT64 LastAdvance,
                                    UINT64 Expected,UINT64 EofSeq)
{
  return Expected<EofSeq && Now>=LastAdvance &&
         Now-LastAdvance>=NC_FINAL_QUIET_US;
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
