#include "titan.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static tn_gf gf;
static unsigned state=0xabcdef01u;
static unsigned rnd(void){state^=state<<13;state^=state>>17;state^=state<<5;return state;}
int main(void){
 uint8_t d[64*1400],s[80*1400],p[80],scratch[2*16*16+16*1400],h[32],packet[1448],decoded[32];
 tn_packet x={1,2,3,4,5,64,16,1400,0},y;unsigned i,j,runs=0;
 const uint8_t expect[32]={0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad};
 tn_sha256("abc",3,h);assert(tn_equal(h,expect,32));assert(tn_crc32("123456789",9)==0xcbf43926u);
 tn_gf_init(&gf);for(i=0;i<sizeof(d);i++)d[i]=(uint8_t)rnd();
 for(unsigned mode=0;mode<2;mode++){if(tn_gf_set_backend(&gf,mode))continue;
 for(unsigned loss=0;loss<=16;loss++)for(unsigned trial=0;trial<20;trial++){
  memcpy(s,d,sizeof(d));assert(!tn_fec_encode(&gf,64,16,1400,d,s+sizeof(d)));memset(p,1,sizeof(p));
  for(i=0;i<loss;i++){do{j=rnd()%80;}while(!p[j]);p[j]=0;memset(s+j*1400,0,1400);}
  assert(tn_fec_recover(&gf,64,16,1400,s,p,scratch,sizeof(scratch))>=0);assert(!memcmp(s,d,sizeof(d)));runs++;
 }}
 memset(p,1,sizeof(p));for(i=0;i<17;i++)p[i]=0;assert(tn_fec_recover(&gf,64,16,1400,s,p,scratch,sizeof(scratch))<0);
 assert(tn_pack(packet,sizeof(packet),&x,d)==1448);assert(!tn_unpack(&y,packet,sizeof(packet)));assert(y.chunk==3&&y.symbol==5);packet[42]^=1;assert(tn_unpack(&y,packet,sizeof(packet))<0);
 assert(tn_decode(TN_ZERO,0,0,decoded,sizeof(decoded))==0);for(i=0;i<sizeof(decoded);i++)assert(!decoded[i]);
 assert(tn_decode(TN_LZ4,(const uint8_t *)"\x00\x00\x00",3,decoded,sizeof(decoded))<0);
 {
  tn_governor g;tn_budget b;tn_observation o={60000000,1000000,115000000,95,1500,50,3000};
  assert(!tn_governor_init(&g,80000000,1000000,115000000));
  assert(!tn_governor_step(&g,&o,&b)&&b.total==60000000&&b.data+b.repair==b.total);
  o.pressure_pct=10;o.loss_permyriad=0;o.repair_pct=5;o.service_us=20;
  for(i=0;i<40;i++){o.committed=g.rate;assert(!tn_governor_step(&g,&o,&b));}
  assert(g.rate>100000000&&g.rate<=115000000);
  tn_manifest mf={.bytes=1024,.chunk=512,.count=2,.sector=512};tn_job job;uint8_t bits[1],hash[32]={0},image[32]={3};
  assert(tn_job_begin(&job,&mf,image,9,10,1024,512,0,bits,1)<0);
  assert(!tn_job_begin(&job,&mf,image,9,10,1024,512,1,bits,1));
  assert(tn_job_flush(&job,1)<0&&tn_job_written(&job,0,1,0)<0);
  assert(tn_job_written(&job,1,1,1)==1&&tn_job_written(&job,1,1,1)==0);
  assert(tn_job_flush(&job,1)<0&&tn_job_written(&job,0,1,1)==1);
  assert(tn_job_flush(&job,0)<0&&!tn_job_flush(&job,1));
  assert(tn_job_verify(&job,image)<0&&!tn_job_verify(&job,hash));
  assert(tn_job_stage_identity(&job,0)<0&&!tn_job_stage_identity(&job,1));
  assert(tn_job_commit(&job,8,10,image,1)<0&&tn_job_commit(&job,9,10,image,0)<0);
  assert(!tn_job_commit(&job,9,10,image,1)&&!tn_job_commit(&job,9,10,image,1)&&job.state==TN_COMMITTED);
 }
 printf("core PASS: %u erasure patterns, SHA-256, CRC32, packet bounds, decoder rejects invalid input\n",runs);
 return 0;
}
