#include "titan.h"
#if defined(TN_HOST_ACCEL) && defined(__x86_64__)
#include <immintrin.h>
#endif
static void copy(uint8_t *d,const uint8_t *s,size_t n){while(n--)*d++=*s++;}
static void zero(uint8_t *d,size_t n){while(n--)*d++=0;}
int tn_equal(const void *a,const void *b,size_t n){const uint8_t *x=a,*y=b;unsigned v=0;while(n--)v|=*x++^*y++;return v==0;}
static uint8_t gf_mul(unsigned a,unsigned b){unsigned c=0;while(b){if(b&1)c^=a;b>>=1;a<<=1;if(a&256)a^=0x11d;}return (uint8_t)c;}
void tn_gf_init(tn_gf *g){unsigned a,b;for(a=0;a<256;a++)for(b=0;b<256;b++){g->mul[a][b]=gf_mul(a,b);if(g->mul[a][b]==1)g->inv[a]=(uint8_t)b;}g->inv[0]=0;g->backend=0;}
static int params(unsigned k,unsigned r,size_t n){return k && k<=TN_MAX_K && r<=TN_MAX_R && k+r<=255 && n && n<=TN_MAX_SYMBOL_BYTES;}
int tn_gf_set_backend(tn_gf *g,unsigned backend){
 if(!g)return -1;
 if(!backend){g->backend=0;return 0;}
#if defined(TN_HOST_ACCEL) && defined(__x86_64__)
 if(backend==1&&__builtin_cpu_supports("avx2")){g->backend=1;return 0;}
#endif
 return -1;
}
#if defined(TN_HOST_ACCEL) && defined(__x86_64__)
__attribute__((target("avx2")))
static void madd_avx2(const uint8_t *t,uint8_t *d,const uint8_t *s,size_t n){
 uint8_t hi[16];size_t i;__m256i l,h,mask=_mm256_set1_epi8(15);
 for(i=0;i<16;i++)hi[i]=t[i*16];
 l=_mm256_broadcastsi128_si256(_mm_loadu_si128((const __m128i*)t));
 h=_mm256_broadcastsi128_si256(_mm_loadu_si128((const __m128i*)hi));
 for(i=0;i+32<=n;i+=32){
  __m256i v=_mm256_loadu_si256((const __m256i*)(s+i)), a=_mm256_loadu_si256((const __m256i*)(d+i));
  __m256i z=_mm256_xor_si256(_mm256_shuffle_epi8(l,_mm256_and_si256(v,mask)),_mm256_shuffle_epi8(h,_mm256_and_si256(_mm256_srli_epi16(v,4),mask)));
  _mm256_storeu_si256((__m256i*)(d+i),_mm256_xor_si256(a,z));
 }
 for(;i<n;i++)d[i]^=t[s[i]];
}
#endif
static void madd(const tn_gf *g,uint8_t *d,const uint8_t *s,size_t n,uint8_t c){
 const uint8_t *t=g->mul[c];size_t i;if(c==0)return;
#if defined(TN_HOST_ACCEL) && defined(__x86_64__)
 if(g->backend==1&&c!=1){madd_avx2(t,d,s,n);return;}
#endif
 if(c==1){for(i=0;i<n;i++)d[i]^=s[i];}else for(i=0;i<n;i++)d[i]^=t[s[i]];
}
static uint8_t coeff(const tn_gf *g,unsigned k,unsigned row,unsigned col){return g->inv[(k+row)^col];}
int tn_fec_encode(const tn_gf *g,unsigned k,unsigned r,size_t n,const uint8_t *d,uint8_t *p){unsigned i,j;if(!g||!d||(!p&&r)||!params(k,r,n))return -1;for(i=0;i<r;i++){zero(p+i*n,n);for(j=0;j<k;j++)madd(g,p+i*n,d+j*n,n,coeff(g,k,i,j));}return 0;}
size_t tn_fec_scratch(unsigned r,size_t n){return r<=TN_MAX_R&&n<=TN_MAX_SYMBOL_BYTES?2u*r*r+r*n:0;}
int tn_fec_recover(const tn_gf *g,unsigned k,unsigned r,size_t n,uint8_t *s,uint8_t *present,void *scratch,size_t bytes){
 unsigned miss[TN_MAX_R],rows[TN_MAX_R],m=0,q=0,i,j,c,pivot;uint8_t *a=scratch,*inv,*rhs;
 if(!g||!s||!present||!params(k,r,n))return -1;
 for(i=0;i<k;i++)if(!present[i]){if(m==r)return -1;miss[m++]=i;}
 if(!m)return 0;
 for(i=0;i<r&&q<m;i++)if(present[k+i])rows[q++]=i;
 if(q!=m||!scratch||bytes<tn_fec_scratch(r,n))return -1;
 inv=a+m*m;rhs=inv+m*m;zero(inv,m*m);
 for(i=0;i<m;i++){inv[i*m+i]=1;copy(rhs+i*n,s+(k+rows[i])*n,n);
  for(j=0;j<m;j++)a[i*m+j]=coeff(g,k,rows[i],miss[j]);
  for(j=0;j<k;j++)if(present[j])madd(g,rhs+i*n,s+j*n,n,coeff(g,k,rows[i],j));
 }
 for(c=0;c<m;c++){
  for(pivot=c;pivot<m&&!a[pivot*m+c];pivot++){}
  if(pivot==m)return -1;
  if(pivot!=c){for(j=0;j<m;j++){uint8_t t=a[c*m+j];a[c*m+j]=a[pivot*m+j];a[pivot*m+j]=t;t=inv[c*m+j];inv[c*m+j]=inv[pivot*m+j];inv[pivot*m+j]=t;}}
  {uint8_t t=g->inv[a[c*m+c]];for(j=0;j<m;j++){a[c*m+j]=g->mul[t][a[c*m+j]];inv[c*m+j]=g->mul[t][inv[c*m+j]];}}
  for(i=0;i<m;i++)if(i!=c){uint8_t t=a[i*m+c];for(j=0;j<m;j++){a[i*m+j]^=g->mul[t][a[c*m+j]];inv[i*m+j]^=g->mul[t][inv[c*m+j]];}}
 }
 for(i=0;i<m;i++){uint8_t *dst=s+miss[i]*n;zero(dst,n);for(j=0;j<m;j++)madd(g,dst,rhs+j*n,n,inv[i*m+j]);}
 for(i=0;i<m;i++)present[miss[i]]=1;
 return (int)m;
}
static uint32_t crc_update(uint32_t crc,const uint8_t *p,size_t n){unsigned j;while(n--){crc^=*p++;for(j=0;j<8;j++)crc=(crc>>1)^(0xedb88320u & (0u-(crc&1u)));}return crc;}
uint32_t tn_crc32(const void *p,size_t n){return ~crc_update(~0u,p,n);}
static void put(uint8_t *p,uint64_t v,unsigned n){while(n){p[--n]=(uint8_t)v;v>>=8;}}
static uint64_t get(const uint8_t *p,unsigned n){uint64_t v=0;while(n--)v=(v<<8)|*p++;return v;}
/* CRC covers header (except CRC field) AND payload; all integers network order. */
int tn_pack(uint8_t *o,size_t cap,const tn_packet *h,const uint8_t *p){
 if(!o||!h||!p||!params(h->k,h->r,h->length)||h->symbol>=h->k+h->r||cap<TN_PACKET_HEADER+h->length||!h->session)return -1;
 put(o,0x544e5031u,4);put(o+4,1,2);put(o+6,TN_PACKET_HEADER,2);
 put(o+8,h->session,8);put(o+16,h->image_tag,8);put(o+24,h->chunk,8);put(o+32,h->block,4);
 put(o+36,h->symbol,2);put(o+38,h->k,2);put(o+40,h->r,2);put(o+42,h->length,2);
 copy(o+48,p,h->length);put(o+44,~crc_update(crc_update(~0u,o,44),p,h->length),4);
 return (int)(48+h->length);
}
int tn_unpack(tn_packet *h,const uint8_t *b,size_t n){
 if(!h||!b||n<48||get(b,4)!=0x544e5031u||get(b+4,2)!=1||get(b+6,2)!=48)return -1;
 h->session=get(b+8,8);h->image_tag=get(b+16,8);h->chunk=get(b+24,8);h->block=(uint32_t)get(b+32,4);
 h->symbol=(uint16_t)get(b+36,2);h->k=(uint16_t)get(b+38,2);h->r=(uint16_t)get(b+40,2);h->length=(uint16_t)get(b+42,2);h->crc=(uint32_t)get(b+44,4);
 if(!h->session||!params(h->k,h->r,h->length)||h->symbol>=h->k+h->r||n!=48u+h->length)return -1;
 return h->crc==~crc_update(crc_update(~0u,b,44),b+48,h->length)?0:-1;
}
/* Sparse payload: count BE32 then ordered nonoverlapping offset,len BE32 + bytes.
 * No silent clipping. Output is only valid on successful return. */
