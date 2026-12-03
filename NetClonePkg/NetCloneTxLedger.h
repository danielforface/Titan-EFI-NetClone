/** @file
 * Bounded UDP4 TX ownership ledger. Preparation for opt-in pipelined sender.
 * The current synchronous, QEMU-qualified transmitter remains unchanged.
 * Never recycle a slot on timeout or after Cancel alone: only a firmware
 * terminal completion retires its token. Treat undrained slots as fatal.
 */
#ifndef NETCLONE_TX_LEDGER_H
#define NETCLONE_TX_LEDGER_H
#ifdef NC_TX_LEDGER_HOST_TEST
#include <stdint.h>
typedef uint32_t UINT32;
typedef uint64_t UINT64;
#endif

#define NC_TX_LEDGER_CAPACITY 64u
#define NC_TX_SLOT_FREE 0u
#define NC_TX_SLOT_RESERVED 1u
#define NC_TX_SLOT_ACTIVE 2u
#define NC_TX_SLOT_CANCEL_PENDING 3u
#define NC_TX_SLOT_COMPLETE 4u

typedef struct {
  UINT32 State;
  UINT64 Generation;
  UINT64 Sequence;
  UINT64 SubmittedUs;
  UINT32 PayloadBytes;
} NC_TX_LEDGER_SLOT;

typedef struct {
  NC_TX_LEDGER_SLOT Slots[NC_TX_LEDGER_CAPACITY];
  UINT32 Capacity;
  UINT32 Active;
  UINT64 NextGeneration;
  UINT64 CompletedBytes;
} NC_TX_LEDGER;

static inline void NcTxLedgerInit(NC_TX_LEDGER *L, UINT32 Capacity) {
  UINT32 I;
  if (!L) return;
  if (!Capacity || Capacity > NC_TX_LEDGER_CAPACITY) Capacity = NC_TX_LEDGER_CAPACITY;
  L->Capacity=Capacity; L->Active=0u; L->NextGeneration=1ull; L->CompletedBytes=0ull;
  for(I=0u; I<NC_TX_LEDGER_CAPACITY; ++I) {
    L->Slots[I].State=NC_TX_SLOT_FREE;
    L->Slots[I].Generation=0ull;
    L->Slots[I].Sequence=0ull;
    L->Slots[I].SubmittedUs=0ull;
    L->Slots[I].PayloadBytes=0u;
  }
}
/* Reserve owns the slot and backing buffer, even before firmware submission. */
static inline int NcTxLedgerReserve(NC_TX_LEDGER *L, UINT64 Seq, UINT32 Bytes,
                                    UINT32 *Index, UINT64 *Generation) {
  UINT32 I;
  if(!L || !Index || !Generation || !L->Capacity ||
     L->Capacity>NC_TX_LEDGER_CAPACITY || L->Active>=L->Capacity ||
     L->NextGeneration==0ull || L->NextGeneration==(UINT64)~(UINT64)0) return 0;
  for(I=0u; I<L->Capacity; ++I) if(L->Slots[I].State==NC_TX_SLOT_FREE) {
    NC_TX_LEDGER_SLOT *S=&L->Slots[I];
    S->State=NC_TX_SLOT_RESERVED; S->Generation=L->NextGeneration++;
    S->Sequence=Seq; S->PayloadBytes=Bytes; S->SubmittedUs=0ull;
    L->Active++; *Index=I; *Generation=S->Generation; return 1;
  }
  return 0;
}
static inline NC_TX_LEDGER_SLOT *NcTxLedgerMatch(NC_TX_LEDGER *L, UINT32 I, UINT64 Gen) {
  if(!L || I>=L->Capacity || !Gen) return 0;
  return L->Slots[I].Generation==Gen && L->Slots[I].State!=NC_TX_SLOT_FREE
           ? &L->Slots[I] : 0;
}
/* A rejected EFI_UDP4.Transmit never owns the buffer. */
static inline int NcTxLedgerSubmit(NC_TX_LEDGER *L, UINT32 I, UINT64 Gen, UINT64 Us) {
  NC_TX_LEDGER_SLOT *S=NcTxLedgerMatch(L,I,Gen);
  if(!S || S->State!=NC_TX_SLOT_RESERVED) return 0;
  S->State=NC_TX_SLOT_ACTIVE; S->SubmittedUs=Us; return 1;
}
static inline int NcTxLedgerCancelRequested(NC_TX_LEDGER *L, UINT32 I, UINT64 Gen) {
  NC_TX_LEDGER_SLOT *S=NcTxLedgerMatch(L,I,Gen);
  if(!S || (S->State!=NC_TX_SLOT_ACTIVE && S->State!=NC_TX_SLOT_CANCEL_PENDING)) return 0;
  S->State=NC_TX_SLOT_CANCEL_PENDING; return 1;
}
/* Only call after token has a TERMINAL status, including EFI_ABORTED. */
static inline int NcTxLedgerComplete(NC_TX_LEDGER *L, UINT32 I, UINT64 Gen, int Success) {
  NC_TX_LEDGER_SLOT *S=NcTxLedgerMatch(L,I,Gen);
  if(!S || (S->State!=NC_TX_SLOT_ACTIVE && S->State!=NC_TX_SLOT_CANCEL_PENDING)) return 0;
  if(Success) L->CompletedBytes+=(UINT64)S->PayloadBytes;
  S->State=NC_TX_SLOT_COMPLETE;
  return 1;
}
/* A failed, callback-retired TX can retry the SAME immutable packet.
 * Keep the generation and reservation; do not double count completion. */
static inline int NcTxLedgerRetry(NC_TX_LEDGER *L,UINT32 I,UINT64 Gen) {
  NC_TX_LEDGER_SLOT *S=NcTxLedgerMatch(L,I,Gen);
  if(!S || S->State!=NC_TX_SLOT_COMPLETE)return 0;
  S->State=NC_TX_SLOT_RESERVED;S->SubmittedUs=0ull;return 1;
}
/* Rejected submission or terminal completion only. Never release pending TX. */
static inline int NcTxLedgerRelease(NC_TX_LEDGER *L, UINT32 I, UINT64 Gen) {
  NC_TX_LEDGER_SLOT *S=NcTxLedgerMatch(L,I,Gen);
  if(!S || (S->State!=NC_TX_SLOT_RESERVED && S->State!=NC_TX_SLOT_COMPLETE)
     || L->Active==0u) return 0;
  S->State=NC_TX_SLOT_FREE; L->Active--; return 1;
}
static inline int NcTxLedgerDrained(const NC_TX_LEDGER *L) {
  return L && L->Active==0u;
}
#endif
