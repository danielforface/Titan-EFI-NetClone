#include "titan.h"
static const uint32_t K[64]={
0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
static uint32_t rr(uint32_t x,unsigned n){return (x>>n)|(x<<(32-n));}
static void block(uint32_t *h,const uint8_t *p){
 uint32_t w[64],a,b,c,d,e,f,g,z,t,u;unsigned i;
 for(i=0;i<16;i++)w[i]=(uint32_t)p[4*i]<<24|(uint32_t)p[4*i+1]<<16|(uint32_t)p[4*i+2]<<8|p[4*i+3];
 for(i=16;i<64;i++){uint32_t x=w[i-15],y=w[i-2];w[i]=w[i-16]+(rr(x,7)^rr(x,18)^(x>>3))+w[i-7]+(rr(y,17)^rr(y,19)^(y>>10));}
 a=h[0];b=h[1];c=h[2];d=h[3];e=h[4];f=h[5];g=h[6];z=h[7];
 for(i=0;i<64;i++){t=z+(rr(e,6)^rr(e,11)^rr(e,25))+((e&f)^(~e&g))+K[i]+w[i];u=(rr(a,2)^rr(a,13)^rr(a,22))+((a&b)^(a&c)^(b&c));z=g;g=f;f=e;e=d+t;d=c;c=b;b=a;a=t+u;}
 h[0]+=a;h[1]+=b;h[2]+=c;h[3]+=d;h[4]+=e;h[5]+=f;h[6]+=g;h[7]+=z;
}
void tn_sha256_init(tn_sha256_ctx *c){
 static const uint32_t h[8]={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
 unsigned i;for(i=0;i<8;i++)c->h[i]=h[i];c->bytes=0;c->used=0;
}
void tn_sha256_update(tn_sha256_ctx *c,const void *data,size_t n){
 const uint8_t *p=data;size_t take,i;c->bytes+=(uint64_t)n;
 if(c->used){take=64-c->used;if(take>n)take=n;for(i=0;i<take;i++)c->buf[c->used+i]=p[i];c->used+=take;if(take){p+=take;n-=take;}if(c->used==64){block(c->h,c->buf);c->used=0;}}
 while(n>=64){block(c->h,p);p+=64;n-=64;}
 for(i=0;i<n;i++)c->buf[c->used+i]=p[i];
 c->used+=n;
}
void tn_sha256_final(tn_sha256_ctx *c,uint8_t out[32]){
 uint64_t bits=c->bytes*8;uint8_t last[128];size_t i,len;
 for(i=0;i<128;i++)last[i]=0;
 for(i=0;i<c->used;i++)last[i]=c->buf[i];
 last[c->used]=0x80;len=c->used<56?64:128;
 for(i=0;i<8;i++)last[len-1-i]=(uint8_t)(bits>>(8*i));
 block(c->h,last);if(len==128)block(c->h,last+64);
 for(i=0;i<32;i++)out[i]=(uint8_t)(c->h[i/4]>>(24-8*(i%4)));
}
void tn_sha256(const void *data,size_t n,uint8_t out[32]){
 tn_sha256_ctx c;tn_sha256_init(&c);tn_sha256_update(&c,data,n);tn_sha256_final(&c,out);
}