static int sparse(const uint8_t *in,size_t n,uint8_t *o,size_t size){
 size_t at=4,prev=0;uint32_t count,i;if(n<4)return -1;count=(uint32_t)get(in,4);if(count>(n-4)/8)return -1;zero(o,size);
 for(i=0;i<count;i++){size_t off,len;if(n-at<8)return -1;off=(size_t)get(in+at,4);len=(size_t)get(in+at+4,4);at+=8;
  if(off<prev||off>size||!len||len>size-off||len>n-at)return -1;
  copy(o+off,in+at,len);at+=len;prev=off+len;
 }return at==n?0:-1;
}
static int extend(const uint8_t *in,size_t n,size_t *ip,size_t *v,size_t bound){unsigned x;do{if(*ip>=n)return -1;x=in[(*ip)++];if(*v>bound||x>bound-*v)return -1;*v+=x;}while(x==255);return 0;}
/* Bounded independent LZ4 block decoder, no dictionary or frame state. */
static int lz4(const uint8_t *in,size_t n,uint8_t *o,size_t size){
 size_t ip=0,op=0;while(ip<n){unsigned t=in[ip++];size_t lit=t>>4,match=t&15,off,i;
  if(lit==15&&extend(in,n,&ip,&lit,size))return -1;
  if(lit>n-ip||lit>size-op)return -1;
  copy(o+op,in+ip,lit);ip+=lit;op+=lit;
  if(ip==n)return op==size?0:-1;
  if(n-ip<2)return -1;
  off=in[ip]|((size_t)in[ip+1]<<8);ip+=2;
  if(!off||off>op)return -1;
  if(match==15&&extend(in,n,&ip,&match,size))return -1;
  if(size-op<4||match>size-op-4)return -1;
  match+=4;for(i=0;i<match;i++)o[op+i]=o[op+i-off];op+=match;
 }return -1;
}
int tn_decode(unsigned c,const uint8_t *in,size_t n,uint8_t *o,size_t size){
 if(!o||!size||size>TN_MAX_CHUNK||(!in&&n)||n>TN_MAX_CHUNK)return -1;
 if(c==TN_ZERO){if(n)return -1;zero(o,size);return 0;}
 if(c==TN_RAW){if(n!=size)return -1;if(o!=in)copy(o,in,n);return 0;}
 if(c==TN_SPARSE)return sparse(in,n,o,size);
 if(c==TN_LZ4)return lz4(in,n,o,size);
 return -1;
}
int tn_manifest_at(const tn_manifest *m,uint64_t id,tn_object *o){
 const uint8_t *p;if(!m||!o||id>=m->count||!m->index)return -1;
 p=m->index+(size_t)id*TN_MANIFEST_ENTRY;
 o->id=get(p,8);o->part=(uint32_t)get(p+8,4);o->codec=(uint32_t)get(p+12,4);
 o->offset=get(p+16,8);o->expanded=(uint32_t)get(p+24,4);o->stored=(uint32_t)get(p+28,4);
 copy(o->digest,p+32,32);copy(o->payload_digest,p+64,32);return 0;
}
int tn_manifest_open(tn_manifest *m,const uint8_t *b,size_t size){
 uint64_t i,count,end=0,expected;uint32_t part=0;uint8_t digest[32];tn_object o;
 if(!m||!b||size<128||size>64u*1024*1024+128||!tn_equal(b,"TITANIX1",8)||get(b+8,4)!=1||!tn_equal(b+size-8,"TICMIT01",8))return -1;
 tn_sha256(b,size-40,digest);if(!tn_equal(digest,b+size-40,32))return -1;
 m->sector=(uint32_t)get(b+12,4);m->bytes=get(b+16,8);m->chunk=get(b+24,8);count=get(b+80,8);
 if((m->sector!=512&&m->sector!=4096)||!m->bytes||m->bytes%m->sector||m->chunk<m->sector||m->chunk>TN_MAX_CHUNK||m->chunk%m->sector)return -1;
 if(count!=(m->bytes-1)/m->chunk+1||count!=(size-128)/TN_MANIFEST_ENTRY||(size-128)%TN_MANIFEST_ENTRY)return -1;
 copy(m->source,b+32,32);copy(m->uuid,b+64,16);m->count=count;m->index=b+88;
 for(i=0;i<count;i++){
  if(tn_manifest_at(m,i,&o))return -1;
  expected=m->bytes-i*m->chunk;if(expected>m->chunk)expected=m->chunk;
  if(o.id!=i||o.expanded!=expected||o.codec>TN_LZ4||o.stored>o.expanded||(o.codec==TN_ZERO)!=(o.stored==0)||(o.codec==TN_RAW&&o.stored!=o.expanded))return -1;
  if(o.part==part){if(o.offset!=end)return -1;}
  else {if(part==UINT32_MAX||o.part!=part+1||o.offset||!o.stored)return -1;part=o.part;end=0;}
  if(o.offset>0xfff00000ull||o.stored>0xfff00000ull-o.offset)return -1;
  end=o.offset+o.stored;
 }
 return 0;
}
int tn_object_decode(const tn_object *o,const uint8_t *p,size_t n,uint8_t *out,size_t cap){
 uint8_t h[32];if(!o||n!=o->stored||cap<o->expanded||(!p&&n))return -1;
 tn_sha256(p,n,h);if(!tn_equal(h,o->payload_digest,32))return -1;
 /* For RAW, both digests cover exactly the same byte string. Validate
  * both before exposing output; avoid a second full memory/hash pass. */
 if(o->codec==TN_RAW){
  if(!tn_equal(h,o->digest,32))return -1;
  return tn_decode(o->codec,p,n,out,o->expanded);
 }
 if(tn_decode(o->codec,p,n,out,o->expanded))return -1;
 tn_sha256(out,o->expanded,h);return tn_equal(h,o->digest,32)?0:-1;
}
int tn_rx_init(tn_rx *r,uint64_t session,uint64_t image,uint64_t chunk,uint32_t block,unsigned k,unsigned parity,unsigned bytes,uint8_t *s,size_t cap,uint8_t *p,size_t pc){
 if(!r||!s||!p||!session||!params(k,parity,bytes)||cap<(k+parity)*(size_t)bytes||pc<k+parity)return -1;
 r->session=session;r->image=image;r->chunk=chunk;r->block=block;r->k=(uint16_t)k;r->r=(uint16_t)parity;r->bytes=(uint16_t)bytes;r->received=0;r->symbols=s;r->present=p;zero(p,k+parity);return 0;
}
int tn_rx_offer(tn_rx *r,const uint8_t *buf,size_t n){
 tn_packet h;if(!r||tn_unpack(&h,buf,n)||h.session!=r->session||h.image_tag!=r->image||h.chunk!=r->chunk||h.block!=r->block||h.k!=r->k||h.r!=r->r||h.length!=r->bytes)return -1;
 if(r->present[h.symbol])return tn_equal(r->symbols+(size_t)h.symbol*r->bytes,buf+48,r->bytes)?0:-1;
 copy(r->symbols+(size_t)h.symbol*r->bytes,buf+48,r->bytes);r->present[h.symbol]=1;r->received++;return 1;
}
int tn_rx_finish(tn_rx *r,const tn_gf *g,void *scratch,size_t bytes){
 int n;if(!r||r->received<r->k)return -1;n=tn_fec_recover(g,r->k,r->r,r->bytes,r->symbols,r->present,scratch,bytes);if(n>0)r->received+=(uint16_t)n;return n;
}
/* Early-exit, alignment-safe zero detection. Nonzero sectors are common.
 * Byte assembly avoids unaligned/aliasing UB on freestanding builds. */
