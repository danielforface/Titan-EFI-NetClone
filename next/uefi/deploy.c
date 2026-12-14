/* Experimental NEXT operator binary. Reuse the qualified capture path,
 * never the legacy network format. Restore is explicit and exact geometry.
 * This translation unit is separate from the capture-only field candidate. */
#define efi_main tn_capture_entry
#include "capture.c"
#undef efi_main

static const guid G_LOADED={0x5b1b31a1,0x9562,0x11d2,{0x8e,0x3f,0x00,0xa0,0xc9,0x69,0x72,0x3b}};
typedef struct {uint32_t revision,pad;handle parent;void *system;handle device;} loaded_prefix;
_Static_assert(offsetof(loaded_prefix,device)==24,"LoadedImage ABI");
static handle BootDevice;
static const uint8_t *BootPath;
static size_t BootPathLen;
static int name_ok(const char *s){
 size_t i=0;for(;s[i];i++)if(!((s[i]>='A'&&s[i]<='Z')||(s[i]>='a'&&s[i]<='z')||(s[i]>='0'&&s[i]<='9')||s[i]=='-'||s[i]=='_'))return 0;
 return i&&i<=32;
}
static int snapshot_boot(handle image){
 loaded_prefix *l=0;const uint8_t *p=0;
 if(BS->protocol(image,&G_LOADED,(void **)&l)||!l||!l->device)return 0;
 BootDevice=l->device;
 if(BS->protocol(BootDevice,&G_PATH,(void **)&p)||!(BootPathLen=pathlen(p)))return 0;
 BootPath=p;return 1;
}
static int protected_disk(const disk *d){
 size_t n;
 if(!BootPath||!BootPathLen||d->h==BootDevice)return 1;
 n=d->path_len<BootPathLen?d->path_len:BootPathLen;
 return tn_equal(d->path,BootPath,n);
}
static int same_disk(const disk *a,const disk *b){
 return a->h==b->h||prefix(a,b->path,b->path_len)||prefix(b,a->path,a->path_len);
}
static void disk_id(const disk *d,uint8_t hash[32]){tn_sha256(d->path,d->path_len,hash);}
static int media_still(const disk *d,const uint8_t expected[32]){
 uint64_t now;bio *b=0;const uint8_t *p=0;uint8_t h[32];size_t n;
 if(BS->protocol(d->h,&G_BLOCK,(void **)&b)||b!=d->b||
    !geometry(b,&now)||now!=d->total||b->m->id!=d->id||b->m->block!=d->sector||
    b->m->align!=d->align||b->m->readonly)return 0;
 if(BS->protocol(d->h,&G_PATH,(void **)&p)||!(n=pathlen(p)))return 0;
 tn_sha256(p,n,h);return tn_equal(h,expected,32)&&!protected_disk(d);
}
static void disk_row(unsigned i){
 const disk *d=&disks[i];uint8_t h[32];disk_id(d,h);
 print("DISK [");num(i);print("] BYTES=");num(d->total);print(" SECTOR=");num(d->sector);
 print(" ID=");hex(h,8);print(d->b->m->readonly?" RO":" RW");
 print(d->b->m->removable?" REMOVABLE":" FIXED");
 if(protected_disk(d))print(" BOOT/PROTECTED");
 print("\r\n");
}
static void disk_detail(unsigned i){
 path_text *pt=0;const disk *d=&disks[i];disk_row(i);
 print("MEDIA_ID=");num(d->id);print(" IO_ALIGN=");num(d->align);print("\r\n");
 if(!BS->locate_protocol(&G_TEXT,0,(void **)&pt)&&pt&&pt->convert){
  ch16 *p=pt->convert(d->path,0,0);if(p){print("PATH=");ST->out->print(ST->out,p);print("\r\n");BS->free(p);}
 }
 for(unsigned j=0;j<nv;j++)if(volumes[j].parent==i){
  print("VOLUME [");num(j);print("] LABEL=");ST->out->print(ST->out,volumes[j].label);
  print(" FREE=");num(volumes[j].free);print("\r\n");
 }
}
static int decimal(const char *s,unsigned cap){
 unsigned v=0;if(!*s)return -1;
 for(;*s;s++){if(*s<'0'||*s>'9'||v>1000u)return -1;v=v*10u+(unsigned)(*s-'0');}
 return v<cap?(int)v:-1;
}
static void volume_row(unsigned i){
 volume *v=&volumes[i];uint8_t h[32];disk_id(&disks[v->parent],h);
 print("VOLUME [");num(i);print("] PARENT=");num(v->parent);print(" FREE=");num(v->free);
 print(" LABEL=");ST->out->print(ST->out,v->label);print(" ID=");hex(h,8);print("\r\n");
}
/* Use bounded page rendering rather than firmware scrollback. Selection
 * is only of a visible global index; page movement never authorizes I/O. */
