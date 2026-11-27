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
static inline int NcReplayUnsafe(UINT64 Next,UINT64 Expected,
                                 UINT32 CacheSlots,UINT32 Reserve) {
  UINT64 Distance;
  if(CacheSlots<=Reserve || Expected>Next)return 1;
  Distance=Next-Expected;
  return Distance>=(UINT64)(CacheSlots-Reserve);
}
#endif
