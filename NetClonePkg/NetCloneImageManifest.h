/** @file
 * Portable SHA-256 and versioned image-manifest wire contract.
 * This is NOT a signature or peer authentication mechanism. Never authorize
 * destructive I/O or automatic reboot from an unauthenticated manifest.
 */
#ifndef NETCLONE_IMAGE_MANIFEST_H
#define NETCLONE_IMAGE_MANIFEST_H
#ifdef NC_MANIFEST_HOST_TEST
#include <stdint.h>
#include <stddef.h>
typedef uint8_t UINT8;
typedef uint32_t UINT32;
typedef uint64_t UINT64;
typedef size_t UINTN;
typedef UINT8 BOOLEAN;
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
#endif

#define NC_MANIFEST_MAGIC 0x4e434d32u /* NCM2 */
#define NC_MANIFEST_VERSION 2u
#define NC_MANIFEST_WIRE_BYTES 80u
#define NC_MANIFEST_RAW 1u
#define NC_MANIFEST_SPARSE 2u
#define NC_SHA256_BYTES 32u
#define NC_SHA256_MAX_INPUT_BYTES 0x1fffffffffffffffull

typedef struct {
  UINT32 H[8];
  UINT8 Pending[64];
  UINTN Used;
  UINT64 TotalBytes;
} NC_SHA256_CONTEXT;

static inline UINT32 NcSha256Rotate(UINT32 X, UINT32 N) {
  return (X >> N) | (X << (32u - N));
}
static inline void NcSha256Compress(NC_SHA256_CONTEXT *S, const UINT8 *P) {
  static const UINT32 K[64] = {
    0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
    0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
    0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
    0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
    0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
    0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
    0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
    0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
  };
  UINT32 W[64],A,B,C,D,E,F,G,H;
  UINTN I;
  for (I=0;I<16u;I++) {
    W[I]=((UINT32)P[I*4u]<<24)|((UINT32)P[I*4u+1u]<<16)|((UINT32)P[I*4u+2u]<<8)|P[I*4u+3u];
  }
  for (I=16u;I<64u;I++) {
    UINT32 X=W[I-15u], Y=W[I-2u];
    UINT32 S0=NcSha256Rotate(X,7u)^NcSha256Rotate(X,18u)^(X>>3u);
    UINT32 S1=NcSha256Rotate(Y,17u)^NcSha256Rotate(Y,19u)^(Y>>10u);
    W[I]=W[I-16u]+S0+W[I-7u]+S1;
  }
  A=S->H[0];B=S->H[1];C=S->H[2];D=S->H[3];
  E=S->H[4];F=S->H[5];G=S->H[6];H=S->H[7];
  for (I=0;I<64u;I++) {
    UINT32 S1=NcSha256Rotate(E,6u)^NcSha256Rotate(E,11u)^NcSha256Rotate(E,25u);
    UINT32 Ch=(E&F)^((~E)&G);
    UINT32 T1=H+S1+Ch+K[I]+W[I];
    UINT32 S0=NcSha256Rotate(A,2u)^NcSha256Rotate(A,13u)^NcSha256Rotate(A,22u);
    UINT32 Maj=(A&B)^(A&C)^(B&C);
    UINT32 T2=S0+Maj;
    H=G;G=F;F=E;E=D+T1;D=C;C=B;B=A;A=T1+T2;
  }
  S->H[0]+=A;S->H[1]+=B;S->H[2]+=C;S->H[3]+=D;
  S->H[4]+=E;S->H[5]+=F;S->H[6]+=G;S->H[7]+=H;
}
static inline void NcSha256Init(NC_SHA256_CONTEXT *S) {
  static const UINT32 Init[8]={
    0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,
    0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u
  };
  UINTN I;
  for(I=0;I<8u;I++) S->H[I]=Init[I];
  S->Used=0u;S->TotalBytes=0u;
}
static inline void NcSha256Update(NC_SHA256_CONTEXT *S, const void *Data, UINTN Length) {
  const UINT8 *P=(const UINT8 *)Data;
  UINTN Left=Length, I;
  S->TotalBytes+=(UINT64)Length;
  if (S->Used!=0u) {
    while (Left!=0u && S->Used<64u) {
      S->Pending[S->Used++]=*P++;
      Left--;
    }
    if (S->Used==64u) {
      NcSha256Compress(S,S->Pending);
      S->Used=0u;
    } else {
      return; /* Keep partial block; all input was absorbed. */
    }
  }
  while (Left>=64u) {
    NcSha256Compress(S,P);
    P+=64u;
    Left-=64u;
  }
  for(I=0u;I<Left;I++) S->Pending[I]=P[I];
  S->Used=Left;
}
static inline void NcSha256Final(NC_SHA256_CONTEXT *S, UINT8 Output[NC_SHA256_BYTES]) {
  UINT64 Bits=S->TotalBytes*8ull;
  UINT8 Byte=0x80u;
  UINTN I;
  NcSha256Update(S,&Byte,1u);
  Byte=0u;
  while(S->Used!=56u) NcSha256Update(S,&Byte,1u);
  for(I=0;I<8u;I++) {
    UINT8 B=(UINT8)(Bits>>(56u-I*8u));
    NcSha256Update(S,&B,1u);
  }
  for(I=0;I<8u;I++) {
    Output[I*4u]=(UINT8)(S->H[I]>>24u);
    Output[I*4u+1u]=(UINT8)(S->H[I]>>16u);
    Output[I*4u+2u]=(UINT8)(S->H[I]>>8u);
    Output[I*4u+3u]=(UINT8)S->H[I];
  }
}
static inline BOOLEAN NcSha256Equal(const UINT8 A[32], const UINT8 B[32]) {
  UINT8 Diff=0u;
  UINTN I;
  for(I=0;I<32u;I++) Diff=(UINT8)(Diff|(UINT8)(A[I]^B[I]));
  return (BOOLEAN)(Diff==0u);
}

