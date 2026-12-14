#define _POSIX_C_SOURCE 200809L
#include "titan.h"
#include <stdio.h>
#include <time.h>
#include <string.h>
#include <assert.h>
static tn_gf gf;
static uint8_t raw[64*1400],parity[16*1400],ref[16*1400],symbols[80*1400],present[80],scratch[2*16*16+16*1400],h[32];
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec*1e-9;}
int main(void){
 unsigned i,j,m;double a,b;const unsigned loops=1800;
 for(i=0;i<sizeof(raw);i++)raw[i]=(uint8_t)(i*7+(i>>8));
 tn_gf_init(&gf);tn_fec_encode(&gf,64,16,1400,raw,ref);
 for(m=0;m<2;m++){
  if(tn_gf_set_backend(&gf,m))continue;
  a=now();for(i=0;i<loops;i++)assert(!tn_fec_encode(&gf,64,8,1400,raw,parity));b=now();
  assert(!memcmp(parity,ref,8*1400));
  printf("%s RS64+8 encode: %.2f MB/s source bytes\n",m?"AVX2":"scalar",sizeof(raw)*loops/(b-a)/1e6);
  a=now();for(i=0;i<loops;i++){
   memcpy(symbols,raw,sizeof(raw));memcpy(symbols+sizeof(raw),ref,sizeof(ref));memset(present,1,80);
   for(j=0;j<4;j++){unsigned p=(i+j*13)%64;memset(symbols+p*1400,0,1400);present[p]=0;}
   assert(tn_fec_recover(&gf,64,16,1400,symbols,present,scratch,sizeof(scratch))==4);
  }b=now();assert(!memcmp(symbols,raw,sizeof(raw)));
  printf("%s RS64+16 recover 4 missing: %.2f MB/s source bytes\n",m?"AVX2":"scalar",sizeof(raw)*loops/(b-a)/1e6);
 }
 a=now();for(i=0;i<loops;i++)tn_sha256(raw,sizeof(raw),h);b=now();printf("scalar SHA256: %.2f MB/s (digest prefix %02x%02x)\n",sizeof(raw)*loops/(b-a)/1e6,h[0],h[1]);
 return 0;
}
