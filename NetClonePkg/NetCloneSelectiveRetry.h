/** Receiver-side retry history for the existing NCBM bitmap.
 *
 * A moving gap changes the first bit, but most of the same sequences
 * can still be in flight. Keep history by absolute sequence across shifts.
 * It is a scheduling hint only and can never advance a receive ledger.
 */
#ifndef NETCLONE_SELECTIVE_RETRY_H
#define NETCLONE_SELECTIVE_RETRY_H
#include "NetCloneBatchRepair.h"
#include "NetCloneReplayWindow.h"

typedef struct {
  UINT64 Seq, LastUs;
  UINT32 Attempts;
} NC_SELECTIVE_ENTRY;

typedef struct {
  /* A monotonically advancing bitmap needs at most one window of tags. */
  NC_SELECTIVE_ENTRY Entry[NC_BATCH_BITS];
  UINT64 Frames, Requested, Repeated, RetainedSkips, CooldownSkips;
  UINT64 LastBase;
  UINT32 SameBaseFrames;
} NC_SELECTIVE_RETRY;

/* A receiver can keep seeing an unchanged gap long after TX has stopped.
 * Count successfully submitted frames at this exact base. Do not inherit
 * the per-bit attempt history of an older window when the base advances. */
static inline int NcSelectiveProbing(const NC_SELECTIVE_RETRY *State,
                                    UINT64 First)
{
  return State->LastBase==First && State->SameBaseFrames>=3u;
}

/* A recent bit-zero request already probes the missing record. Leave
 * legacy tail probes available for a missing EOF or a failed control TX. */
static inline int NcSelectiveProbeFresh(const NC_SELECTIVE_RETRY *State,
                                       UINT64 First, UINT64 NowUs, UINT64 AgeUs)
{
  const NC_SELECTIVE_ENTRY *E=&State->Entry[First%NC_BATCH_BITS];
  return NcSelectiveProbing(State,First) && E->Attempts && E->Seq==First &&
         NowUs-E->LastUs<AgeUs;
}

/* Every successfully sent bitmap arms the frame timer, even when bit
 * zero is cooling down. A suffix-only frame carries no RTT sample. */
static inline UINT32 NcSelectiveFrameGapUs(const NC_SELECTIVE_RETRY *State,
                                           UINT64 First, UINT32 RttUs,
                                           UINT32 Attempts)
{
  if(!State->Frames || State->LastBase != First) return 2000u;
  if(NcSelectiveProbing(State,First)) {
    /* 125, 250, 500, 1000, then 1900 ms. Leave headroom under the
     * two-second tail deadline for station jitter and the next scan. */
    if(State->SameBaseFrames>=7u) return 1900000u;
    return 125000u << (State->SameBaseFrames-3u);
  }
  return NcBatchRetryUs(RttUs,Attempts);
}

static inline UINT32 NcSelectiveDelayUs(UINT32 RttUs, UINT32 Attempts,
                                       int RecoverySuffix)
{
  UINT32 Ms;
  /* Always keep the oldest hole on the ordinary adaptive timer. Only
   * back off repeated secondary bits below an admitted exclusive head.
   * The first retry stays fast in case the whole request was lost. */
  if(!RecoverySuffix || Attempts < 2u)
    return NcBatchRetryUs(RttUs,Attempts);
  Ms = NC_BATCH_RECOVERY_RETRY_MIN_MS;
  while(Attempts > 2u && Ms < NC_BATCH_RECOVERY_RETRY_MAX_MS) {
    Ms *= 2u;
    Attempts--;
  }
  if(Ms > NC_BATCH_RECOVERY_RETRY_MAX_MS) Ms = NC_BATCH_RECOVERY_RETRY_MAX_MS;
  return Ms * 1000u;
}

/* The caller serializes this bounded snapshot with RX ingress. A missing
 * optional tag table simply leaves the reorder window authoritative. */
static inline UINT32 NcSelectiveBuild(NC_SELECTIVE_RETRY *State, UINT8 *Msg,
    UINT64 First, UINT64 Exclusive, UINT64 RecoveryHead,
    UINT32 Base, UINT32 Slots, const UINT64 *Seq, const UINT8 *Valid,
    const UINT64 *Tags, UINT32 TagSlots, UINT64 Floor,
    UINT64 NowUs, UINT32 RttUs)
{
  UINT32 Bit, Count = 0u;
  NcBatchEncode(Msg,First);
  if(Exclusive <= First || !Slots || (Slots & (Slots-1u)) != 0u) return 0u;
  /* Progressive narrowing changes only the request. No change to the
   * committed sequence, retained data or sender recovery window. */
  if(NcSelectiveProbing(State,First)) Exclusive=First+1ull;
  for(Bit=0u; Bit < NC_BATCH_BITS && Bit < Slots && Bit < Exclusive-First; Bit++) {
    UINT64 Want = First + Bit;
    UINT32 Slot = (Base + Bit) & (Slots-1u);
    const NC_SELECTIVE_ENTRY *E = &State->Entry[Want % NC_BATCH_BITS];
    if(Valid[Slot] && Seq[Slot] == Want) continue;
    if(NcRxIngressDecision(Tags,TagSlots,Floor,Want) == NC_RX_DUPLICATE) {
      State->RetainedSkips++;
      continue;
    }
    if(E->Attempts && E->Seq == Want &&
       NowUs-E->LastUs < NcSelectiveDelayUs(RttUs,E->Attempts,
                                             Bit != 0u && Want < RecoveryHead)) {
      State->CooldownSkips++;
      continue;
    }
    NcBatchSet(Msg,Bit);
    Count++;
  }
  return Count;
}

/* Called only after successful control TX. Return the attempt count for
 * bit zero, or zero if this frame only requested newly exposed suffixes. */
static inline UINT32 NcSelectiveSent(NC_SELECTIVE_RETRY *State,
                                     const UINT8 *Msg, UINT64 NowUs)
{
  UINT64 First = NcBatchBase(Msg);
  UINT32 Bit, Attempts = 0u;
  if(!State->Frames || State->LastBase!=First) State->SameBaseFrames=0u;
  if(State->SameBaseFrames<7u) State->SameBaseFrames++;
  State->Frames++;
  State->LastBase = First;
  for(Bit=0u; Bit < NC_BATCH_BITS; Bit++) {
    UINT64 Want;
    NC_SELECTIVE_ENTRY *E;
    if(!NcBatchWanted(Msg,Bit)) continue;
    Want = First + Bit;
    E = &State->Entry[Want % NC_BATCH_BITS];
    if(E->Seq != Want) E->Attempts = 0u;
    if(E->Attempts) State->Repeated++;
    E->Seq = Want;
    E->LastUs = NowUs;
    if(E->Attempts < 16u) E->Attempts++;
    State->Requested++;
    if(Bit == 0u) Attempts = E->Attempts;
  }
  return Attempts;
}
#endif
