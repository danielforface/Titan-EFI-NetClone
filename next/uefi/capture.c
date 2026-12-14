/* TITAN NEXT capture-only firmware. Source Block I/O write is never invoked.
 * Destination must be an independently identified filesystem on a distinct
 * physical Block I/O handle. All publication is fail-closed.
 */
#include "efi_abi.h"
#define CHUNK (4u*1024u*1024u)
#define PART_LIMIT (1024ull*1024ull*1024ull)
#define MAX_INDEX (64u*1024u*1024u)
#define MAX_DISKS 64
#define MAX_PATH 4096
static const guid G_BLOCK={0x964e5b21,0x6459,0x11d2,{0x8e,0x39,0x00,0xa0,0xc9,0x69,0x72,0x3b}};
static const guid G_FS={0x964e5b22,0x6459,0x11d2,{0x8e,0x39,0x00,0xa0,0xc9,0x69,0x72,0x3b}};
static const guid G_PATH={0x09576e91,0x6d3f,0x11d2,{0x8e,0x39,0x00,0xa0,0xc9,0x69,0x72,0x3b}};
static const guid G_FSI={0x09576e93,0x6d3f,0x11d2,{0x8e,0x39,0x00,0xa0,0xc9,0x69,0x72,0x3b}};
static const guid G_PCI={0x4cf5b200,0x68b8,0x4ca5,{0x9e,0xec,0xb2,0x3e,0x3f,0x50,0x02,0x9a}};
typedef struct pci_io pci_io;
struct pci_io {void *poll_mem,*poll_io,*mem_read,*mem_write,*io_read,*io_write;
 status(EFIAPI *pci_read)(pci_io *,uint32_t,uint32_t,size_t,void *);void *pci_write;};
static const guid G_TEXT={0x8b843e20,0x8132,0x4852,{0x90,0xcc,0x55,0x1a,0x4e,0x4a,0x7f,0x1c}};
typedef struct {void *node;ch16 *(EFIAPI *convert)(const uint8_t *,uint8_t,uint8_t);} path_text;
static const guid G_FI={0x09576e92,0x6d3f,0x11d2,{0x8e,0x39,0x00,0xa0,0xc9,0x69,0x72,0x3b}};
static systab *ST;static bs *BS;
typedef struct {handle h;bio *b;const uint8_t *path;size_t path_len;uint64_t total;uint32_t id,sector,align;} disk;
typedef struct {handle h;fs *s;unsigned parent;uint64_t free,total;uint32_t block;unsigned readonly;ch16 label[64];} volume;
static disk disks[MAX_DISKS];static volume volumes[MAX_DISKS];static unsigned nd,nv;
static void cp(void *to,const void *from,size_t n){uint8_t *a=to;const uint8_t *b=from;while(n--)*a++=*b++;}
static void z(void *to,size_t n){uint8_t *a=to;while(n--)*a++=0;}
static void be(uint8_t *p,uint64_t v,unsigned n){while(n){p[--n]=(uint8_t)v;v>>=8;}}
static uint64_t getbe(const uint8_t *p,unsigned n){uint64_t v=0;while(n--)v=(v<<8)|*p++;return v;}
static uint64_t le(const uint8_t *p,unsigned n){uint64_t v=0;while(n)v=(v<<8)|p[--n];return v;}
static void print(const char *s){ch16 b[128];size_t n=0;while(*s){if(n==127){b[n]=0;ST->out->print(ST->out,b);n=0;}b[n++]=(uint8_t)*s++;}b[n]=0;ST->out->print(ST->out,b);}
static void num(uint64_t n){char b[24];unsigned i=23;b[i]=0;do{b[--i]=(char)('0'+n%10);n/=10;}while(n);print(b+i);}
static void hex(const uint8_t *p,size_t n){char b[3];static const char h[]="0123456789abcdef";b[2]=0;while(n--){b[0]=h[*p>>4];b[1]=h[*p++&15];print(b);}}
static void wide(const char *s,ch16 *p){while(*s)*p++=(uint8_t)*s++;*p=0;}
static status input(key *k){size_t i;status r;for(;;){r=BS->wait(1,&ST->in->wait,&i);if(r)return r;r=ST->in->read(ST->in,k);if(r!=NOT_READY)return r;}}
static status line(char *a,size_t cap){size_t n=0;key k;for(;;){char q[2];status r=input(&k);if(r)return r;if(k.scan==0x17)return ERR(21);if(k.unicode==13){a[n]=0;print("\r\n");return 0;}if(k.unicode==8){if(n){n--;print("\b \b");}continue;}if(k.unicode>=32&&k.unicode<=126&&n+1<cap){a[n++]=(char)k.unicode;q[0]=(char)k.unicode;q[1]=0;print(q);}}}
static int choice(const char *prompt,unsigned count){char a[12];unsigned n=0,i;print(prompt);if(line(a,sizeof(a))||!a[0])return -1;for(i=0;a[i];i++){if(a[i]<'0'||a[i]>'9'||n>1000)return -1;n=n*10+(unsigned)(a[i]-'0');}return n<count?(int)n:-1;}
static size_t pathlen(const uint8_t *p){size_t n=0;if(!p)return 0;while(n+4<=MAX_PATH){size_t l=p[n+2]|((size_t)p[n+3]<<8);if(l<4||l>MAX_PATH-n)return 0;if(p[n]==0x7f)return p[n+1]==0xff&&l==4&&n?n:0;n+=l;}return 0;}
static int prefix(const disk *d,const uint8_t *p,size_t n){return d->path_len<=n&&tn_equal(d->path,p,d->path_len);}
static int geometry(bio *b,uint64_t *total){media *m=b?b->m:0;if(!m||!m->present||m->logical||(m->block!=512&&m->block!=4096)||m->last>=UINT64_MAX/m->block)return 0;if(m->align>1&&(m->align>CHUNK||(m->align&(m->align-1))))return 0;*total=(m->last+1)*m->block;return *total>0;}
/* BDS may connect only the boot disk. Enumerate PCI mass-storage and USB
 * controllers, recursively connecting their storage drivers, not network devices. */
