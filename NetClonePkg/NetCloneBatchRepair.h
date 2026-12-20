/** Bitmap selective repeat with bounded sequence coalescing.
 * Successful transmission never implies receiver acknowledgement. */
#ifndef NETCLONE_BATCH_REPAIR_H
#define NETCLONE_BATCH_REPAIR_H
#ifdef NC_BATCH_HOST_TEST
#include <stdint.h>
typedef uint8_t UINT8;
typedef uint32_t UINT32;
typedef uint64_t UINT64;
#endif
#define NC_BATCH_MAGIC 0x4E43424Du
#define NC_BATCH_BITS 256u
#define NC_BATCH_BYTES 44u
#define NC_BATCH_QUEUE_SLOTS 65536u
#define NC_BATCH_COOLDOWN_MS 20u
#define NC_BATCH_RECOVERY_CREDIT (4u*NC_BATCH_BITS)
#define NC_BATCH_RECOVERY_RETRY_MIN_MS 250u
#define NC_BATCH_RECOVERY_RETRY_MAX_MS 2000u
/* Observe a completed gap only on a first attempt (Karn-style). No
 * unbounded retry delay; new gaps still get the fast initial request. */
static inline UINT32 NcBatchRetryUs(UINT32 SampleUs,UINT32 Attempts) {
  UINT32 R=SampleUs>50000u?100000u:SampleUs*2u;
  if(R<20000u)R=20000u;
  while(Attempts>1u && R<100000u){R=R>50000u?100000u:R*2u;Attempts--;}
  return R;
}
static inline UINT32 NcBatchRttUpdate(UINT32 Old,UINT32 Sample) {
  if(Sample<1000u || Sample>100000u)return Old;
  return Old==0u?Sample:(Old*7u+Sample)/8u;
}
typedef struct {
  UINT64 Seq;
  UINT32 Key,LastMs;
  UINT8 Pending,Sent,RecoveryAttempts,LastTargeted,SharedWaiter,GapSampled;
} NC_BATCH_ENTRY;
typedef struct {
  NC_BATCH_ENTRY Entry[NC_BATCH_QUEUE_SLOTS];
  UINT64 Queue[NC_BATCH_QUEUE_SLOTS];
  UINT32 Read,Write,Count,InFlight;
  UINT64 AsyncSent,AsyncFailed,AckedRequests;
  UINT64 TargetedAttempts,StreamAttempts,TargetedFallbacks;
  UINT64 RecoveryFloor,RecoveryDeferred,RecoveryPruned;
  UINT32 RecoveryActive;
  UINT64 Frames,Queued,Coalesced,Full,Sent,Failed,Stale;
} NC_BATCH_QUEUE;
/* The cached 12-byte wire header stores length or sparse token at +8.
 * A zero field is a repeated EOF. A sequenced zero-run is image data. */
static inline int NcBatchDataRecord(const UINT8 *Packet) {
  return (Packet[8]|Packet[9]|Packet[10]|Packet[11])!=0;
}
static inline void NcBatchEncode(UINT8 *M,UINT64 Base) {
  UINT32 I;
  M[0]=0x4e; M[1]=0x43; M[2]=0x42; M[3]=0x4d;
  for(I=0u;I<8u;I++)M[4u+I]=(UINT8)(Base>>(56u-I*8u));
  for(I=12u;I<NC_BATCH_BYTES;I++)M[I]=0u;
}
static inline UINT64 NcBatchBase(const UINT8 *M) {
  UINT64 B=0ull; UINT32 I;
  for(I=0u;I<8u;I++)B=(B<<8)|M[4u+I];
  return B;
}
static inline void NcBatchSet(UINT8 *M,UINT32 Offset) {
  if(Offset<NC_BATCH_BITS)M[12u+(Offset>>3)]|=(UINT8)(1u<<(Offset&7u));
}
static inline int NcBatchWanted(const UINT8 *M,UINT32 Offset) {
  return Offset<NC_BATCH_BITS && (M[12u+(Offset>>3)]&(1u<<(Offset&7u)))!=0u;
}
/* During replay hold, grant repair credit relative to the minimum
 * cumulative receiver sequence. Never use successful UDP TX as an ACK.
 * Requests outside credit are retriable, never removed from the cache. */
