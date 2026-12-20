/** @file
 * Choose the destination of an existing cached stream repair.
 *
 * A request bitmap can arrive before other peers report the same hole.
 * Target a single receiver only when every other member of the frozen
 * cohort has already advanced past the requested sequence. These hints
 * never release replay credit or establish durable completion.
 */
#ifndef NETCLONE_REPAIR_ROUTE_H
#define NETCLONE_REPAIR_ROUTE_H
#ifdef NC_REPAIR_ROUTE_HOST_TEST
#include <stdint.h>
typedef uint32_t UINT32;
typedef uint64_t UINT64;
#endif

typedef struct {
  UINT64 Head;             /* Exclusive issued data frontier, before EOF. */
  UINT64 First, Second;    /* Two smallest expected sequences, ties included. */
  UINT32 Owner;
  UINT32 Members, Seen;
  int Valid;
} NC_REPAIR_ROUTE;

static inline void NcRepairRouteInit(NC_REPAIR_ROUTE *R, UINT32 AuthorizedCount,
                                     UINT64 Head)
{
  R->Head = R->First = R->Second = Head;
  R->Owner = R->Seen = 0u;
  R->Members = AuthorizedCount;
  R->Valid = AuthorizedCount > 1u;
}

/* Once per distinct authorized member, once per service batch. If a report
 * is missing, stale or ahead of the issued head, use normal stream delivery.
 * In particular, a missing report is not evidence of an isolated loss. */
static inline void NcRepairRouteObserve(NC_REPAIR_ROUTE *R, UINT32 Key,
                                        UINT64 Expected, int Fresh)
{
  if (!Fresh || Key == 0u || Expected > R->Head || R->Seen >= R->Members) {
    R->Valid = 0;
    return;
  }
  R->Seen++;
  if (Expected < R->First) {
    R->Second = R->First;
    R->First = Expected;
    R->Owner = Key;
  } else if (Expected < R->Second) {
    R->Second = Expected;
  }
}

/* O(1) per datagram. Preserve the normal stream destination for singleton
 * sessions, ambiguous gaps, retries forced back to the group, and EOF. */
static inline int NcRepairRouteTarget(const NC_REPAIR_ROUTE *R, UINT64 Seq,
                                      UINT32 Key, int ForceShared)
{
  return !ForceShared && R->Valid && R->Seen == R->Members &&
         Key == R->Owner && Seq >= R->First && Seq < R->Second;
}
#endif
