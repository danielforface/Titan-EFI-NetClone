/* NEXT TITANIX1 codec and streaming bridge. Derived from the qualified
 * NEXT core (PR #8, 7ee1c428); this uses the mature application's SHA-256.
 * The adapter exposes an ordinary NCLSPRS1 stream without a temporary file.
 * No firmware APIs, heap ownership or destructive I/O in this header. */
#ifndef NETCLONE_INDEXED_IMAGE_H
#define NETCLONE_INDEXED_IMAGE_H
#include "NetCloneImageManifest.h"
#define NC_IX_CHUNK (4u*1024u*1024u)
#define NC_IX_ENTRY 96u
#define NC_IX_INDEX_MAX (64u*1024u*1024u)
#define NC_IX_RAW 0u
#define NC_IX_ZERO 1u
#define NC_IX_SPARSE 2u
#define NC_IX_LZ4 3u
typedef struct {UINT64 bytes,chunk,count;UINT32 sector;UINT8 source[32],uuid[16];const UINT8 *index;} NC_IX_MANIFEST;
typedef struct {UINT64 id,offset;UINT32 part,codec,expanded,stored;UINT8 digest[32],payload_digest[32];} NC_IX_OBJECT;
static inline void NcIxCopy(void *d,const void *s,UINTN n){
 UINT8 *a=(UINT8 *)d;const UINT8 *b=(const UINT8 *)s;while(n--)*a++=*b++;
}
static inline void NcIxZero(void *p,UINTN n){UINT8 *d=(UINT8 *)p;while(n--)*d++=0;}
static inline int NcIxEqual(const void *a,const void *b,UINTN n){
 const UINT8 *x=(const UINT8 *)a,*y=(const UINT8 *)b;UINT8 v=0;while(n--)v|=*x++^*y++;return v==0;
}
static inline UINT64 NcIxBe(const UINT8 *p,unsigned n){UINT64 v=0;while(n--)v=(v<<8)|*p++;return v;}
static inline void NcIxLePut(UINT8 *p,UINT64 v,unsigned n){while(n--){*p++=(UINT8)v;v>>=8;}}
static inline void NcIxSha(const void *p,UINTN n,UINT8 h[32]){
 NC_SHA256_CONTEXT c;NcSha256Init(&c);NcSha256Update(&c,p,n);NcSha256Final(&c,h);
}
/* Sparse payload: count BE32 then ordered nonoverlapping offset,len BE32 + bytes.
 * No silent clipping. Output is only valid on successful return. */