static inline void NcBatchRecoverySet(NC_BATCH_QUEUE *Q,UINT64 Floor) {
  Q->RecoveryFloor=Floor;Q->RecoveryActive=1u;
}
static inline void NcBatchRecoveryClear(NC_BATCH_QUEUE *Q) {
  Q->RecoveryActive=0u;
}
static inline int NcBatchRecoveryAllows(const NC_BATCH_QUEUE *Q,UINT64 Seq) {
  return !Q->RecoveryActive ||
    (Seq>=Q->RecoveryFloor && Seq-Q->RecoveryFloor<NC_BATCH_RECOVERY_CREDIT);
}
static inline UINT32 NcBatchCooldown(const NC_BATCH_QUEUE *Q,const NC_BATCH_ENTRY *E) {
  UINT32 N;
  if(!Q->RecoveryActive)return NC_BATCH_COOLDOWN_MS;
  N=E->RecoveryAttempts;
  if(N>3u)N=3u;
  return NC_BATCH_RECOVERY_RETRY_MIN_MS<<N;
}
static inline int NcBatchOffer(NC_BATCH_QUEUE *Q,UINT64 Seq,UINT32 Key,UINT32 Now) {
  NC_BATCH_ENTRY *E=&Q->Entry[(UINT32)Seq&(NC_BATCH_QUEUE_SLOTS-1u)];
  if(!NcBatchRecoveryAllows(Q,Seq)){Q->RecoveryDeferred++;return 0;}
  if(E->Seq==Seq && (E->Pending || (E->Sent && ((UINT32)(Now-E->LastMs)<NcBatchCooldown(Q,E) || (UINT32)(Now-E->LastMs)>0x80000000u)))){
    if(E->Pending==1u && E->Key!=Key)E->SharedWaiter=1u;
    Q->Coalesced++; return 0;
  }
  if(E->Pending || Q->Count>=NC_BATCH_QUEUE_SLOTS){Q->Full++;return -1;}
  if(E->Seq!=Seq){E->GapSampled=0u;E->Sent=0u;E->RecoveryAttempts=0u;E->LastTargeted=0u;}
  E->SharedWaiter=0u;
  E->Seq=Seq;E->Key=Key;E->Pending=1u;
  Q->Queue[Q->Write]=Seq;Q->Write=(Q->Write+1u)&(NC_BATCH_QUEUE_SLOTS-1u);
  Q->Count++;Q->Queued++;return 1;
}
/* Only after an admitted client request. A repeated request, a different
 * client or a failed local TX must not count as another first gap. */
static inline int NcBatchSampleGap(NC_BATCH_QUEUE *Q,UINT64 Seq) {
  NC_BATCH_ENTRY *E=&Q->Entry[(UINT32)Seq&(NC_BATCH_QUEUE_SLOTS-1u)];
  if(E->Seq!=Seq || E->Pending!=1u || E->GapSampled)return 0;
  E->GapSampled=1u;
  return 1;
}
/* If a targeted submission failed, or the receiver still asks after a
 * successful local TX, try the original stream route on its next attempt.
 * Backpressure (EFI_NOT_READY) never consumes an attempt. */
static inline int NcBatchForceStream(const NC_BATCH_QUEUE *Q,UINT64 Seq) {
  const NC_BATCH_ENTRY *E=&Q->Entry[(UINT32)Seq&(NC_BATCH_QUEUE_SLOTS-1u)];
  return E->Seq!=Seq || E->Pending!=1u || E->SharedWaiter || E->LastTargeted;
}
static inline void NcBatchRouteAttempt(NC_BATCH_QUEUE *Q,UINT64 Seq,int Targeted) {
  NC_BATCH_ENTRY *E=&Q->Entry[(UINT32)Seq&(NC_BATCH_QUEUE_SLOTS-1u)];
  if(E->Seq!=Seq || E->Pending!=1u)return;
  if(Targeted)Q->TargetedAttempts++;
  else {
    if(E->LastTargeted)Q->TargetedFallbacks++;
    Q->StreamAttempts++;
  }
  E->LastTargeted=(UINT8)(Targeted!=0);
}
static inline int NcBatchPop(NC_BATCH_QUEUE *Q,UINT64 *Seq,UINT32 *Key) {
  NC_BATCH_ENTRY *E;
  if(Q->Count==0u)return 0;
  *Seq=Q->Queue[Q->Read];Q->Read=(Q->Read+1u)&(NC_BATCH_QUEUE_SLOTS-1u);Q->Count--;
  E=&Q->Entry[(UINT32)*Seq&(NC_BATCH_QUEUE_SLOTS-1u)];
  *Key=E->Key;E->Pending=0u;return 1;
}
/* A queued entry stays owned until accepted; an accepted repair remains
 * owned until its firmware completion. No duplicate in-flight sequence. */
static inline int NcBatchPeek(NC_BATCH_QUEUE *Q,UINT64 *Seq,UINT32 *Key) {
  if(Q->Count==0u)return 0;
  *Seq=Q->Queue[Q->Read];
  *Key=Q->Entry[(UINT32)*Seq&(NC_BATCH_QUEUE_SLOTS-1u)].Key;
  return 1;
}
static inline void NcBatchFlight(NC_BATCH_QUEUE *Q,UINT64 Seq) {
  NC_BATCH_ENTRY *E=&Q->Entry[(UINT32)Seq&(NC_BATCH_QUEUE_SLOTS-1u)];
  if(E->Seq==Seq && E->Pending==0u){E->Pending=2u;Q->InFlight++;}
}
static inline void NcBatchDone(NC_BATCH_QUEUE *Q,UINT64 Seq,UINT32 Now,int Ok) {
  NC_BATCH_ENTRY *E=&Q->Entry[(UINT32)Seq&(NC_BATCH_QUEUE_SLOTS-1u)];
  if(E->Seq!=Seq)return;
  if(E->Pending==2u){E->Pending=0u;Q->InFlight--;if(Ok)Q->AsyncSent++;else Q->AsyncFailed++;}
  E->Sent=(UINT8)(Ok!=0);E->LastMs=Now;
  if(Ok && Q->RecoveryActive && E->RecoveryAttempts<3u)E->RecoveryAttempts++;
  if(Ok)Q->Sent++;else Q->Failed++;
}
#endif