static void connect_storage(void){
 handle *h=0;size_t n=0;unsigned connected=0;
 if(BS->locate_handles(2,&G_PCI,0,&n,&h))return;
 for(size_t i=0;i<n;i++){pci_io *p=0;uint8_t c[3];
  if(BS->protocol(h[i],&G_PCI,(void **)&p)||p->pci_read(p,0,9,3,c))continue;
  if(c[2]==1||(c[2]==0x0c&&c[1]==3)){(void)BS->connect(h[i],0,0,1);connected++;}
 }
 BS->free(h);print("STORAGE_CONTROLLERS_CONNECTED=");num(connected);print("\r\n");
}
static status scan(void){handle *h=0;size_t n=0,i;status s=BS->locate_handles(2,&G_BLOCK,0,&n,&h);if(s)return s;
 for(i=0;i<n;i++){bio *b=0;const uint8_t *p=0;uint64_t bytes;size_t pl;if(BS->protocol(h[i],&G_BLOCK,(void **)&b)||!geometry(b,&bytes)||BS->protocol(h[i],&G_PATH,(void **)&p)||!(pl=pathlen(p)))continue;
  if(nd>=MAX_DISKS){BS->free(h);return ERR(9);}disks[nd++]=(disk){h[i],b,p,pl,bytes,b->m->id,b->m->block,b->m->align};
 }BS->free(h);h=0;n=0;s=BS->locate_handles(2,&G_FS,0,&n,&h);if(s)return s;
 for(i=0;i<n;i++){fs *f=0;const uint8_t *p=0;size_t pl,j,match=0,owner=0;file *root=0;uint8_t info[512];size_t sz=sizeof(info);
  if(BS->protocol(h[i],&G_FS,(void **)&f)||BS->protocol(h[i],&G_PATH,(void **)&p)||!(pl=pathlen(p)))continue;
  for(j=0;j<nd;j++)if(prefix(&disks[j],p,pl)){match++;owner=j;}
  if(match!=1||f->volume(f,&root))continue;
  s=root->getinfo(root,&G_FSI,&sz,info);root->close(root);if(s||sz<38||le(info+24,8)>le(info+16,8))continue;
  if(nv>=MAX_DISKS){BS->free(h);return ERR(9);}volumes[nv].h=h[i];volumes[nv].s=f;volumes[nv].parent=(unsigned)owner;volumes[nv].free=le(info+24,8);volumes[nv].total=le(info+16,8);volumes[nv].block=(uint32_t)le(info+32,4);volumes[nv].readonly=info[8]||disks[owner].b->m->readonly;
  for(j=0;j<63&&36+2*j+1<sz;j++){volumes[nv].label[j]=(ch16)le(info+36+2*j,2);if(!volumes[nv].label[j])break;}nv++;
 }BS->free(h);return nd&&nv?0:ERR(14);
}
static status readblock(disk *d,uint64_t offset,size_t len,void *buf){
 uint64_t now;unsigned attempt;status s=ERR(7);
 if(!len||offset%d->sector||len%d->sector||offset>d->total||len>d->total-offset)return ERR(2);
 for(attempt=0;attempt<3;attempt++){if(!geometry(d->b,&now)||now!=d->total||d->b->m->id!=d->id||d->b->m->block!=d->sector)return ERR(13);
  s=d->b->read(d->b,d->id,offset/d->sector,len,buf);if(!s)return 0;if(s!=ERR(7)&&s!=ERR(18))break;}
 return s;
}
static status openf(file *dir,const char *name,uint64_t mode,uint64_t attr,file **f){ch16 w[80];wide(name,w);return dir->open(dir,f,w,mode,attr);}
static status fresh(file *dir,const char *name,uint64_t attr,file **f){file *old=0;status s=openf(dir,name,MODE_R,0,&old);if(!s){old->close(old);return ERR(15);}if(s!=NOT_FOUND)return s;return openf(dir,name,MODE_R|MODE_W|MODE_C,attr,f);}
static status exact_write(file *f,const void *data,size_t len){size_t n=len;status s=f->write(f,&n,data);return s?s:n==len?0:ERR(7);}
static status exact_read(file *f,void *data,size_t len){size_t n=len;status s=f->read(f,&n,data);return s?s:n==len?0:ERR(7);}
static status file_size(file *f,uint64_t *size){uint8_t info[512];size_t n=sizeof(info);status s=f->getinfo(f,&G_FI,&n,info);if(s)return s;if(n<82)return ERR(7);*size=le(info+8,8);return 0;}
static status save_new(file *dir,const char *name,const void *data,size_t len){file *f=0;status s=fresh(dir,name,0,&f),c;if(s)return s;s=exact_write(f,data,len);if(!s)s=f->flush(f);c=f->close(f);return s?s:c;}
static void partname(char *name,uint32_t part){unsigned i;cp(name,"part-00000000.bin",18);name[17]=0;for(i=0;i<8;i++){name[12-i]=(char)('0'+part%10);part/=10;}}
static status publish(file *dir,const uint8_t *manifest,size_t size,uint8_t *scratch){
 file *f=0,*exists=0;status s=fresh(dir,"manifest.pending",0,&f),c;uint8_t info[512];size_t n=sizeof(info);ch16 name[20];uint64_t got;
 if(s)return s;
 s=exact_write(f,manifest,size);if(!s)s=f->flush(f);
 if(!s)s=file_size(f,&got);
 if(!s&&got!=size)s=ERR(7);
 if(!s)s=f->setpos(f,0);
 for(size_t off=0;!s&&off<size;){size_t k=size-off;if(k>CHUNK)k=CHUNK;s=exact_read(f,scratch,k);if(!s&&!tn_equal(scratch,manifest+off,k))s=ERR(7);off+=k;}
 if(!s){s=openf(dir,"manifest.tix",MODE_R,0,&exists);if(!s){exists->close(exists);s=ERR(15);}else if(s==NOT_FOUND)s=0;}
 if(!s)s=f->getinfo(f,&G_FI,&n,info);
 if(!s){wide("manifest.tix",name);n=80+26; /* EFI_FILE_INFO fields are little endian */
  z(info,8);info[0]=(uint8_t)n;info[1]=(uint8_t)(n>>8);cp(info+80,name,26);s=f->setinfo(f,&G_FI,n,info);}
 if(!s)s=f->flush(f);
 c=f->close(f);f=0;if(!s)s=c;
 if(!s)s=dir->flush(dir);
 if(!s)s=openf(dir,"manifest.tix",MODE_R,0,&f);
 if(!s){s=file_size(f,&got);if(!s&&got!=size)s=ERR(7);
  for(size_t off=0;!s&&off<size;){size_t k=size-off;if(k>CHUNK)k=CHUNK;s=exact_read(f,scratch,k);if(!s&&!tn_equal(scratch,manifest+off,k))s=ERR(7);off+=k;}
  c=f->close(f);if(!s)s=c;
 }
 if(!s){uint8_t digest[32];tn_sha256(manifest,size,digest);print("MANIFEST_SHA256=");hex(digest,32);print("\r\n");}
 return s;
}
static status resize_file(file *f,uint64_t size){
 uint8_t info[512];size_t n=sizeof(info);status s=f->getinfo(f,&G_FI,&n,info);if(s)return s;if(n<82)return ERR(7);
 for(unsigned i=0;i<8;i++)info[8+i]=(uint8_t)(size>>(8*i));
 s=f->setinfo(f,&G_FI,n,info);return s?s:f->flush(f);
}
static status absent(file *dir,const char *name){
 file *f=0;status s=openf(dir,name,MODE_R,0,&f);if(!s){f->close(f);return ERR(15);}return s==NOT_FOUND?0:s;
}
static status delete_owned(file *dir,const char *name){
 file *f=0;status s=openf(dir,name,MODE_R|MODE_W,0,&f);if(s==NOT_FOUND)return 0;if(s)return s;return f->del(f);
}
static status load_part(file *dir,uint32_t part,uint64_t off,void *data,size_t len){
 char name[18];file *f=0;status s,c;partname(name,part);s=openf(dir,name,MODE_R,0,&f);if(s)return s;
 s=f->setpos(f,off);if(!s)s=exact_read(f,data,len);c=f->close(f);return s?s:c;
}
static status check_part(file *dir,uint32_t part,uint64_t expected,int trim){
 char name[18];file *f=0;uint64_t size;status s,c;partname(name,part);
 s=openf(dir,name,trim?MODE_R|MODE_W:MODE_R,0,&f);
 if(s==NOT_FOUND&&expected==0)return 0;
 if(s)return s;
 s=file_size(f,&size);if(!s&&size<expected)s=ERR(7);
 if(!s&&size>expected){if(trim&&expected)s=resize_file(f,expected);else if(!trim)s=ERR(7);}
 if(!s&&expected==0&&trim)return f->del(f);
 c=f->close(f);return s?s:c;
}
/* Validate directory entries; no hidden extra part can be committed. */
static status check_directory(file *dir,uint64_t expected_parts){
 uint8_t info[512];size_t n;uint64_t seen=0;status s=dir->setpos(dir,0);if(s)return s;
 for(;;){n=sizeof(info);s=dir->read(dir,&n,info);if(s)return s;if(!n)break;if(n<82)return ERR(7);
  if(n>=90&&le(info+80,2)=='p'&&le(info+82,2)=='a'&&le(info+84,2)=='r'&&le(info+86,2)=='t'&&le(info+88,2)=='-'){
   uint64_t id=0;if(n<116)return ERR(7);
   for(unsigned i=0;i<8;i++){uint64_t c=le(info+90+2*i,2);if(c<'0'||c>'9')return ERR(7);id=id*10+c-'0';}
   if(le(info+106,2)!='.'||le(info+108,2)!='b'||le(info+110,2)!='i'||le(info+112,2)!='n'||le(info+114,2)||id>=expected_parts)return ERR(7);
   seen++;
  }
 }
 return seen==expected_parts?0:ERR(7);
}
static status recover_capture(file *dir,file **journal,uint8_t *idx,uint64_t count,uint64_t total,uint32_t sector,
                              uint8_t *raw,uint8_t *out,tn_sha256_ctx *hash,uint64_t *start,uint32_t *part,uint64_t *partend,uint64_t *stored_total){
 uint8_t old[80],rec[128],h[32];file *f=0;status s,c;uint64_t bytes,newbytes;char pname[18];
 if((s=absent(dir,"manifest.tix")))return s;
 s=openf(dir,"capture.header",MODE_R,0,&f);if(s)return s;
 s=file_size(f,&bytes);if(!s&&bytes!=80)s=ERR(7);if(!s)s=exact_read(f,old,80);c=f->close(f);if(!s)s=c;if(s)return s;
 if(!tn_equal(old,idx,64))return ERR(7);
 cp(idx,old,80);
 s=openf(dir,"capture.journal",MODE_R|MODE_W,0,journal);if(s)return s;
 if((s=file_size(*journal,&bytes)))return s;
 if(bytes>count*128+127)return ERR(7);
 newbytes=bytes/128*128;if(newbytes!=bytes&&(s=resize_file(*journal,newbytes)))return s;
 if((s=(*journal)->setpos(*journal,0)))return s;
 for(uint64_t i=0;i<newbytes/128;i++){
  tn_object o;uint64_t len=total-i*CHUNK;uint8_t *e=idx+88+(size_t)i*96;if(len>CHUNK)len=CHUNK;
  if((s=exact_read(*journal,rec,128)))return s;
  tn_sha256(rec,96,h);
  if(!tn_equal(h,rec+96,32)||getbe(rec,8)!=i)return ERR(7);
  o.id=i;o.part=(uint32_t)getbe(rec+8,4);o.codec=(uint32_t)getbe(rec+12,4);o.offset=getbe(rec+16,8);
  o.expanded=(uint32_t)getbe(rec+24,4);o.stored=(uint32_t)getbe(rec+28,4);cp(o.digest,rec+32,32);cp(o.payload_digest,rec+64,32);
  if(o.expanded!=len||o.expanded%sector||o.codec>TN_LZ4||o.stored>o.expanded||(o.codec==TN_ZERO)!=(o.stored==0)||(o.codec==TN_RAW&&o.stored!=o.expanded))return ERR(7);
  if(o.part!=*part){if(o.part!=*part+1||o.offset||!o.stored||!*partend)return ERR(7);
   if((s=check_part(dir,*part,*partend,0)))return s;
   *part=o.part;*partend=0;
  }
  if(o.offset!=*partend||o.offset>PART_LIMIT||o.stored>PART_LIMIT-o.offset)return ERR(7);
  if(o.stored&&(s=load_part(dir,o.part,o.offset,out,o.stored)))return s;
  if(tn_object_decode(&o,out,o.stored,raw,CHUNK))return ERR(7);
  tn_sha256_update(hash,raw,o.expanded);cp(e,rec,96);*partend+=o.stored;*stored_total+=o.stored;*start=i+1;
 }
 /* Only the current unacknowledged tail or next part may be orphaned. */
 if((s=check_part(dir,*part,*partend,1)))return s;
 partname(pname,*part+1);if((s=delete_owned(dir,pname)))return s;
 if((s=delete_owned(dir,"manifest.pending")))return s;
 if((s=check_directory(dir,*stored_total?(uint64_t)*part+1:0)))return s;
 if((s=(*journal)->setpos(*journal,newbytes)))return s;
 print("RESUME_VERIFIED_CHUNKS=");num(*start);print("\r\n");return 0;
}
static int volume_bound(volume *v,int write){
 disk *d=&disks[v->parent];uint64_t total;fs *f=0;const uint8_t *path=0;size_t n,match=0;
 if(!geometry(d->b,&total)||total!=d->total||d->b->m->id!=d->id||(write&&(d->b->m->readonly||v->readonly)))return 0;
 if(BS->protocol(v->h,&G_FS,(void **)&f)||f!=v->s||BS->protocol(v->h,&G_PATH,(void **)&path)||!(n=pathlen(path))||!prefix(d,path,n))return 0;
 for(unsigned i=0;i<nd;i++)if(prefix(&disks[i],path,n))match++;
 return match==1;
}
static int destination_ok(volume *v){return volume_bound(v,1);}
/* Compute capacity from firmware free space, not source geometry.
 * For a constrained destination the first source-hash pass also counts
 * the exact encoder output. No directory or pending image is created on
 * refusal. A small reserve covers allocation rounding and FAT metadata. */
