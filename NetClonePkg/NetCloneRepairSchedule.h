/** @file
 * Repair scheduling policy for a shared multicast stream.
 *
 * Each receiver schedules NACKs at different deterministic offsets based on
 * its local IPv4 station key AND missing sequence. This avoids 28 identical
 * firmware timers hitting the server in the same millisecond. The stagger
 * is bounded and never suppresses a required repair or advances ExpectedSeq.
 */
#ifndef NETCLONE_REPAIR_SCHED_H
#define NETCLONE_REPAIR_SCHED_H
#ifdef NC_REPAIR_HOST_TEST
#include <stdint.h>
typedef uint32_t UINT32;
typedef uint64_t UINT64;
#endif
#define NC_REPAIR_BASE_GAP_WAIT_US 10000ull
#define NC_REPAIR_MAX_JITTER_US 38000u
#define NC_REPAIR_RETX_INTERVAL_US 50000ull
#define NC_REPAIR_CTRL_BUDGET_US 2000ull
#define NC_REPAIR_CTRL_RX_MAX 16u
/* A uniformly mixed integer is not a random security primitive; no secret
 * or authentication is derived from it. All arithmetic is specified unsigned. */
static inline UINT32 NcRepairMix32(UINT32 X) {
  X^=X>>16; X*=0x7feb352du; X^=X>>15;
  X*=0x846ca68bu; X^=X>>16; return X;
}
static inline UINT32 NcRepairJitterUs(UINT32 StationKey,UINT64 MissingSeq) {
  UINT32 Folded=(UINT32)MissingSeq ^ (UINT32)(MissingSeq>>32);
  return NcRepairMix32(StationKey ^ NcRepairMix32(Folded)) %
         (NC_REPAIR_MAX_JITTER_US+1u);
}
static inline UINT64 NcRepairFirstRequestAfterUs(UINT32 StationKey,UINT64 Seq) {
  return NC_REPAIR_BASE_GAP_WAIT_US+(UINT64)NcRepairJitterUs(StationKey,Seq);
}
/* All repairs receive finite service, but a busy control socket must not
 * indefinitely monopolize the sender: its next call picks up the backlog. */
static inline int NcRepairCanContinue(UINT32 Processed,UINT64 ElapsedUs) {
  return Processed<NC_REPAIR_CTRL_RX_MAX &&
         (Processed==0u || ElapsedUs<NC_REPAIR_CTRL_BUDGET_US);
}
#endif