static int browser(int volumes_mode){
 unsigned count=volumes_mode?nv:nd,page=0;char in[24];
 if(!count)return -1;
 for(;;){
  unsigned first=page*4u,last=first+4u;
  if(last>count)last=count;
  ST->out->clear(ST->out);
  print(volumes_mode?"IMAGE VOLUMES\r\n":"PHYSICAL DISKS\r\n");
  for(unsigned i=first;i<last;i++){if(volumes_mode)volume_row(i);else disk_row(i);}
  print("PAGE ");num(page+1);print("/");num((count+3)/4);print("  N/P pages | D index details | X cancel\r\n");
  print(volumes_mode?"IMAGE VOLUME INDEX: ":"TARGET DISK INDEX: ");
  if(line(in,sizeof(in)))return -1;
  if(tn_equal(in,"X",2)||tn_equal(in,"x",2))return -1;
  if(tn_equal(in,"N",2)||tn_equal(in,"n",2)){if(last<count)page++;continue;}
  if(tn_equal(in,"P",2)||tn_equal(in,"p",2)){if(page)page--;continue;}
  if((in[0]=='D'||in[0]=='d')&&in[1]==' '){
   int d=decimal(in+2,count);if(d>=0){char back[4];ST->out->clear(ST->out);
    if(volumes_mode)volume_row((unsigned)d);
    disk_detail(volumes_mode?volumes[d].parent:(unsigned)d);
    print("Enter to return\r\n");(void)line(back,sizeof(back));}
   continue;
  }
  {int n=decimal(in,count);if(n>=0&&(unsigned)n>=first&&(unsigned)n<last)return n;}
 }
}
typedef struct {file *root,*dir,*part;uint8_t *manifest;size_t size;tn_manifest m;uint32_t partid;uint64_t read_end;} bundle;
static void bundle_close(bundle *b){
 if(b->part)b->part->close(b->part);
 if(b->dir)b->dir->close(b->dir);
 if(b->root)b->root->close(b->root);
 if(b->manifest)BS->free(b->manifest);
 z(b,sizeof(*b));
}
static status bundle_open(bundle *b,volume *v,const char *name){
 file *f=0;status s,c;uint64_t bytes;
 z(b,sizeof(*b));b->partid=UINT32_MAX;
 if(!destination_ok(v))return ERR(13);
 if((s=v->s->volume(v->s,&b->root))||(s=openf(b->root,name,MODE_R,0,&b->dir))||
    (s=openf(b->dir,"manifest.tix",MODE_R,0,&f)))goto done;
 s=file_size(f,&bytes);if(s)goto done;
 if(bytes<128||bytes>MAX_INDEX+128ull){s=ERR(7);goto done;}
 b->size=(size_t)bytes;
 if((s=BS->alloc(4,b->size,(void **)&b->manifest))||(s=exact_read(f,b->manifest,b->size)))goto done;
 if(tn_manifest_open(&b->m,b->manifest,b->size)){s=ERR(7);goto done;}
 /* Verify every part length, exact index coverage, no trailing part. */
 {uint32_t part=0;uint64_t end=0;for(uint64_t i=0;i<b->m.count;i++){
   tn_object o;if(tn_manifest_at(&b->m,i,&o)){s=ERR(7);goto done;}
   if(o.part!=part){if((s=check_part(b->dir,part,end,0)))goto done;part=o.part;end=0;}
   end=o.offset+o.stored;
  }
  if((s=check_part(b->dir,part,end,0))||(s=check_directory(b->dir,end?(uint64_t)part+1:0)))goto done;
 }
done:
 if(f){c=f->close(f);if(!s)s=c;}
 if(s)bundle_close(b);
 return s;
}
static status bundle_payload(bundle *b,const tn_object *o,uint8_t *payload){
 status s;char name[18];
 if(!o->stored)return 0;
 if(!b->part||b->partid!=o->part){
  if(b->part){s=b->part->close(b->part);b->part=0;if(s)return s;}
  partname(name,o->part);if((s=openf(b->dir,name,MODE_R,0,&b->part)))return s;
  b->partid=o->part;b->read_end=0;
 }
 if(b->read_end!=o->offset&&(s=b->part->setpos(b->part,o->offset)))return s;
 s=exact_read(b->part,payload,o->stored);if(!s)b->read_end=o->offset+o->stored;return s;
}
static int hex_digit(char c){
 if(c>='0'&&c<='9')return c-'0';
 if(c>='a'&&c<='f')return c-'a'+10;
 if(c>='A'&&c<='F')return c-'A'+10;
 return -1;
}
static int confirm_disk(disk *d,const tn_manifest *m,const disk *image_disk,uint8_t id[32]){
 char a[24];uint8_t entered[8];
 if(d->total!=m->bytes||d->sector!=m->sector||d->b->m->readonly||
    protected_disk(d)||(image_disk&&same_disk(d,image_disk)))return 0;
 disk_id(d,id);
 print("TARGET DISK ID=");hex(id,8);print(" BYTES=");num(d->total);
 print("\r\nDESTRUCTIVE: ALL TARGET DATA WILL BE LOST.\r\nTYPE 16-HEX TARGET ID: ");
 if(line(a,sizeof(a)))return 0;
 for(unsigned i=0;i<8;i++){int hi,lo;if(!a[2*i]||!a[2*i+1])return 0;hi=hex_digit(a[2*i]);lo=hex_digit(a[2*i+1]);if(hi<0||lo<0)return 0;entered[i]=(uint8_t)(hi*16+lo);}
 if(a[16]||!tn_equal(entered,id,8))return 0;
 print("TYPE ERASE TO AUTHORIZE: ");if(line(a,sizeof(a))||!tn_equal(a,"ERASE",6))return 0;
 return media_still(d,id);
}
static status write_checked(disk *d,const uint8_t id[32],uint64_t off,size_t n,const void *raw){
 status s=ERR(7);
 if(!n||n%d->sector||off%d->sector||off>d->total||n>d->total-off)return ERR(2);
 for(unsigned a=0;a<3;a++){
  if(!media_still(d,id))return ERR(13);
  s=d->b->write(d->b,d->id,off/d->sector,n,raw);
  if(!s)return 0;
  if(s!=ERR(7)&&s!=ERR(18))break;
 }
 return s;
}
static status full_readback(disk *d,const uint8_t id[32],const tn_manifest *m,uint8_t *raw){
 tn_sha256_ctx hash;uint8_t h[32];status s;
 tn_sha256_init(&hash);
 for(uint64_t off=0;off<m->bytes;){size_t len=m->bytes-off>CHUNK?CHUNK:(size_t)(m->bytes-off);
  if(!media_still(d,id))return ERR(13);
  if((s=readblock(d,off,len,raw)))return s;
  tn_sha256_update(&hash,raw,len);off+=len;
 }
 tn_sha256_final(&hash,h);return tn_equal(h,m->source,32)?0:ERR(7);
}
static status local_restore(void){
 bundle b;int vi,di,policy;char name[33];disk *d;status s=ERR(21);uint8_t id[32],digest[32];void *raw0=0,*payload0=0;uint8_t *raw,*payload;size_t align;
 tn_sha256_ctx hash;z(&b,sizeof(b));
 vi=browser(1);if(vi<0)return ERR(21);
 print("IMAGE DIRECTORY NAME: ");if(line(name,sizeof(name))||!name_ok(name))return ERR(2);
 if((s=bundle_open(&b,&volumes[vi],name)))goto done;
 print("MANIFEST_OK LOGICAL=");num(b.m.bytes);print(" SECTOR=");num(b.m.sector);print(" SOURCE_SHA256=");hex(b.m.source,32);print("\r\n");
 di=browser(0);if(di<0){s=ERR(21);goto done;}d=&disks[di];
 policy=choice("RESTORE POLICY 0=VERIFY (preflight + disk readback), 1=FAST (object hash + flush): ",2);
 if(policy<0){s=ERR(21);goto done;}
 if(!confirm_disk(d,&b.m,&disks[volumes[vi].parent],id)){print("REFUSED TARGET IDENTITY/GEOMETRY/PROTECTION\r\n");s=ERR(15);goto done;}
 align=d->align>4096?d->align:4096;
 if((s=BS->alloc(4,CHUNK+align,&raw0))||(s=BS->alloc(4,CHUNK,&payload0)))goto done;
 raw=(uint8_t *)(((uintptr_t)raw0+align-1)&~(uintptr_t)(align-1));payload=payload0;
 /* VERIFY reads and validates the entire image before the first target
  * write. FAST still authenticates each object against the manifest. */
 for(unsigned pass=policy?1u:0u;pass<2u;pass++){
  tn_sha256_init(&hash);
  print(pass?"RESTORE_WRITE_BEGIN\r\n":"RESTORE_PREFLIGHT_BEGIN\r\n");
  for(uint64_t i=0;i<b.m.count;i++){
   tn_object o;if(tn_manifest_at(&b.m,i,&o)){s=ERR(7);goto done;}
   if(!destination_ok(&volumes[vi])){s=ERR(13);goto done;}
   {uint8_t *encoded=o.codec==TN_RAW?raw:payload;
    if((s=bundle_payload(&b,&o,encoded)))goto done;
    if(tn_object_decode(&o,encoded,o.stored,raw,CHUNK)){s=ERR(7);goto done;}}
   tn_sha256_update(&hash,raw,o.expanded);
   if(pass&&(s=write_checked(d,id,i*b.m.chunk,o.expanded,raw)))goto done;
   if((i+1)%256u==0||i+1==b.m.count){print(pass?"RESTORE_BYTES=":"PREFLIGHT_BYTES=");num(i*b.m.chunk+o.expanded);print("\r\n");}
  }
  tn_sha256_final(&hash,digest);if(!tn_equal(digest,b.m.source,32)){s=ERR(7);goto done;}
 }
 if(!media_still(d,id)){s=ERR(13);goto done;}
 if((s=d->b->flush(d->b)))goto done;
 if(!policy&&(s=full_readback(d,id,&b.m,raw)))goto done;
 print(policy?"RESTORE_FLUSHED_FAST (no physical readback) SHA256=":"RESTORE_VERIFIED SHA256=");hex(b.m.source,32);print("\r\n");
done:
 if(payload0)BS->free(payload0);
 if(raw0)BS->free(raw0);
 bundle_close(&b);
 return s;
}
#include "udp_efi.h"
#include "object_net.h"
status EFIAPI efi_main(handle image,systab *st){
 int mode;status s;
 if(!st||!st->boot||!st->out||!st->in)return ERR(2);
 ST=st;BS=st->boot;BS->watchdog(0,0,0,0);
 print("\r\nTITAN NEXT / EXPERIMENTAL ENGINE\r\n0 CAPTURE | 1 LOCAL RESTORE | 2 LAN SERVER | 3 LAN CLIENT\r\n");
 mode=choice("OPERATION: ",4);
 if(mode==0)return tn_capture_entry(image,st);
 if(mode<1||mode>3)return ERR(21);
 if(!snapshot_boot(image)){print("REFUSED BOOT DEVICE ID UNKNOWN\r\n");return ERR(15);}
 nd=nv=0;connect_storage();if((s=scan()))return s;
 s=mode==1?local_restore():mode==2?lan_server():lan_client();
 if(s){print(mode==1?"RESTORE_FAILED status=":"LAN_FAILED status=");num(s);print(" (operation NOT complete)\r\n");}
 print("DONE - press Enter to return\r\n");{char tmp[4];(void)line(tmp,sizeof(tmp));}
 return s;
}
