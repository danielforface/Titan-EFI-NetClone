/** @file
 * Cohort repair coalescing for genuinely SHARED multicast gaps.
 *
 * Distinct receiver NACKs for identical seq in a bounded short window are
 * evidence of shared loss. Repair first two by the proven per-peer unicast
 * path, then replay a single cached datagram by multicast for 3+ clients.
 * Multicast is only marked successful after EFI Transmit completes.
 * The original client can retry later if a grouped replay was also lost.
 */
#ifndef NETCLONE_GROUP_REPAIR_H
#define NETCLONE_GROUP_REPAIR_H
#ifdef NC_GROUP_REPAIR_HOST_TEST
#include <stdint.h>
typedef uint32_t UINT32;
typedef uint64_t UINT64;
#endif
#define NC_GROUP_REPAIR_SLOTS 128u
#define NC_GROUP_REPAIR_OBSERVE_MS 125u
#define NC_GROUP_REPAIR_RETRY_MS 150u
#define NC_GROUP_REPAIR_QUORUM 3u
#define NC_GROUP_REPAIR_UNICAST 0u
#define NC_GROUP_REPAIR_MULTICAST 1u
#define NC_GROUP_REPAIR_WAIT 2u
typedef struct {
  UINT64 Seq;
  UINT32 StartedMs,MulticastMs;
  UINT32 FirstKeys[NC_GROUP_REPAIR_QUORUM];
  UINT32 UniqueCount;
  UINT32 Ready;
  UINT32 MulticastOk;
} NC_GROUP_REPAIR_ENTRY;
typedef struct {
  NC_GROUP_REPAIR_ENTRY Entry[NC_GROUP_REPAIR_SLOTS];
  UINT64 Grouped,Suppressed,Fallback;
} NC_GROUP_REPAIR_STATE;
static inline void NcGroupRepairInit(NC_GROUP_REPAIR_STATE *S) {
  UINT32 I,J;
  if(!S)return;
  S->Grouped=S->Suppressed=S->Fallback=0ull;
  for(I=0u;I<NC_GROUP_REPAIR_SLOTS;I++){
    NC_GROUP_REPAIR_ENTRY *E=&S->Entry[I];
    E->Seq=0ull;E->StartedMs=E->MulticastMs=0u;
    E->UniqueCount=E->Ready=E->MulticastOk=0u;
    for(J=0u;J<NC_GROUP_REPAIR_QUORUM;J++)E->FirstKeys[J]=0u;
  }
}
static inline UINT32 NcGroupRepairObserve(
 NC_GROUP_REPAIR_STATE *S,UINT64 Seq,UINT32 ReceiverKey,UINT32 NowMs) {
  NC_GROUP_REPAIR_ENTRY *E;
  UINT32 I;
  if(!S || ReceiverKey==0u)return NC_GROUP_REPAIR_UNICAST;
  E=&S->Entry[(UINT32)Seq & (NC_GROUP_REPAIR_SLOTS-1u)];
  if(!E->Ready || E->Seq!=Seq ||
      (UINT32)(NowMs-E->StartedMs)>NC_GROUP_REPAIR_OBSERVE_MS) {
    E->Seq=Seq;E->StartedMs=NowMs;E->MulticastMs=0u;
    E->UniqueCount=0u;E->MulticastOk=0u;E->Ready=1u;
    for(I=0u;I<NC_GROUP_REPAIR_QUORUM;I++)E->FirstKeys[I]=0u;
  }
  if(E->MulticastOk &&
     (UINT32)(NowMs-E->MulticastMs)<=NC_GROUP_REPAIR_RETRY_MS){
    S->Suppressed++;
    return NC_GROUP_REPAIR_WAIT;
  }
  for(I=0u;I<E->UniqueCount;I++)
    if(E->FirstKeys[I]==ReceiverKey)break;
  if(I==E->UniqueCount && E->UniqueCount<NC_GROUP_REPAIR_QUORUM)
    E->FirstKeys[E->UniqueCount++]=ReceiverKey;
  return E->UniqueCount>=NC_GROUP_REPAIR_QUORUM &&
         !E->MulticastOk?NC_GROUP_REPAIR_MULTICAST:
                          NC_GROUP_REPAIR_UNICAST;
}
static inline void NcGroupRepairCommit(
 NC_GROUP_REPAIR_STATE *S,UINT64 Seq,UINT32 NowMs,int Successful) {
  NC_GROUP_REPAIR_ENTRY *E;
  if(!S)return;
  E=&S->Entry[(UINT32)Seq & (NC_GROUP_REPAIR_SLOTS-1u)];
  if(!E->Ready || E->Seq!=Seq)return;
  if(Successful) {E->MulticastOk=1u;E->MulticastMs=NowMs;S->Grouped++;}
  else {S->Fallback++;} /* Preserve unicast for failed multicast attempt. */
}
#endif
