#define NC_REPLAY_HOST_TEST
#include "../NetClonePkg/NetCloneReplayWindow.h"
#include <assert.h>
#include <stdio.h>
int main(void) {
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
  puts("REPLAY_WINDOW_27_CLIENTS_NO_EVICTION_PASS");
  return 0;
}