static int iszero(const uint8_t *p,size_t n){
 while(n>=8u){
  if((p[0]|p[1]|p[2]|p[3]|p[4]|p[5]|p[6]|p[7])!=0)return 0;
  p+=8;n-=8;
 }
 while(n--)if(*p++)return 0;
 return 1;
}
static size_t sparse_encode(const uint8_t *in,size_t n,size_t sector,uint8_t *out,size_t cap){
 size_t i=0,at=4;uint32_t runs=0;
 while(i<n){
  size_t start,len;
  if(iszero(in+i,sector)){i+=sector;continue;}
  start=i;do{i+=sector;}while(i<n&&!iszero(in+i,sector));len=i-start;
  if(at>cap||cap-at<8||len>cap-at-8)return 0;
  put(out+at,start,4);put(out+at+4,len,4);at+=8;copy(out+at,in+start,len);at+=len;runs++;
 }
 put(out,runs,4);return at;
}
#define TN_HASH_SLOTS 65536u
static uint32_t load4(const uint8_t *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static unsigned hash4(const uint8_t *p){return (load4(p)*2654435761u)>>16;}
static int emitlen(uint8_t *o,size_t cap,size_t *at,size_t n){
 while(n>=255){if(*at>=cap)return -1;o[(*at)++]=255;n-=255;}
 if(*at>=cap)return -1;
 o[(*at)++]=(uint8_t)n;return 0;
}
static size_t lz4_encode(const uint8_t *in,size_t n,uint8_t *out,size_t cap,uint32_t *table){
 size_t pos=0,anchor=0,at=0,i;
 for(i=0;i<TN_HASH_SLOTS;i++)table[i]=0;
 while(n>=12&&pos<=n-12){
  unsigned h=hash4(in+pos);uint32_t old=table[h];table[h]=(uint32_t)pos+1;
  if(!old){pos++;continue;}
  size_t ref=(size_t)old-1;
  if(ref>=pos||pos-ref>65535||load4(in+ref)!=load4(in+pos)){pos++;continue;}
  size_t match=4,lit=pos-anchor,token,dist=pos-ref;
  while(pos+match<n-5&&in[ref+match]==in[pos+match])match++;
  if(at>=cap)return 0;
  token=at++;out[token]=(uint8_t)((lit<15?lit:15)<<4)| (uint8_t)(match-4<15?match-4:15);
  if(lit>=15&&emitlen(out,cap,&at,lit-15))return 0;
  if(lit>cap-at||cap-at-lit<2)return 0;
  copy(out+at,in+anchor,lit);at+=lit;out[at++]=(uint8_t)dist;out[at++]=(uint8_t)(dist>>8);
  if(match-4>=15&&emitlen(out,cap,&at,match-4-15))return 0;
  pos+=match;anchor=pos;
  if(pos>=2&&pos-2+4<=n)table[hash4(in+pos-2)]=(uint32_t)(pos-2)+1;
 }
 {size_t lit=n-anchor;if(at>=cap)return 0;out[at++]=(uint8_t)((lit<15?lit:15)<<4);
  if(lit>=15&&emitlen(out,cap,&at,lit-15))return 0;
  if(lit>cap-at)return 0;
  copy(out+at,in+anchor,lit);at+=lit;}
 return at;
}
size_t tn_encode_scratch(size_t n){return n<=TN_MAX_CHUNK?n+TN_HASH_SLOTS*sizeof(uint32_t):0;}
int tn_encode_exact(const uint8_t *in,size_t n,unsigned sector,uint8_t *out,size_t cap,void *scratch,size_t sb,unsigned *codec,size_t *stored){
 size_t q;uint8_t *tmp=scratch;uint32_t *hash;
 if(!in||!out||!tmp||!codec||!stored||!n||n>TN_MAX_CHUNK||cap<n||(sector!=512&&sector!=4096)||n%sector||sb<tn_encode_scratch(n)||(uintptr_t)tmp%4)return -1;
 if(iszero(in,n)){*codec=TN_ZERO;*stored=0;return 0;}
 *codec=TN_RAW;*stored=n;
 /* Write candidates into the final buffer only when they win. An
  * incompressible chunk now incurs one RAW copy, not one upfront copy
  * followed by another. */
 q=sparse_encode(in,n,sector,out,n);
 if(q&&q<*stored){*codec=TN_SPARSE;*stored=q;}
 hash=(uint32_t*)(tmp+n);
 q=lz4_encode(in,n,tmp,*stored,hash);
 if(q&&q<*stored){copy(out,tmp,q);*codec=TN_LZ4;*stored=q;}
 if(*codec==TN_RAW)copy(out,in,n);
 return 0;
}
int tn_job_begin(tn_job *j,const tn_manifest *m,const uint8_t image[32],uint64_t session,uint64_t target,uint64_t size,unsigned sector,int authorized,uint8_t *bits,size_t cap){
 size_t needed;if(!j||!m||!image||!session||!target||!authorized||size!=m->bytes||sector!=m->sector||!m->count||m->count>64u*1024*1024/TN_MANIFEST_ENTRY||!bits)return -1;
 needed=(size_t)((m->count+7)/8);if(cap<needed)return -1;
 j->session=session;j->target=target;j->chunks=m->count;j->completed=0;j->bytes=size;copy(j->image,image,32);copy(j->source,m->source,32);j->bitmap=bits;j->bitmap_bytes=needed;zero(bits,needed);j->state=TN_AUTHORIZED;return 0;
}
int tn_job_written(tn_job *j,uint64_t cid,int ok,int valid){
 uint8_t mask;if(!j||(j->state!=TN_AUTHORIZED&&j->state!=TN_RECEIVING)||cid>=j->chunks||!ok||!valid)return -1;
 mask=(uint8_t)(1u<<(cid&7));if(j->bitmap[cid/8]&mask)return 0;
 j->bitmap[cid/8]|=mask;j->completed++;j->state=TN_RECEIVING;return 1;
}
int tn_job_flush(tn_job *j,int ok){if(!j||j->state!=TN_RECEIVING||j->completed!=j->chunks||!ok)return -1;j->state=TN_FLUSHED;return 0;}
int tn_job_verify(tn_job *j,const uint8_t hash[32]){if(!j||j->state!=TN_FLUSHED||!hash||!tn_equal(hash,j->source,32))return -1;j->state=TN_VERIFIED;return 0;}
int tn_job_stage_identity(tn_job *j,int ok){if(!j||j->state!=TN_VERIFIED||!ok)return -1;j->state=TN_IDENTITY_STAGED;return 0;}
int tn_job_commit(tn_job *j,uint64_t session,uint64_t target,const uint8_t image[32],int ack){if(!j||!image||!ack||session!=j->session||target!=j->target||!tn_equal(image,j->image,32))return -1;if(j->state==TN_COMMITTED)return 0;if(j->state!=TN_IDENTITY_STAGED)return -1;j->state=TN_COMMITTED;return 0;}
static uint64_t min64(uint64_t a,uint64_t b){return a<b?a:b;}
static uint64_t max64(uint64_t a,uint64_t b){return a>b?a:b;}
int tn_governor_init(tn_governor *g,uint64_t start,uint64_t min_rate,uint64_t max_rate){
 if(!g||!min_rate||min_rate>start||start>max_rate||max_rate>100000000000ull)return -1;
 g->rate=g->stable=start;g->min_rate=min_rate;g->max_rate=max_rate;g->baseline=0;g->probing=g->quiet=0;return 0;
}
int tn_governor_step(tn_governor *g,const tn_observation *o,tn_budget *b){
 uint64_t cap,good;unsigned repair,overload;
 if(!g||!o||!b||!o->interval_us||o->interval_us>10000000ull||o->committed>1000000000000ull||!o->capacity||o->pressure_pct>100||o->loss_permyriad>10000||o->repair_pct>100)return -1;
 cap=min64(o->capacity,g->max_rate);good=o->committed*1000000ull/o->interval_us;
 if(cap<g->min_rate)g->min_rate=cap; /* hardware floor is not a forced send rate */
 overload=o->pressure_pct>=85||o->service_us>=2000||o->loss_permyriad>=1000||o->repair_pct>=45;
 if(overload){g->rate=max64(g->min_rate,min64(cap,g->rate*3/4));g->stable=g->rate;g->baseline=0;g->probing=g->quiet=0;}
 else if(g->probing){
  if(good<g->baseline*95/100){g->rate=min64(cap,g->stable);g->quiet=0;}
  else {g->stable=g->rate;g->baseline=good;g->quiet=2;}
  g->probing=0;
 }else if(o->pressure_pct<=50&&o->loss_permyriad<=200&&o->repair_pct<25){
  if(++g->quiet>=2){g->baseline=good;g->stable=g->rate;g->rate=min64(cap,g->rate+max64(1,g->rate/8));g->probing=1;g->quiet=0;}
 }else g->quiet=0;
 g->rate=min64(g->rate,cap);
 repair=o->repair_pct+5;if(repair<10)repair=10;if(repair>40)repair=40;
 b->total=g->rate;b->repair=g->rate*repair/100;b->data=g->rate-b->repair;return 0;
}
