/** @file
 * TX submission window: additive growth on proven terminal EFI completions,
 * multiplicative shrink when firmware actually returns EFI_NOT_READY.
 * Maximum is merely an allocated safety capacity, not a performance target.
 * Independent of receiver packet-loss and disk backpressure governor.
 */
#ifndef NETCLONE_TX_WINDOW_H
#define NETCLONE_TX_WINDOW_H
#ifdef NC_TX_WINDOW_HOST_TEST
#include <stdint.h>
typedef uint32_t UINT32;
typedef uint64_t UINT64;
#endif
#define NC_TX_WINDOW_MAX_CAPACITY 64u
#define NC_TX_WINDOW_START 4u
typedef struct {
  UINT32 Capacity,Current,Peak,GoodCompletions,Backoffs;
  UINT64 TotalCompletions;
} NC_TX_WINDOW;
static inline void NcTxWindowInit(NC_TX_WINDOW *W,UINT32 Capacity) {
  if(!W)return;
  if(Capacity==0u || Capacity>NC_TX_WINDOW_MAX_CAPACITY)
    Capacity=NC_TX_WINDOW_MAX_CAPACITY;
  W->Capacity=Capacity;
  W->Current=Capacity<NC_TX_WINDOW_START?Capacity:NC_TX_WINDOW_START;
  W->Peak=W->Current;
  W->GoodCompletions=W->Backoffs=0u;
  W->TotalCompletions=0ull;
}
static inline void NcTxWindowCompletion(NC_TX_WINDOW *W) {
  if(!W || W->Capacity==0u)return;
  W->TotalCompletions++;
  if(W->Current>=W->Capacity)return;
  W->GoodCompletions++;
  /* Four congestion-free full-window rotations before +1 token. */
  if(W->GoodCompletions>=W->Current*4u){
    W->GoodCompletions=0u;
    W->Current++;
    if(W->Current>W->Peak)W->Peak=W->Current;
  }
}
static inline void NcTxWindowNotReady(NC_TX_WINDOW *W) {
  if(!W)return;
  W->Backoffs++;
  W->GoodCompletions=0u;
  if(W->Current>1u)W->Current=(W->Current+1u)/2u;
}
#endif
