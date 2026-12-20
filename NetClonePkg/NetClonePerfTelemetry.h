/** Portable firmware transfer telemetry. NO hardware side effects. */
#ifndef NETCLONE_PERF_TELEMETRY_H
#define NETCLONE_PERF_TELEMETRY_H
#ifdef NC_PERF_HOST_TEST
#include <stdint.h>
typedef uint32_t UINT32;
typedef uint64_t UINT64;
typedef unsigned char BOOLEAN;
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#endif

#define NC_PERF_WINDOW_MS 5000u
typedef struct {
  BOOLEAN Armed;
  UINT32 AtMs;
  UINT64 WireBytes, ZeroBytes, Nacks, Repairs, CacheMisses;
} NC_PERF_TRACKER;
typedef struct {
  UINT32 WindowMs;
  UINT32 NewDataKiBps, LogicalKiBps, NacksPerSec, RepairsPerSec;
  UINT32 MissesPerSec, NacksPer1000Packets;
} NC_PERF_DELTA;

static inline void NcPerfReset(NC_PERF_TRACKER *S)
{
  if (S != 0) {
    S->Armed=FALSE;
    S->AtMs=0u;
    S->WireBytes=S->ZeroBytes=S->Nacks=S->Repairs=S->CacheMisses=0ull;
  }
}
static inline UINT32 NcPerfBound32(UINT64 Value)
{
  return Value>0xFFFFFFFFull?0xFFFFFFFFu:(UINT32)Value;
}
static inline BOOLEAN NcPerfCollect(
    NC_PERF_TRACKER *S, NC_PERF_DELTA *Out, UINT32 NowMs,
    UINT64 WireBytes, UINT64 ZeroBytes, UINT64 Nacks,
    UINT64 Repairs, UINT64 CacheMisses)
{
  UINT32 Elapsed;
  UINT64 Dw,Dz,Dn,Dr,Dm,PacketCount;
  if (S==0 || Out==0) return FALSE;
  if (!S->Armed || WireBytes<S->WireBytes || ZeroBytes<S->ZeroBytes ||
      Nacks<S->Nacks || Repairs<S->Repairs || CacheMisses<S->CacheMisses) {
    S->Armed=TRUE;
    S->AtMs=NowMs;
    S->WireBytes=WireBytes;
    S->ZeroBytes=ZeroBytes;
    S->Nacks=Nacks;
    S->Repairs=Repairs;
    S->CacheMisses=CacheMisses;
    return FALSE;
  }
  Elapsed=(UINT32)(NowMs-S->AtMs);
  if (Elapsed<NC_PERF_WINDOW_MS) return FALSE;
  Dw=WireBytes-S->WireBytes;
  Dz=ZeroBytes-S->ZeroBytes;
  Dn=Nacks-S->Nacks;
  Dr=Repairs-S->Repairs;
  Dm=CacheMisses-S->CacheMisses;
  Out->WindowMs=Elapsed;
  Out->NewDataKiBps=NcPerfBound32((Dw/1024ull)*1000ull/Elapsed);
  Out->LogicalKiBps=NcPerfBound32(((Dw+Dz)/1024ull)*1000ull/Elapsed);
  Out->NacksPerSec=NcPerfBound32(Dn*1000ull/Elapsed);
  Out->RepairsPerSec=NcPerfBound32(Dr*1000ull/Elapsed);
  Out->MissesPerSec=NcPerfBound32(Dm*1000ull/Elapsed);
  /* NACKs include duplicate requests: NOT a physical Ethernet loss rate. */
  PacketCount=Dw/1460ull;
  Out->NacksPer1000Packets=PacketCount?
      NcPerfBound32(Dn*1000ull/PacketCount):0u;
  S->AtMs=NowMs;
  S->WireBytes=WireBytes;
  S->ZeroBytes=ZeroBytes;
  S->Nacks=Nacks;
  S->Repairs=Repairs;
  S->CacheMisses=CacheMisses;
  return TRUE;
}
#endif
