#ifndef NETCLONE_CAPTURE_PLAN_H
#define NETCLONE_CAPTURE_PLAN_H
#ifdef NC_CAPTURE_PLAN_HOST_TEST
#include <stdint.h>
typedef uint64_t UINT64;
typedef uint32_t UINT32;
#endif
#define NC_CAPTURE_MAX_PARTITIONS 128u
#define NC_CAPTURE_RESERVE_BYTES (16ull*1024ull*1024ull)
typedef struct {UINT64 First,Last;} NC_CAPTURE_RANGE;
typedef struct {
  UINT64 FirstUsable,LastUsable;
  UINT32 Count;
  NC_CAPTURE_RANGE Part[NC_CAPTURE_MAX_PARTITIONS];
} NC_CAPTURE_MAP;
/* Reject overlap and invalid extents; do not truncate partition lists. */
static inline int NcCaptureAddRange(NC_CAPTURE_MAP *M,UINT64 First,UINT64 Last)
{
  UINT32 I;
  if(M->Count>=NC_CAPTURE_MAX_PARTITIONS || First>Last ||
     First<M->FirstUsable || Last>M->LastUsable)return 0;
  for(I=0u;I<M->Count;I++)
    if(First<=M->Part[I].Last && Last>=M->Part[I].First)return 0;
  M->Part[M->Count].First=First;M->Part[M->Count].Last=Last;M->Count++;
  return 1;
}
/* Always preserve every partition and all LBAs outside usable GPT bounds.
 * Return a bounded span to the next policy boundary (unordered entries OK). */
static inline UINT64 NcCaptureSpan(const NC_CAPTURE_MAP *M,UINT64 Lba,
                                  UINT64 Max,int *Normalize)
{
  UINT32 I;
  UINT64 N=Max;
  *Normalize=0;
  if(!M || Max==0ull)return Max;
  if(Lba<M->FirstUsable)
    return M->FirstUsable-Lba<N?M->FirstUsable-Lba:N;
  if(Lba>M->LastUsable)return N;
  if(M->LastUsable-Lba<N-1ull)N=M->LastUsable-Lba+1ull;
  for(I=0u;I<M->Count;I++){
    if(Lba>=M->Part[I].First && Lba<=M->Part[I].Last)
      return M->Part[I].Last-Lba<N-1ull?M->Part[I].Last-Lba+1ull:N;
    if(M->Part[I].First>Lba && M->Part[I].First-Lba<N)
      N=M->Part[I].First-Lba;
  }
  *Normalize=1;return N;
}
/* Include multipart cluster rounding and conservative metadata headroom. */
static inline int NcCaptureFits(UINT64 Encoded,UINT64 Free,UINT64 PartLimit,UINT64 Cluster)
{
  UINT64 Parts,Overhead;
  if(!PartLimit || !Cluster || Free<NC_CAPTURE_RESERVE_BYTES)return 0;
  Parts=Encoded/PartLimit+(Encoded%PartLimit!=0ull);
  if(Parts>=1000ull || Parts>(~0ull-NC_CAPTURE_RESERVE_BYTES)/Cluster)return 0;
  Overhead=NC_CAPTURE_RESERVE_BYTES+Parts*Cluster;
  return Free>=Overhead && Encoded<=Free-Overhead;
}
static inline int NcCaptureCount(UINT64 *Stored,UINT64 Bytes,UINT64 Header,int Zero)
{
  UINT64 Payload=Zero?0ull:Bytes;
  if(Header>~0ull-Payload || *Stored>~0ull-Header-Payload)return 0;
  *Stored+=Header+Payload;return 1;
}
#endif