static inline int NcIxSparse(const UINT8 *in,UINTN n,UINT8 *o,UINTN size){
 UINTN at=4,prev=0;UINT32 count,i;if(n<4)return -1;count=(UINT32)NcIxBe(in,4);if(count>(n-4)/8)return -1;NcIxZero(o,size);
 for(i=0;i<count;i++){UINTN off,len;if(n-at<8)return -1;off=(UINTN)NcIxBe(in+at,4);len=(UINTN)NcIxBe(in+at+4,4);at+=8;
  if(off<prev||off>size||!len||len>size-off||len>n-at)return -1;
  NcIxCopy(o+off,in+at,len);at+=len;prev=off+len;
 }return at==n?0:-1;
}
static inline int NcIxExtend(const UINT8 *in,UINTN n,UINTN *ip,UINTN *v,UINTN bound){unsigned x;do{if(*ip>=n)return -1;x=in[(*ip)++];if(*v>bound||x>bound-*v)return -1;*v+=x;}while(x==255);return 0;}
/* Bounded independent LZ4 block decoder, no dictionary or frame state. */
static inline int NcIxLz4(const UINT8 *in,UINTN n,UINT8 *o,UINTN size){
 UINTN ip=0,op=0;while(ip<n){unsigned t=in[ip++];UINTN lit=t>>4,match=t&15,off,i;
  if(lit==15&&NcIxExtend(in,n,&ip,&lit,size))return -1;
  if(lit>n-ip||lit>size-op)return -1;
  NcIxCopy(o+op,in+ip,lit);ip+=lit;op+=lit;
  if(ip==n)return op==size?0:-1;
  if(n-ip<2)return -1;
  off=in[ip]|((UINTN)in[ip+1]<<8);ip+=2;
  if(!off||off>op)return -1;
  if(match==15&&NcIxExtend(in,n,&ip,&match,size))return -1;
  if(size-op<4||match>size-op-4)return -1;
  match+=4;for(i=0;i<match;i++)o[op+i]=o[op+i-off];op+=match;
 }return -1;
}
static inline int NcIxDecode(unsigned c,const UINT8 *in,UINTN n,UINT8 *o,UINTN size){
 if(!o||!size||size>NC_IX_CHUNK||(!in&&n)||n>NC_IX_CHUNK)return -1;
 if(c==NC_IX_ZERO){if(n)return -1;NcIxZero(o,size);return 0;}
 if(c==NC_IX_RAW){if(n!=size)return -1;if(o!=in)NcIxCopy(o,in,n);return 0;}
 if(c==NC_IX_SPARSE)return NcIxSparse(in,n,o,size);
 if(c==NC_IX_LZ4)return NcIxLz4(in,n,o,size);
 return -1;
}
static inline int NcIxManifestAt(const NC_IX_MANIFEST *m,UINT64 id,NC_IX_OBJECT *o){
 const UINT8 *p;if(!m||!o||id>=m->count||!m->index)return -1;
 p=m->index+(UINTN)id*NC_IX_ENTRY;
 o->id=NcIxBe(p,8);o->part=(UINT32)NcIxBe(p+8,4);o->codec=(UINT32)NcIxBe(p+12,4);
 o->offset=NcIxBe(p+16,8);o->expanded=(UINT32)NcIxBe(p+24,4);o->stored=(UINT32)NcIxBe(p+28,4);
 NcIxCopy(o->digest,p+32,32);NcIxCopy(o->payload_digest,p+64,32);return 0;
}
static inline int NcIxManifestOpen(NC_IX_MANIFEST *m,const UINT8 *b,UINTN size){
 UINT64 i,count,end=0,expected;UINT32 part=0;UINT8 digest[32];NC_IX_OBJECT o;
 if(!m||!b||size<128||size>64u*1024*1024+128||!NcIxEqual(b,"TITANIX1",8)||NcIxBe(b+8,4)!=1||!NcIxEqual(b+size-8,"TICMIT01",8))return -1;
 NcIxSha(b,size-40,digest);if(!NcIxEqual(digest,b+size-40,32))return -1;
 m->sector=(UINT32)NcIxBe(b+12,4);m->bytes=NcIxBe(b+16,8);m->chunk=NcIxBe(b+24,8);count=NcIxBe(b+80,8);
 if((m->sector!=512&&m->sector!=4096)||!m->bytes||m->bytes>NC_SHA256_MAX_INPUT_BYTES||m->bytes%m->sector||m->chunk<m->sector||m->chunk>NC_IX_CHUNK||m->chunk%m->sector)return -1;
 if(count!=(m->bytes-1)/m->chunk+1||count!=(size-128)/NC_IX_ENTRY||(size-128)%NC_IX_ENTRY)return -1;
 NcIxCopy(m->source,b+32,32);NcIxCopy(m->uuid,b+64,16);m->count=count;m->index=b+88;
 for(i=0;i<count;i++){
  if(NcIxManifestAt(m,i,&o))return -1;
  expected=m->bytes-i*m->chunk;if(expected>m->chunk)expected=m->chunk;
  if(o.id!=i||o.expanded!=expected||o.codec>NC_IX_LZ4||o.stored>o.expanded||(o.codec==NC_IX_ZERO)!=(o.stored==0)||(o.codec==NC_IX_RAW&&o.stored!=o.expanded))return -1;
  if(o.part==part){if(o.offset!=end)return -1;}
  else {if(part==0xffffffffu||o.part!=part+1||o.offset||!o.stored||!end)return -1;part=o.part;end=0;}
  if(o.offset>0xfff00000ull||o.stored>0xfff00000ull-o.offset)return -1;
  end=o.offset+o.stored;
 }
 return 0;
}
static inline int NcIxObjectDecode(const NC_IX_OBJECT *o,const UINT8 *p,UINTN n,UINT8 *out,UINTN cap){
 UINT8 h[32];if(!o||n!=o->stored||cap<o->expanded||(!p&&n))return -1;
 NcIxSha(p,n,h);if(!NcIxEqual(h,o->payload_digest,32))return -1;
 /* For RAW, both digests cover exactly the same byte string. Validate
  * both before exposing output; avoid a second full memory/hash pass. */
 if(o->codec==NC_IX_RAW){
  if(!NcIxEqual(h,o->digest,32))return -1;
  return NcIxDecode(o->codec,p,n,out,o->expanded);
 }
 if(NcIxDecode(o->codec,p,n,out,o->expanded))return -1;
 NcIxSha(out,o->expanded,h);return NcIxEqual(h,o->digest,32)?0:-1;
}

/* Callback reads one stored extent, or fails. Buffers/index remain owned
 * by the caller. No record or EOF is exposed for a failed object. */
