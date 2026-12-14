#define NC_MANIFEST_HOST_TEST
#include "../NetClonePkg/NetCloneIndexedImage.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#define B 4096u
#define N 4u
static UINT8 Image[N*B],Data[2][2*B],Manifest[128+N*96],Encoded[B],Raw[B],Wire[N*B+128],Out[N*B];
static UINTN PartBytes[2];
static void be(UINT8 *p,UINT64 v,unsigned n){while(n){p[--n]=(UINT8)v;v>>=8;}}
static UINT64 le(const UINT8 *p,unsigned n){UINT64 v=0;while(n)v=(v<<8)|p[--n];return v;}
static void seal(void){NcIxSha(Manifest,sizeof(Manifest)-40,Manifest+sizeof(Manifest)-40);}
static void entry(unsigned i,unsigned part,unsigned codec,const UINT8 *payload,UINTN len){
 UINT8 *e=Manifest+88+i*96;be(e,i,8);be(e+8,part,4);be(e+12,codec,4);be(e+16,PartBytes[part],8);
 be(e+24,B,4);be(e+28,len,4);NcIxSha(Image+i*B,B,e+32);NcIxSha(payload,len,e+64);
 if(len)memcpy(Data[part]+PartBytes[part],payload,len);
 PartBytes[part]+=len;
}
static void fixture(void){
 UINT8 sparse[524],lz[32];UINTN p=0;
 memset(Manifest,0,sizeof(Manifest));memset(Image,0,sizeof(Image));memset(PartBytes,0,sizeof(PartBytes));
 memcpy(Manifest,"TITANIX1",8);be(Manifest+8,1,4);be(Manifest+12,512,4);be(Manifest+16,sizeof(Image),8);
 be(Manifest+24,B,8);be(Manifest+80,N,8);
 for(unsigned i=0;i<B;i++)Image[i]=(UINT8)(i*17+3);
 memset(Image+2*B+512,0x53,512);memset(Image+3*B,'Z',B);
 NcIxSha(Image,sizeof(Image),Manifest+32);
 entry(0,0,NC_IX_RAW,Image,B);entry(1,0,NC_IX_ZERO,Image,0);
 be(sparse,1,4);be(sparse+4,512,4);be(sparse+8,512,4);memset(sparse+12,0x53,512);
 entry(2,1,NC_IX_SPARSE,sparse,sizeof(sparse));
 lz[p++]=0x1f;lz[p++]='Z';lz[p++]=1;lz[p++]=0;
 {unsigned ext=B-1-5-4-15;while(ext>=255){lz[p++]=255;ext-=255;}lz[p++]=(UINT8)ext;}
 lz[p++]=0x50;for(unsigned i=0;i<5;i++)lz[p++]='Z';
 entry(3,1,NC_IX_LZ4,lz,p);
 memcpy(Manifest+sizeof(Manifest)-8,"TICMIT01",8);seal();
}
static int load(void *ctx,UINT32 part,UINT64 off,UINT8 *out,UINTN n){
 (void)ctx;if(part>=2||off>PartBytes[part]||n>PartBytes[part]-off)return -1;
 memcpy(out,Data[part]+off,n);return 0;
}
static UINTN read_all(NC_IX_STREAM *s,UINTN step){
 UINTN at=0;for(;;){UINTN n=step;if(n>sizeof(Wire)-at)n=sizeof(Wire)-at;
  assert(n&&NcIxStreamRead(s,&n,Wire+at)==0);if(!n)break;at+=n;
 }return at;
}
static void verify_wire(UINTN n){
 UINTN p=24,at=0;unsigned zero=0,data=0;
 assert(n>=32&&!memcmp(Wire,"NCLSPRS1",8)&&le(Wire+8,4)==1&&le(Wire+12,4)==512&&le(Wire+16,8)==sizeof(Image));
 while(p+8<=n){
  UINT32 kind=(UINT32)le(Wire+p,4),len=(UINT32)le(Wire+p+4,4);p+=8;
  if(kind==2){assert(len==0&&at==sizeof(Image)&&p==n&&zero&&data);assert(!memcmp(Out,Image,sizeof(Image)));return;}
  assert(len&&len%512==0&&len<=sizeof(Image)-at);
  if(kind==0){memset(Out+at,0,len);zero++;}
  else{assert(kind==1&&len<=n-p);memcpy(Out+at,Wire+p,len);p+=len;data++;}
  at+=len;
 }assert(0);
}
int main(void){
 NC_IX_MANIFEST m;NC_IX_STREAM s;UINTN n;
 fixture();assert(!NcIxManifestOpen(&m,Manifest,sizeof(Manifest)));
 assert(!NcIxStreamInit(&s,&m,load,NULL,Encoded,Raw,B));
 for(unsigned step=1;step<=4097;step=step*2+1){NcIxStreamReset(&s);verify_wire(read_all(&s,step));}
 Data[1][12]^=1;NcIxStreamReset(&s);n=sizeof(Wire);
 assert(NcIxStreamRead(&s,&n,Wire)<0&&n==0);
 n=8;assert(NcIxStreamRead(&s,&n,Wire)<0&&n==0);
 Data[1][12]^=1;NcIxStreamReset(&s);verify_wire(read_all(&s,17));
 /* Even with a correctly rehashed index, an altered source digest cannot
  * cause a synthetic EOF. */
 Manifest[32]^=1;seal();assert(!NcIxManifestOpen(&m,Manifest,sizeof(Manifest)));
 assert(!NcIxStreamInit(&s,&m,load,NULL,Encoded,Raw,B));n=sizeof(Wire);
 assert(NcIxStreamRead(&s,&n,Wire)<0&&n==0);
 fixture();Manifest[88+7]=1;seal();assert(NcIxManifestOpen(&m,Manifest,sizeof(Manifest))<0);
 fixture();Manifest[88+96+15]=3;seal();assert(NcIxManifestOpen(&m,Manifest,sizeof(Manifest))<0);
 fixture();Manifest[sizeof(Manifest)-1]^=1;assert(NcIxManifestOpen(&m,Manifest,sizeof(Manifest))<0);
 puts("TITAN_INDEXED_NATIVE_PASS all codecs, partial reads, multipart, reset, zero runs, bad payload/index/source/EOF");
 return 0;
}