static status volume_space(file *root,uint64_t *free,uint64_t *cluster){
 uint8_t info[512];size_t n=sizeof(info);status s=root->getinfo(root,&G_FSI,&n,info);
 if(s)return s;
 if(n<38||info[8]||le(info+24,8)>le(info+16,8)||!le(info+32,4))return ERR(7);
 *free=le(info+24,8);*cluster=le(info+32,4);return 0;
}
static int capacity_fits(uint64_t bytes,uint64_t journal,uint64_t manifest,uint64_t parts,uint64_t cluster,uint64_t free){
 uint64_t reserve=2ull*1024ull*1024ull;
 if(!cluster||parts>UINT32_MAX||cluster>1024ull*1024ull||parts+4>UINT64_MAX/cluster)return 0;
 reserve+=(parts+4)*cluster;
 if(bytes>free||journal>free-bytes||manifest>free-bytes-journal)return 0;
 return reserve<=free-bytes-journal-manifest;
}
static status capture(disk *d,volume *v,const char *name,int resume){
 uint64_t count=(d->total-1)/CHUNK+1,partend=0,stored_total=0,nonce=0,start=0,free=0,cluster=0,planned=0,plan_end=0,plan_parts=0;uint32_t part=0,read_part=UINT32_MAX;uint64_t read_end=0;unsigned plan_needed,jcount=0;size_t msize,align=d->align>4096?d->align:4096;status s=0,c;
 void *base=0,*out0=0,*scratch0=0,*idx0=0;uint8_t *raw,*out,*scratch,*idx;uint8_t source[32],digest[32],journal_batch[8][128],uuid_seed[40];
 file *root=0,*dir=0,*journal=0,*pf=0;tn_sha256_ctx hash;char pname[18];tn_manifest parsed;
 if(count>MAX_INDEX/96u)return ERR(9);
 msize=128+(size_t)count*96;
 if(!destination_ok(v))return ERR(13);
 if((s=v->s->volume(v->s,&root)))goto done;
 if(!resume&&(s=absent(root,name)))goto done;
 if((s=volume_space(root,&free,&cluster)))goto done;
 if(!capacity_fits(0,resume?0:count*128,msize,0,cluster,free)){s=ERR(11);goto done;}
 plan_needed=resume||!capacity_fits(d->total,count*128,msize,(d->total+PART_LIMIT-1)/PART_LIMIT,cluster,free);
 if((s=BS->alloc(4,CHUNK+align,&base))||(s=BS->alloc(4,CHUNK,&out0))||(s=BS->alloc(4,tn_encode_scratch(CHUNK),&scratch0))||(s=BS->alloc(4,msize,&idx0)))goto done;
 raw=(uint8_t *)(((uintptr_t)base+align-1)&~(uintptr_t)(align-1));out=out0;scratch=scratch0;idx=idx0;z(idx,msize);
 print(plan_needed?"PREFLIGHT: source SHA256 + exact encoded capacity plan\r\n":"PREFLIGHT: reading complete source SHA256 (source never written)\r\n");
 tn_sha256_init(&hash);
 for(uint64_t off=0;off<d->total;){
  size_t len=d->total-off>CHUNK?CHUNK:(size_t)(d->total-off);
  if((s=readblock(d,off,len,raw)))goto done;
  tn_sha256_update(&hash,raw,len);
  if(plan_needed){
   unsigned codec;size_t stored;
   if(tn_encode_exact(raw,len,d->sector,out,CHUNK,scratch,tn_encode_scratch(CHUNK),&codec,&stored)){s=ERR(7);goto done;}
   if(stored){if(!plan_parts||plan_end+stored>PART_LIMIT){plan_parts++;plan_end=0;}plan_end+=stored;planned+=stored;}
  }
  off+=len;
  if(off%(1024ull*1024*1024)==0||off==d->total){print("PREFLIGHT_BYTES=");num(off);print(" PLANNED=");num(planned);print("\r\n");}
 }
 tn_sha256_final(&hash,source);
 if(plan_needed){
  print("CAPTURE_SIZE_PLAN payload=");num(planned);print(" parts=");num(plan_parts);print(" free=");num(free);print("\r\n");
  if(!resume){
   if((s=volume_space(root,&free,&cluster)))goto done;
   if(!capacity_fits(planned,count*128,msize,plan_parts,cluster,free)){
    print("CAPTURE_CAPACITY_REFUSED_BEFORE_WRITE\r\n");s=ERR(11);goto done;
   }
  }
 }
 if((s=BS->monotonic(&nonce)))goto done;
 cp(uuid_seed,source,32);be(uuid_seed+32,nonce,8);tn_sha256(uuid_seed,sizeof(uuid_seed),digest);
 cp(idx,"TITANIX1",8);be(idx+8,1,4);be(idx+12,d->sector,4);be(idx+16,d->total,8);be(idx+24,CHUNK,8);cp(idx+32,source,32);cp(idx+64,digest,16);be(idx+80,count,8);
 if(!destination_ok(v)){s=ERR(13);goto done;}
 tn_sha256_init(&hash);
 if(resume){
  if((s=openf(root,name,MODE_R|MODE_W,0,&dir)))goto done;
  if((s=recover_capture(dir,&journal,idx,count,d->total,d->sector,raw,out,&hash,&start,&part,&partend,&stored_total)))goto done;
  if((s=volume_space(root,&free,&cluster)))goto done;
  if(planned<stored_total||!capacity_fits(planned-stored_total,(count-start)*128,msize,plan_parts,cluster,free)){
   print("CAPTURE_RESUME_CAPACITY_REFUSED\r\n");s=ERR(11);goto done;
  }
  if(partend){partname(pname,part);if((s=openf(dir,pname,MODE_R|MODE_W,0,&pf))||(s=pf->setpos(pf,partend)))goto done;}
 }else{
  if((s=fresh(root,name,ATTR_DIR,&dir)))goto done;
  if((s=save_new(dir,"capture.header",idx,80))||(s=fresh(dir,"capture.journal",0,&journal)))goto done;
 }
 for(uint64_t i=start;i<count;i++){
  uint64_t off=i*CHUNK;size_t len=d->total-off>CHUNK?CHUNK:(size_t)(d->total-off),stored=0;unsigned codec;uint8_t *e=idx+88+(size_t)i*96;
  if((s=readblock(d,off,len,raw)))goto done;
  tn_sha256_update(&hash,raw,len);
  if(tn_encode_exact(raw,len,d->sector,out,CHUNK,scratch,tn_encode_scratch(CHUNK),&codec,&stored)){s=ERR(7);goto done;}
  if(stored&&partend+stored>PART_LIMIT){if(pf){s=pf->flush(pf);if(s)goto done;s=pf->close(pf);pf=0;if(s)goto done;}if((s=check_part(dir,part,partend,0)))goto done;part++;partend=0;}
  if(stored){if(!pf){partname(pname,part);if((s=fresh(dir,pname,0,&pf)))goto done;}
   if((s=exact_write(pf,codec==TN_RAW?raw:out,stored)))goto done;}
  be(e,i,8);be(e+8,part,4);be(e+12,codec,4);be(e+16,partend,8);be(e+24,len,4);be(e+28,stored,4);
  tn_sha256(raw,len,e+32);
  if(codec==TN_RAW)cp(e+64,e+32,32);else tn_sha256(out,stored,e+64);
  cp(journal_batch[jcount],e,96);tn_sha256(e,96,journal_batch[jcount]+96);jcount++;
  partend+=stored;stored_total+=stored;
  /* Durable group commit: all payload writes (including a rotated part)
   * are flushed BEFORE publishing any corresponding journal record.
   * A crash may redo up to eight chunks, never acknowledge unwritten data. */
  if(jcount==8u||i+1==count){
   if(pf&&(s=pf->flush(pf)))goto done;
   if((s=exact_write(journal,journal_batch,(size_t)jcount*128u))||(s=journal->flush(journal)))goto done;
   jcount=0;
   print("CAPTURE_BYTES=");num(off+len);print(" STORED=");num(stored_total);print("\r\n");
  }
 }
 if(pf){s=pf->close(pf);pf=0;if(s)goto done;}
 if((s=check_part(dir,part,partend,0))||(s=check_directory(dir,stored_total?(uint64_t)part+1:0)))goto done;
 if(plan_needed&&stored_total!=planned){s=ERR(7);goto done;}
 s=journal->close(journal);journal=0;if(s)goto done;
 tn_sha256_final(&hash,digest);if(!tn_equal(digest,source,32)){s=ERR(7);goto done;}
 tn_sha256(idx,msize-40,idx+msize-40);cp(idx+msize-8,"TICMIT01",8);
 if(tn_manifest_open(&parsed,idx,msize)){s=ERR(7);goto done;}
 print("VERIFY: reopening payload parts and hashing expanded bytes\r\n");tn_sha256_init(&hash);
 for(uint64_t i=0;i<count;i++){tn_object o;if(tn_manifest_at(&parsed,i,&o)){s=ERR(7);goto done;}
  if(o.stored){
   if(!pf||read_part!=o.part){
    if(pf){c=pf->close(pf);pf=0;if(c){s=c;goto done;}}
    partname(pname,o.part);if((s=openf(dir,pname,MODE_R,0,&pf)))goto done;
    read_part=o.part;read_end=0;
   }
   if(read_end!=o.offset&&(s=pf->setpos(pf,o.offset)))goto done;
   if((s=exact_read(pf,out,o.stored)))goto done;
   read_end=o.offset+o.stored;
  }
  if(tn_object_decode(&o,out,o.stored,raw,CHUNK)){s=ERR(7);goto done;}tn_sha256_update(&hash,raw,o.expanded);
 }
 if(pf){c=pf->close(pf);pf=0;if(c){s=c;goto done;}}
 tn_sha256_final(&hash,digest);if(!tn_equal(source,digest,32)){s=ERR(7);goto done;}
 if((s=publish(dir,idx,msize,raw)))goto done;
 print("CAPTURE_COMMITTED SOURCE_SHA256=");hex(source,32);print(" LOGICAL=");num(d->total);print(" STORED=");num(stored_total);print("\r\n");
done:
 if(pf)pf->close(pf);
 if(journal)journal->close(journal);
 if(dir)dir->close(dir);
 if(root)root->close(root);
 if(idx0)BS->free(idx0);
 if(scratch0)BS->free(scratch0);
 if(out0)BS->free(out0);
 if(base)BS->free(base);
 return s;
}
status EFIAPI efi_main(handle image,systab *st){
 int src,dst,resume;char name[33],confirm[16];status s;(void)image;
 if(!st||!st->boot||!st->out||!st->in)return ERR(2);
 ST=st;BS=st->boot;BS->watchdog(0,0,0,0);nd=nv=0;
 print("\r\nTITAN NEXT / CAPTURE ONLY / EXACT\r\nNo source or destination Block I/O writes. Only files on selected separate FAT volume.\r\n");
 connect_storage();
 if((s=scan())){print("NO SAFE DISK/VOLUME PAIR\r\n");return s;}
 path_text *pt=0;(void)BS->locate_protocol(&G_TEXT,0,(void **)&pt);
 for(unsigned i=0;i<nd;i++){uint8_t h[32];tn_sha256(disks[i].path,disks[i].path_len,h);print("DISK [");num(i);print("] BYTES=");num(disks[i].total);print(" SECTOR=");num(disks[i].sector);print(" PATH_ID=");hex(h,8);print(" REMOVABLE=");num(disks[i].b->m->removable);print(" READONLY=");num(disks[i].b->m->readonly);print("\r\n");if(pt&&pt->convert){ch16 *txt=pt->convert(disks[i].path,0,0);if(txt){print("  DEVICE_PATH=");ST->out->print(ST->out,txt);print("\r\n");BS->free(txt);}}}
 src=choice("SOURCE INDEX (Enter, Esc cancels): ",nd);if(src<0)return ERR(21);
 for(unsigned i=0;i<nv;i++){print("VOLUME [");num(i);print("] PARENT=");num(volumes[i].parent);print(" FREE=");num(volumes[i].free);print(" LABEL=");ST->out->print(ST->out,volumes[i].label);print("\r\n");}
 dst=choice("DESTINATION INDEX (Enter, Esc cancels): ",nv);if(dst<0)return ERR(21);
 if(volumes[dst].parent==(unsigned)src||prefix(&disks[src],disks[volumes[dst].parent].path,disks[volumes[dst].parent].path_len)||prefix(&disks[volumes[dst].parent],disks[src].path,disks[src].path_len)){print("REFUSED SAME PHYSICAL DISK\r\n");return ERR(15);}
 print("IMAGE NAME (letters/digits/_/-, 1-32 chars): ");if(line(name,sizeof(name))||!name[0])return ERR(21);
 for(unsigned i=0;name[i];i++)if(!((name[i]>='A'&&name[i]<='Z')||(name[i]>='a'&&name[i]<='z')||(name[i]>='0'&&name[i]<='9')||name[i]=='_'||name[i]=='-'))return ERR(2);
 resume=choice("MODE 0=NEW 1=RESUME (Enter): ",2);if(resume<0)return ERR(21);
 print("SOURCE=");num((unsigned)src);print(" DESTINATION=");num((unsigned)dst);print(" TYPE CAPTURE TO AUTHORIZE: ");
 if(line(confirm,sizeof(confirm))||!tn_equal(confirm,"CAPTURE",7)||confirm[7])return ERR(21);
 s=capture(&disks[src],&volumes[dst],name,resume);
 if(s){print("CAPTURE_FAILED status=");num(s);print(" (no success declared; do not use incomplete bundle)\r\n");}
 print("DONE - press Enter to return\r\n");{char temp[8];(void)line(temp,sizeof(temp));}
 return s;
}
