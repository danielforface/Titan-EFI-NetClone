#include "titan.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>
static uint32_t x=0xdaddeed5;
static uint32_t r(void){x^=x<<13;x^=x>>17;x^=x<<5;return x;}
static uint8_t in[4096],encoded[4096],out[4096],scratch[4096+65536*4];
int main(void){
 unsigned i,j;tn_packet p;tn_manifest m;
 for(i=0;i<20000;i++){
  size_t n=r()%sizeof(in),len=(r()%sizeof(out))+1;
  for(j=0;j<n;j++)in[j]=(uint8_t)r();
  (void)tn_decode(r()%6,in,n,out,len);
  (void)tn_unpack(&p,in,n);
  (void)tn_manifest_open(&m,in,n);
 }
 for(i=0;i<500;i++){
  size_t n=(1+r()%8)*512;unsigned codec;size_t stored;
  for(j=0;j<n;j++)in[j]=(i%4==0)?0:(i%4==1)?(uint8_t)r():(i%4==2)?(uint8_t)(j%31):(j<512?(uint8_t)r():0);
  assert(!tn_encode_exact(in,n,512,encoded,sizeof(encoded),scratch,sizeof(scratch),&codec,&stored));
  assert(stored<=n&&!tn_decode(codec,encoded,stored,out,n)&&!memcmp(out,in,n));
 }
 puts("PASS: 20,000 malformed decoder/packet/manifest inputs and 500 exact encoder roundtrips");
}