typedef struct {
  UINT32 Encoding;
  UINT32 SectorBytes;
  UINT64 ExpandedBytes;
  UINT8 SessionId[16];
  UINT8 ExpandedSha256[32];
  UINT64 SourceRevision;
} NC_IMAGE_MANIFEST;

static inline void NcManifestPut32(UINT8 *P,UINT32 V) {
  P[0]=(UINT8)(V>>24u); P[1]=(UINT8)(V>>16u); P[2]=(UINT8)(V>>8u); P[3]=(UINT8)V;
}
static inline void NcManifestPut64(UINT8 *P,UINT64 V) {
  UINTN I;for(I=0;I<8u;I++)P[I]=(UINT8)(V>>(56u-I*8u));
}
static inline UINT32 NcManifestGet32(const UINT8 *P) {
  return ((UINT32)P[0]<<24u)|((UINT32)P[1]<<16u)|((UINT32)P[2]<<8u)|P[3];
}
static inline UINT64 NcManifestGet64(const UINT8 *P) {
  UINT64 V=0;UINTN I;for(I=0;I<8u;I++)V=(V<<8u)|P[I];return V;
}
static inline BOOLEAN NcManifestValid(const NC_IMAGE_MANIFEST *M) {
  UINTN I; UINT8 Nonzero=0u;
  if(M==0 || (M->Encoding!=NC_MANIFEST_RAW && M->Encoding!=NC_MANIFEST_SPARSE) ||
     M->SectorBytes<128u || M->SectorBytes>65536u ||
     (M->SectorBytes&(M->SectorBytes-1u))!=0u ||
     M->ExpandedBytes==0u || M->ExpandedBytes>NC_SHA256_MAX_INPUT_BYTES ||
     M->ExpandedBytes%(UINT64)M->SectorBytes!=0ull) return FALSE;
  for(I=0;I<16u;I++) Nonzero=(UINT8)(Nonzero|M->SessionId[I]);
  if(Nonzero==0u) return FALSE;
  Nonzero=0u;
  for(I=0;I<32u;I++) Nonzero=(UINT8)(Nonzero|M->ExpandedSha256[I]);
  return (BOOLEAN)(Nonzero!=0u);
}
static inline BOOLEAN NcManifestSerialize(const NC_IMAGE_MANIFEST *M, UINT8 Out[NC_MANIFEST_WIRE_BYTES]) {
  UINTN I;
  if(Out==0 || !NcManifestValid(M)) return FALSE;
  NcManifestPut32(Out,NC_MANIFEST_MAGIC);
  NcManifestPut32(Out+4u,NC_MANIFEST_VERSION);
  NcManifestPut32(Out+8u,M->Encoding);
  NcManifestPut32(Out+12u,M->SectorBytes);
  NcManifestPut64(Out+16u,M->ExpandedBytes);
  for(I=0;I<16u;I++)Out[24u+I]=M->SessionId[I];
  for(I=0;I<32u;I++)Out[40u+I]=M->ExpandedSha256[I];
  NcManifestPut64(Out+72u,M->SourceRevision);
  return TRUE;
}
static inline BOOLEAN NcManifestParse(const UINT8 *In,UINTN Size,NC_IMAGE_MANIFEST *M) {
  UINTN I;
  if(In==0 || M==0 || Size!=NC_MANIFEST_WIRE_BYTES ||
     NcManifestGet32(In)!=NC_MANIFEST_MAGIC ||
     NcManifestGet32(In+4u)!=NC_MANIFEST_VERSION) return FALSE;
  M->Encoding=NcManifestGet32(In+8u);
  M->SectorBytes=NcManifestGet32(In+12u);
  M->ExpandedBytes=NcManifestGet64(In+16u);
  for(I=0;I<16u;I++)M->SessionId[I]=In[24u+I];
  for(I=0;I<32u;I++)M->ExpandedSha256[I]=In[40u+I];
  M->SourceRevision=NcManifestGet64(In+72u);
  return NcManifestValid(M);
}
#endif /* NETCLONE_IMAGE_MANIFEST_H */