typedef int (*NC_IX_LOAD)(void *context,UINT32 part,UINT64 offset,UINT8 *out,UINTN bytes);
typedef struct {
 NC_IX_MANIFEST manifest;NC_IX_LOAD load;void *context;UINT8 *encoded,*raw;
 NC_SHA256_CONTEXT hash;UINT64 next;UINTN chunk_pos,chunk_size,run_left,pos;
 UINT8 header[24],record[8];unsigned stage,run_zero,zero_object,final_record,failed;
} NC_IX_STREAM;
static inline void NcIxStreamReset(NC_IX_STREAM *s){
 s->next=0;s->chunk_pos=s->chunk_size=s->run_left=s->pos=0;
 s->stage=s->run_zero=s->zero_object=s->final_record=s->failed=0;
 NcSha256Init(&s->hash);
}
static inline int NcIxStreamInit(NC_IX_STREAM *s,const NC_IX_MANIFEST *m,
                                 NC_IX_LOAD load,void *context,UINT8 *encoded,UINT8 *raw,UINTN cap){
 if(!s||!m||!m->index||!load||!encoded||!raw||encoded==raw||cap<m->chunk)return -1;
 NcIxZero(s,sizeof(*s));s->manifest=*m;s->load=load;s->context=context;s->encoded=encoded;s->raw=raw;
 NcIxCopy(s->header,"NCLSPRS1",8);NcIxLePut(s->header+8,1,4);
 NcIxLePut(s->header+12,m->sector,4);NcIxLePut(s->header+16,m->bytes,8);NcIxStreamReset(s);return 0;
}
static inline int NcIxAllZero(const UINT8 *p,UINTN n){
 /* Word-sized scanning without alignment assumptions or aliasing. */
 UINT64 acc=0;while(n>=sizeof(acc)){UINT64 v;NcIxCopy(&v,p,sizeof(v));acc|=v;p+=sizeof(v);n-=sizeof(v);if(acc)return 0;}
 while(n--)if(*p++)return 0;
 return 1;
}
static inline int NcIxNextRun(NC_IX_STREAM *s){
 if(s->chunk_pos==s->chunk_size){
  if(s->next==s->manifest.count){
   UINT8 h[32];NcSha256Final(&s->hash,h);if(!NcIxEqual(h,s->manifest.source,32))return -1;
   NcIxLePut(s->record,2,4);NcIxLePut(s->record+4,0,4);
   s->final_record=1;s->pos=0;s->stage=2;return 0;
  }
  {NC_IX_OBJECT o;UINT8 *p;
   if(NcIxManifestAt(&s->manifest,s->next,&o))return -1;
   p=o.codec==NC_IX_RAW?s->raw:s->encoded;
   if(o.stored&&s->load(s->context,o.part,o.offset,p,o.stored))return -1;
   if(NcIxObjectDecode(&o,p,o.stored,s->raw,(UINTN)s->manifest.chunk))return -1;
   NcSha256Update(&s->hash,s->raw,o.expanded);
   s->zero_object=o.codec==NC_IX_ZERO;s->chunk_pos=0;s->chunk_size=o.expanded;s->next++;
  }
 }
 /* Reconstitute zero runs from expanded sparse or compressed objects.
  * This preserves the mature wire ZERO optimization for real zero bytes. */
 {UINTN off=s->chunk_pos,end=off,unit=4096u;
  if(s->zero_object){s->run_zero=1;end=s->chunk_size;}
  else{
   UINTN n=s->chunk_size-off;if(n>unit)n=unit;
   s->run_zero=(unsigned)NcIxAllZero(s->raw+off,n);end+=n;
   while(end<s->chunk_size){n=s->chunk_size-end;if(n>unit)n=unit;
    if((unsigned)NcIxAllZero(s->raw+end,n)!=s->run_zero)break;
    end+=n;
   }
  }
  s->run_left=end-off;NcIxLePut(s->record,s->run_zero?0:1,4);NcIxLePut(s->record+4,s->run_left,4);
  s->pos=0;s->stage=2;return 0;
 }
}
static inline int NcIxStreamRead(NC_IX_STREAM *s,UINTN *size,void *buffer){
 UINTN want,got=0;UINT8 *out=(UINT8 *)buffer;
 if(!s||!size)return -1;
 want=*size;*size=0;
 if(s->failed||(!out&&want))return -1;
 while(got<want&&s->stage!=4){
  UINTN n=want-got;
  if(s->stage==0){
   if(n>24-s->pos)n=24-s->pos;
   NcIxCopy(out+got,s->header+s->pos,n);s->pos+=n;got+=n;
   if(s->pos==24)s->stage=1;
  }else if(s->stage==1){
   if(NcIxNextRun(s)){s->failed=1;return -1;}
  }else if(s->stage==2){
   if(n>8-s->pos)n=8-s->pos;
   NcIxCopy(out+got,s->record+s->pos,n);s->pos+=n;got+=n;
   if(s->pos==8){
    if(s->final_record)s->stage=4;
    else if(s->run_zero){s->chunk_pos+=s->run_left;s->run_left=0;s->stage=1;}
    else s->stage=3;
   }
  }else if(s->stage==3){
   if(n>s->run_left)n=s->run_left;
   NcIxCopy(out+got,s->raw+s->chunk_pos,n);s->chunk_pos+=n;s->run_left-=n;got+=n;
   if(!s->run_left)s->stage=1;
  }else{s->failed=1;return -1;}
 }
 *size=got;return 0;
}
#endif
