#define NC_MANIFEST_HOST_TEST
#include "../NetClonePkg/NetCloneImageManifest.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static void DigestHex(const UINT8 D[32],char Out[65]) {
  static const char H[]="0123456789abcdef";
  size_t I;
  for(I=0;I<32u;I++) {Out[I*2u]=H[D[I]>>4u];Out[I*2u+1u]=H[D[I]&15u];}
  Out[64]='\0';
}
static void CheckDigest(const void *Input,size_t Bytes,const char *Expected,size_t Chunk) {
  NC_SHA256_CONTEXT S;
  UINT8 D[32], One[32];char Hex[65];
  size_t I;
  NcSha256Init(&S);NcSha256Update(&S,Input,Bytes);NcSha256Final(&S,One);
  NcSha256Init(&S);
  for(I=0;I<Bytes;) {
    size_t N=Bytes-I<Chunk?Bytes-I:Chunk;
    NcSha256Update(&S,(const UINT8 *)Input+I,N);I+=N;
  }
  NcSha256Final(&S,D);DigestHex(D,Hex);
  assert(strcmp(Hex,Expected)==0);
  assert(NcSha256Equal(D,One));
  D[0]^=1u;assert(!NcSha256Equal(D,One));
}
int main(void) {
  static const char Empty[]="";
  static const char Abc[]="abc";
  UINT8 *Million;
  NC_IMAGE_MANIFEST M,N;
  UINT8 Wire[NC_MANIFEST_WIRE_BYTES];
  size_t I;
  CheckDigest(Empty,0u,"e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",1u);
  CheckDigest(Abc,3u,"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",1u);
  Million=(UINT8 *)malloc(1000000u);
  assert(Million!=NULL);memset(Million,'a',1000000u);
  CheckDigest(Million,1000000u,"cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0",1460u);
  free(Million);
  memset(&M,0,sizeof(M));M.Encoding=NC_MANIFEST_SPARSE;M.SectorBytes=4096u;
  M.ExpandedBytes=8388608ull;M.SourceRevision=7ull;
  for(I=0;I<16u;I++)M.SessionId[I]=(UINT8)(I+1u);
  for(I=0;I<32u;I++)M.ExpandedSha256[I]=(UINT8)(I+1u);
  assert(NcManifestSerialize(&M,Wire));assert(NcManifestParse(Wire,sizeof(Wire),&N));
  assert(N.Encoding==M.Encoding && N.SectorBytes==M.SectorBytes &&
         N.ExpandedBytes==M.ExpandedBytes && N.SourceRevision==M.SourceRevision &&
         memcmp(N.SessionId,M.SessionId,16u)==0 &&
         memcmp(N.ExpandedSha256,M.ExpandedSha256,32u)==0);
  assert(!NcManifestParse(Wire,sizeof(Wire)-1u,&N));
  Wire[0]^=1u;assert(!NcManifestParse(Wire,sizeof(Wire),&N));Wire[0]^=1u;
  Wire[7]^=1u;assert(!NcManifestParse(Wire,sizeof(Wire),&N));Wire[7]^=1u;
  Wire[12]=0xffu;assert(!NcManifestParse(Wire,sizeof(Wire),&N));Wire[12]=0u;
  assert(NcManifestParse(Wire,sizeof(Wire),&N));
  M.ExpandedBytes=8388609ull;assert(!NcManifestSerialize(&M,Wire));
  M.ExpandedBytes=8388608ull;memset(M.SessionId,0,16u);assert(!NcManifestSerialize(&M,Wire));
  puts("NetClone SHA256 vectors and v2 manifest wire contract: PASS");
  return 0;
}
