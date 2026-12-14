/* Read-only root image catalogue. The selected volume is explicit.
 * INDEX OK means manifest structure/part lengths, not full payload verification.
 * Pending, malformed and legacy entries cannot enter the restore path. */
#define CAT_MAX 256u
#define CAT_SCAN_MAX 8192u
enum {CAT_READY=1,CAT_PENDING,CAT_INVALID,CAT_LEGACY};
typedef struct {
 ch16 name[256];char display[96];uint8_t manifest_hash[32];
 uint64_t bytes,stored,chunks;uint32_t sector;unsigned kind;
} cat_item;
static cat_item catalog[CAT_MAX];
static unsigned cat_count;
static int cat_name(const uint8_t *info,size_t n,ch16 out[256]){
 size_t len=0;int ended=0;
 if(n<82||le(info,8)<82||le(info,8)>n)return 0;
 for(size_t off=80;off+1<n&&len<256;off+=2){
  ch16 c=(ch16)le(info+off,2);
  if(!c){ended=1;break;}
  if(c<32||c=='/'||c=='\\'||c==':')return 0;
  out[len++]=c;
 }
 if(!ended||!len||len>255)return 0;
 out[len]=0;
 if(out[0]=='.'&&(!out[1]||(out[1]=='.'&&!out[2])))return 0;
 return 1;
}
static unsigned cat_lower(unsigned x){return x>='A'&&x<='Z'?x+32:x;}
static int cat_suffix(const ch16 *s,const char *suffix){
 size_t n=0,m=0;while(s[n])n++;while(suffix[m])m++;if(n<m)return 0;
 for(size_t i=0;i<m;i++)if(cat_lower(s[n-m+i])!=(unsigned char)suffix[i])return 0;
 return 1;
}
static void cat_label(cat_item *e){
 size_t n=0;while(e->name[n]&&n+1<sizeof(e->display)){
  ch16 c=e->name[n];e->display[n]=(c>=32&&c<=126)?(char)c:'?';n++;
 }
 e->display[n]=0;
}
static int cat_probe(file *dir,const char *name){
 file *f=0;status s=openf(dir,name,MODE_R,0,&f);
 if(s)return s==NOT_FOUND?0:-1;
 return f->close(f)?-1:1;
}
static status catalog_scan(unsigned vi){
 volume *v=&volumes[vi];file *root=0;status s,c;unsigned scanned=0;
 cat_count=0;
 if(!volume_bound(v,0))return ERR(13);
 if((s=v->s->volume(v->s,&root)))return s;
 for(;;){
  uint8_t info[1024];size_t n=sizeof(info);ch16 name[256];cat_item item;file *f=0;
  s=root->read(root,&n,info);if(s||!n)break;
  if(++scanned>CAT_SCAN_MAX){s=ERR(9);break;}
  if(n>sizeof(info)||n<82){s=ERR(7);break;}
  if(!cat_name(info,n,name))continue;
  z(&item,sizeof(item));
  {size_t j=0;do{item.name[j]=name[j];}while(name[j++]);}
  if(le(info+72,8)&ATTR_DIR){
   int manifest,header,journal,pending;
   if(root->open(root,&f,name,MODE_R,0))continue;
   manifest=cat_probe(f,"manifest.tix");header=cat_probe(f,"capture.header");
   journal=cat_probe(f,"capture.journal");pending=cat_probe(f,"manifest.pending");
   c=f->close(f);if(c){s=c;break;}
   if(manifest>0){
    bundle b;
    if(bundle_open(&b,v,name))item.kind=CAT_INVALID;
    else{
     item.kind=CAT_READY;item.bytes=b.m.bytes;item.sector=b.m.sector;item.chunks=b.m.count;
     tn_sha256(b.manifest,b.size,item.manifest_hash);
     for(uint64_t i=0;i<b.m.count;i++){tn_object o;if(tn_manifest_at(&b.m,i,&o)){item.kind=CAT_INVALID;break;}item.stored+=o.stored;}
     bundle_close(&b);
    }
   }else if(manifest<0||header<0||journal<0||pending<0)item.kind=CAT_INVALID;
   else if(header&&journal)item.kind=CAT_PENDING;
   else if(header||journal||pending)item.kind=CAT_INVALID;
  }else if(cat_suffix(name,".img")||cat_suffix(name,".raw")){
   item.kind=CAT_LEGACY;item.stored=le(info+8,8);
  }
  if(item.kind){
   if(cat_count==CAT_MAX){s=ERR(9);break;}
   cat_label(&item);catalog[cat_count++]=item;
  }
 }
 c=root->close(root);if(!s)s=c;
 if(s){cat_count=0;print("CATALOG_SCAN_FAILED (no partial list selected)\r\n");}
 return s;
}
static const char *cat_state(unsigned k){
 return k==CAT_READY?"INDEX OK":k==CAT_PENDING?"RESUME ONLY":k==CAT_LEGACY?"IMPORT REQUIRED":"INVALID / BLOCKED";
}
static void cat_row(pick_view *v,unsigned i){
 cat_item *e=&catalog[i];char *l=view_line(v);
 append(l,PICK_COLS,"IMAGE [");append_num(l,PICK_COLS,i);append(l,PICK_COLS,"] ");
 append(l,PICK_COLS,cat_state(e->kind));append(l,PICK_COLS," | ");append(l,PICK_COLS,e->display);
 if(e->kind==CAT_READY){
  l=view_line(v);append(l,PICK_COLS,"LOGICAL ");append_num(l,PICK_COLS,e->bytes>>20);
  append(l,PICK_COLS," MiB | STORED ");append_num(l,PICK_COLS,(e->stored+1048575ull)>>20);
  append(l,PICK_COLS," MiB | SECTOR ");append_num(l,PICK_COLS,e->sector);
  l=view_line(v);append(l,PICK_COLS,"MANIFEST ID ");append_hex(l,PICK_COLS,e->manifest_hash,8);
  append(l,PICK_COLS," | CHUNKS ");append_num(l,PICK_COLS,e->chunks);
 }else if(e->kind==CAT_LEGACY){
  l=view_line(v);append(l,PICK_COLS,"LEGACY/RAW FILE ");append_num(l,PICK_COLS,e->stored>>20);append(l,PICK_COLS," MiB | use host.legacy");
 }else view_text(v,e->kind==CAT_PENDING?"Not published; resume validates the source and journal":"Missing or invalid image metadata; cannot deploy");
}
static int catalog_picker(unsigned vi,int resume){
 unsigned cols,rows,starts[CAT_MAX+1],pages=0,page=0,focus=0;char in[24];
 if(catalog_scan(vi))return -1;
 if(!cat_count){print("NO IMAGES FOUND ON SELECTED VOLUME\r\n");return -1;}
 picker_geometry(&cols,&rows);
 for(unsigned first=0;first<cat_count;){
  unsigned j=first,used=0;starts[pages++]=first;
  while(j<cat_count){
   pick_view row;unsigned n;view_init(&row,"");cat_row(&row,j);n=wrapped_count(&row,cols);
   if(j>first&&(used+n>rows||j-first>=3))break;
   used+=n;j++;
  }
  first=j;
 }
 starts[pages]=cat_count;
 for(;;){
  pick_view v;unsigned first=starts[page],last=starts[page+1];
  view_init(&v,resume?"IMAGE CATALOG / RESUME":"IMAGE CATALOG / SELECT EXISTING");
  for(unsigned i=first;i<last;i++){
   pick_view row;unsigned old=v.count;view_init(&row,"");cat_row(&row,i);append_wrapped(&v,&row,cols);
   if(i==focus)for(unsigned j=old;j<v.count;j++)v.accent[j]=1;
  }
  {char *l=view_line(&v);append(l,PICK_COLS,"PAGE ");append_num(l,PICK_COLS,page+1);append(l,PICK_COLS,"/");append_num(l,PICK_COLS,pages);append(l,PICK_COLS," | FOCUS ");append_num(l,PICK_COLS,focus);}
  view_text(&v,"Up/Down Enter | N/P pages | G mode | X cancel");
  if(picker_input(&v,"IMAGE INDEX: ",in,sizeof(in))){picker_release();return -1;}
  if(picker_toggle(in))continue;
  if(tn_equal(in,"X",2)||tn_equal(in,"x",2)){picker_release();return -1;}
  if(tn_equal(in,"N",2)||tn_equal(in,"n",2)){if(page+1<pages){page++;focus=starts[page];}continue;}
  if(tn_equal(in,"P",2)||tn_equal(in,"p",2)){if(page){page--;focus=starts[page];}continue;}
  if(tn_equal(in,"U",2)){if(focus){focus--;if(focus<first)page--;}continue;}
  if(tn_equal(in,"J",2)){if(focus+1<cat_count){focus++;if(focus>=last)page++;}continue;}
  {int n=*in?decimal(in,cat_count):(int)focus;
   if(n<0||(unsigned)n<first||(unsigned)n>=last)continue;
   if(catalog[n].kind!=(resume?CAT_PENDING:CAT_READY)){
    print("IMAGE_NOT_SELECTABLE\r\n");continue;
   }
   picker_release();ST->out->clear(ST->out);return n;
  }
 }
}
static status catalog_open(unsigned vi,bundle *b){
 int i=catalog_picker(vi,0);uint8_t hash[32];status s;
 if(i<0)return ERR(21);
 s=bundle_open(b,&volumes[vi],catalog[i].name);if(s)return s;
 tn_sha256(b->manifest,b->size,hash);
 if(!tn_equal(hash,catalog[i].manifest_hash,32)){bundle_close(b);print("IMAGE_CHANGED_RESCAN\r\n");return ERR(13);}
 return 0;
}
static status catalog_resume(unsigned vi,char name[33]){
 int i=catalog_picker(vi,1);size_t n=0;
 if(i<0)return ERR(21);
 while(catalog[i].name[n]){
  if(n>=32||catalog[i].name[n]>127)return ERR(2);
  name[n]=(char)catalog[i].name[n];n++;
 }
 name[n]=0;return name_ok(name)?0:ERR(2);
}
