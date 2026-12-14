/* Shared textual/GOP disk browser. No pointer click can authorize I/O.
 * The exact same snapshot is rendered on serial console and GOP. */
#define PICK_LINES 24u
#define PICK_COLS 160u
typedef struct {char title[64],lines[PICK_LINES][PICK_COLS];unsigned count;uint8_t accent[PICK_LINES];} pick_view;
static void append(char *s,size_t cap,const char *a){
 size_t n=0;while(n<cap&&s[n])n++;if(n>=cap)return;
 while(*a&&n+1<cap)s[n++]=*a++;
 s[n]=0;
}
static void append_num(char *s,size_t cap,uint64_t n){
 char b[24];unsigned i=23;b[i]=0;do{b[--i]=(char)('0'+n%10);n/=10;}while(n);append(s,cap,b+i);
}
static void append_hex(char *s,size_t cap,const uint8_t *p,size_t n){
 static const char h[]="0123456789abcdef";char b[3];b[2]=0;
 while(n--){b[0]=h[*p>>4];b[1]=h[*p++&15];append(s,cap,b);}
}
static void append_wide(char *s,size_t cap,const ch16 *w){
 char a[2];a[1]=0;while(*w){a[0]=(*w>=32&&*w<=126)?(char)*w:'?';append(s,cap,a);w++;}
}
static char *view_line(pick_view *v){if(v->count>=PICK_LINES)return v->lines[PICK_LINES-1];return v->lines[v->count++];}
static void view_text(pick_view *v,const char *t){append(view_line(v),PICK_COLS,t);}
static void view_init(pick_view *v,const char *title){z(v,sizeof(*v));append(v->title,sizeof(v->title),title);}
typedef struct {char type[16],model[64],serial[32],path[1024];unsigned populated;} disk_identity;
static disk_identity identities[MAX_DISKS];
static const guid G_DI={0xd432a67f,0x14dc,0x484b,{0xb3,0xbb,0x3f,0x02,0x91,0x84,0x93,0x27}};
static const guid G_AHCI={0x9e498932,0x4abc,0x45af,{0xa3,0x4d,0x02,0x47,0x78,0x7b,0xe7,0xc6}};
static const guid G_IDE={0x5e948fe3,0x26d3,0x42b5,{0xaf,0x17,0x61,0x02,0x87,0x18,0x8d,0xec}};
static const guid G_USB={0xcb871572,0xc11a,0x47b5,{0xb4,0x92,0x67,0x5e,0xaf,0xa7,0x77,0x27}};
static const guid G_SCSI={0x08f74baa,0xea36,0x41d9,{0x95,0x21,0x21,0xa7,0x0f,0x87,0x80,0xbc}};
static const guid G_NVME={0x52c78312,0x8edc,0x4233,{0x98,0xf2,0x1a,0x1a,0xa5,0xe3,0x88,0xa5}};
typedef struct di di;
struct di {guid interface;status(EFIAPI *inquiry)(di *,void *,uint32_t *);status(EFIAPI *identify)(di *,void *,uint32_t *);void *sense,*which;};
typedef struct {uint32_t attrs,align,version;} nvme_mode;
typedef struct {uint32_t cdw0;uint8_t flags,pad[3];uint32_t nsid,cdw2,cdw3,cdw10,cdw11,cdw12,cdw13,cdw14,cdw15;} nvme_cmd;
typedef struct {uint64_t timeout;void *data;uint32_t len,pad;void *meta;uint32_t meta_len;uint8_t queue,pad2[3];nvme_cmd *cmd;uint32_t *cpl;} nvme_packet;
typedef struct nvme nvme;
struct nvme {nvme_mode *mode;status(EFIAPI *pass)(nvme *,uint32_t,nvme_packet *,void *);void *next,*build,*namespace_id;};
_Static_assert(offsetof(nvme_cmd,cdw10)==20&&offsetof(nvme_packet,cmd)==40&&sizeof(nvme_packet)==56,"NVMe identify ABI");
static void trim_ascii(char *out,size_t cap,const uint8_t *p,size_t n,int swap){
 size_t at=0;while(at<n&&at+1<cap){uint8_t ch=p[swap?(at^1u):at];out[at]=(ch>=32&&ch<=126)?(char)ch:' ';at++;}
 while(at&&out[at-1]==' ')at--;
 out[at]=0;
}
static void identify_disk(unsigned i){
 disk_identity *x=&identities[i];disk *d=&disks[i];di *info=0;path_text *pt=0;int is_nvme=0;
 if(x->populated)return;
 x->populated=1;append(x->type,sizeof(x->type),"BLOCK I/O");
 for(size_t off=0;off+4<=d->path_len;){
  const uint8_t *p=d->path+off;size_t n=p[2]|((size_t)p[3]<<8);if(n<4||n>d->path_len-off)break;
  if(p[0]==3&&p[1]==0x17){z(x->type,sizeof(x->type));append(x->type,sizeof(x->type),"NVME");is_nvme=1;}
  else if(p[0]==3&&p[1]==5){z(x->type,sizeof(x->type));append(x->type,sizeof(x->type),"USB");}
  else if(p[0]==3&&p[1]==0x12){z(x->type,sizeof(x->type));append(x->type,sizeof(x->type),"SATA");}
  off+=n;
 }
 if(is_nvme){
  const uint8_t *p=d->path;handle h=0;nvme *n=0;void *base=0;
  if(!BS->locate_path(&G_NVME,&p,&h)&&h&&!BS->protocol(h,&G_NVME,(void **)&n)&&n&&n->mode){
   uint32_t align=n->mode->align;if(align<4096)align=4096;
   if(align<=CHUNK&&!(align&(align-1))&&!BS->alloc(4,4096u+align,&base)){
    uint8_t *buf=(uint8_t *)(((uintptr_t)base+align-1)&~(uintptr_t)(align-1));
    nvme_cmd cmd;nvme_packet packet;uint32_t cpl[4];z(&cmd,sizeof(cmd));z(&packet,sizeof(packet));z(cpl,sizeof(cpl));z(buf,4096);
    cmd.cdw0=6u;cmd.flags=4u;cmd.cdw10=1u;packet.timeout=10000000ull;packet.data=buf;packet.len=4096;packet.cmd=&cmd;packet.cpl=cpl;
    if(!n->pass(n,0,&packet,0)&&packet.len>=64&&((cpl[3]>>17)&0x7ffu)==0){
     trim_ascii(x->model,sizeof(x->model),buf+24,40,0);trim_ascii(x->serial,sizeof(x->serial),buf+4,20,0);
    }
    BS->free(base);
   }
  }
 }
 if(!x->model[0]&&!BS->protocol(d->h,&G_DI,(void **)&info)&&info){
  uint8_t raw[512];uint32_t n=sizeof(raw);
  if(tn_equal(&info->interface,&G_AHCI,sizeof(guid))||tn_equal(&info->interface,&G_IDE,sizeof(guid))){
   if(!info->identify(info,raw,&n)&&n>=94){trim_ascii(x->model,sizeof(x->model),raw+54,40,1);trim_ascii(x->serial,sizeof(x->serial),raw+20,20,1);}
  }else if(tn_equal(&info->interface,&G_USB,sizeof(guid))||tn_equal(&info->interface,&G_SCSI,sizeof(guid))){
   if(!info->inquiry(info,raw,&n)&&n>=36){char model[24];trim_ascii(x->model,sizeof(x->model),raw+8,8,0);trim_ascii(model,sizeof(model),raw+16,16,0);append(x->model,sizeof(x->model)," ");append(x->model,sizeof(x->model),model);}
  }
 }
 if(!x->model[0])append(x->model,sizeof(x->model),"MODEL NOT REPORTED");
 if(!x->serial[0])append(x->serial,sizeof(x->serial),"SERIAL NOT REPORTED");
 if(!BS->locate_protocol(&G_TEXT,0,(void **)&pt)&&pt&&pt->convert){
  ch16 *w=pt->convert(d->path,0,0);if(w){append_wide(x->path,sizeof(x->path),w);BS->free(w);}
 }
 if(!x->path[0])append(x->path,sizeof(x->path),"DEVICE PATH TEXT UNAVAILABLE");
}
static void disk_view_row(pick_view *v,unsigned i){
 disk *d=&disks[i];disk_identity *x=&identities[i];uint8_t h[32];char *l;
 identify_disk(i);disk_id(d,h);l=view_line(v);
 append(l,PICK_COLS,"DISK [");append_num(l,PICK_COLS,i);append(l,PICK_COLS,"] BYTES=");append_num(l,PICK_COLS,d->total);
 append(l,PICK_COLS," SECTOR=");append_num(l,PICK_COLS,d->sector);append(l,PICK_COLS," ID=");append_hex(l,PICK_COLS,h,8);
 append(l,PICK_COLS,d->b->m->readonly?" RO":" RW");
 l=view_line(v);append(l,PICK_COLS,d->b->m->removable?"REMOVABLE ":"FIXED ");
 if(protected_disk(d))append(l,PICK_COLS,"BOOT/PROTECTED ");
 append(l,PICK_COLS,x->type);append(l,PICK_COLS," | ");append(l,PICK_COLS,x->model);append(l,PICK_COLS," | ");append(l,PICK_COLS,x->serial);
 l=view_line(v);append(l,PICK_COLS,"CAPACITY ");append_num(l,PICK_COLS,d->total>>20);append(l,PICK_COLS," MiB");
 for(unsigned j=0;j<nv;j++)if(volumes[j].parent==i){append(l,PICK_COLS," | ");append_wide(l,PICK_COLS,volumes[j].label);}
}
static void volume_view_row(pick_view *v,unsigned i){
 volume *f=&volumes[i];disk *d=&disks[f->parent];disk_identity *x=&identities[f->parent];uint8_t h[32];char *l;
 identify_disk(f->parent);disk_id(d,h);l=view_line(v);
 append(l,PICK_COLS,"VOLUME [");append_num(l,PICK_COLS,i);append(l,PICK_COLS,"] PARENT=");append_num(l,PICK_COLS,f->parent);
 append(l,PICK_COLS," FREE=");append_num(l,PICK_COLS,f->free);append(l,PICK_COLS," LABEL=");append_wide(l,PICK_COLS,f->label);
 append(l,PICK_COLS," ID=");append_hex(l,PICK_COLS,h,8);
 l=view_line(v);append(l,PICK_COLS,"TOTAL ");append_num(l,PICK_COLS,f->total>>20);append(l,PICK_COLS," MiB | USED ");
 append_num(l,PICK_COLS,(f->total-f->free)>>20);append(l,PICK_COLS," | FREE ");append_num(l,PICK_COLS,f->free>>20);append(l,PICK_COLS,f->readonly?" | READ ONLY":" | WRITABLE");
 l=view_line(v);append(l,PICK_COLS,x->type);append(l,PICK_COLS," | ");append(l,PICK_COLS,x->model);append(l,PICK_COLS," | ");append(l,PICK_COLS,x->serial);
}
static const guid G_GOP={0x9042a9de,0x23dc,0x4a38,{0x96,0xfb,0x7a,0xde,0xd0,0x80,0x51,0x6a}};
typedef struct {uint32_t version,width,height,format,mask[4],stride;} gop_info;
typedef struct {uint32_t max,mode;gop_info *info;size_t info_size;uint64_t fb;size_t fb_size;} gop_mode;
typedef struct gop gop;
struct gop {void *query,*set;status(EFIAPI *blt)(gop *,void *,uint32_t,size_t,size_t,size_t,size_t,size_t,size_t,size_t);gop_mode *mode;};
typedef struct {char C;uint8_t Rows[7];} tn_glyph;
static const tn_glyph picker_font[] = {
{'A',{14,17,17,31,17,17,17}}, {'B',{30,17,17,30,17,17,30}},
{'C',{15,16,16,16,16,16,15}}, {'D',{30,17,17,17,17,17,30}},
{'E',{31,16,16,30,16,16,31}}, {'F',{31,16,16,30,16,16,16}},
{'G',{15,16,16,19,17,17,15}}, {'H',{17,17,17,31,17,17,17}},
{'I',{31,4,4,4,4,4,31}}, {'J',{7,2,2,2,18,18,12}},
{'K',{17,18,20,24,20,18,17}}, {'L',{16,16,16,16,16,16,31}},
{'M',{17,27,21,21,17,17,17}}, {'N',{17,25,21,19,17,17,17}},
{'O',{14,17,17,17,17,17,14}}, {'P',{30,17,17,30,16,16,16}},
{'Q',{14,17,17,17,21,18,13}}, {'R',{30,17,17,30,20,18,17}},
{'S',{15,16,16,14,1,1,30}}, {'T',{31,4,4,4,4,4,4}},
{'U',{17,17,17,17,17,17,14}}, {'V',{17,17,17,17,17,10,4}},
{'W',{17,17,17,21,21,21,10}}, {'X',{17,17,10,4,10,17,17}},
{'Y',{17,17,10,4,4,4,4}}, {'Z',{31,1,2,4,8,16,31}},
{'0',{14,17,19,21,25,17,14}}, {'1',{4,12,4,4,4,4,14}},
{'2',{14,17,1,2,4,8,31}}, {'3',{30,1,1,14,1,1,30}},
{'4',{2,6,10,18,31,2,2}}, {'5',{31,16,30,1,1,17,14}},
{'6',{7,8,16,30,17,17,14}}, {'7',{31,1,2,4,8,8,8}},
{'8',{14,17,17,14,17,17,14}}, {'9',{14,17,17,15,1,2,28}},
{' ',{0,0,0,0,0,0,0}}, {'-',{0,0,0,31,0,0,0}},
{'.',{0,0,0,0,0,12,12}}, {':',{0,12,12,0,12,12,0}},
{'/',{1,2,2,4,8,8,16}}, {'%',{17,18,2,4,8,9,17}},
{'=',{0,0,31,0,31,0,0}}, {'+', {0,4,4,31,4,4,0}},
{'_',{0,0,0,0,0,0,31}}, {'[',{14,8,8,8,8,8,14}},
{']',{14,2,2,2,2,2,14}}, {'#',{10,31,10,10,31,10,0}},
{'?',{14,17,1,2,4,0,4}}, {'(',{2,4,8,8,8,4,2}},
{')',{8,4,2,2,2,4,8}}, {'\\',{16,8,8,4,2,2,1}},
{'*',{0,10,4,31,4,10,0}}, {',',{0,0,0,0,12,12,8}}
};
static unsigned picker_graphics,picker_announced;
static uint32_t *picker_pixels;
static gop *picker_gop;
static unsigned pw,ph;
static void picker_release(void){if(picker_pixels)BS->free(picker_pixels);picker_pixels=0;picker_gop=0;}
static status picker_open(void){
 status s;
 if(picker_pixels)return 0;
 if((s=BS->locate_protocol(&G_GOP,0,(void **)&picker_gop)))return s;
 if(!picker_gop||!picker_gop->mode||!picker_gop->mode->info)return ERR(3);
 pw=picker_gop->mode->info->width;ph=picker_gop->mode->info->height;
 if(pw<640||ph<480||pw>1920||ph>1080)return ERR(3);
 return BS->alloc(4,(size_t)pw*ph*4,(void **)&picker_pixels);
}
static void rect(unsigned x,unsigned y,unsigned w,unsigned h,uint32_t col){
 if(x>=pw||y>=ph)return;
 if(w>pw-x)w=pw-x;
 if(h>ph-y)h=ph-y;
 for(unsigned j=0;j<h;j++)for(unsigned i=0;i<w;i++)picker_pixels[(size_t)(y+j)*pw+x+i]=col;
}
static void glyph_text(unsigned x,unsigned y,unsigned scale,const char *a,uint32_t color){
 for(;*a&&x+6*scale<=pw;x+=6*scale,a++){
  char ch=*a;const uint8_t *g=0;
  if(ch>='a'&&ch<='z')ch=(char)(ch-'a'+'A');
  for(size_t i=0;i<sizeof(picker_font)/sizeof(picker_font[0]);i++)if(picker_font[i].C==ch){g=picker_font[i].Rows;break;}
  if(!g){for(size_t i=0;i<sizeof(picker_font)/sizeof(picker_font[0]);i++)if(picker_font[i].C=='?'){g=picker_font[i].Rows;break;}}
  if(!g)continue;
  for(unsigned j=0;j<7;j++)for(unsigned i=0;i<5;i++)if(g[j]&(1u<<(4u-i)))rect(x+i*scale,y+j*scale,scale,scale,color);
 }
}
static status picker_draw(const pick_view *v,const char *prompt,const char *typed){
 status s=picker_open();unsigned scale,y,row;
 if(s)return s;
 if(picker_gop->mode->info->width!=pw||picker_gop->mode->info->height!=ph){picker_release();return ERR(3);}
 rect(0,0,pw,ph,0x101722);rect(0,0,pw,4,0x60a5fa);
 glyph_text(24,18,3,"TITAN NEXT / OPERATOR",0xe9f6fb);
 glyph_text(24,48,2,v->title,0x57e0d9);
 scale=pw>=1000&&ph>=600?2:1;y=78;row=(ph-148)/(v->count?v->count:1);if(row>30)row=30;if(row<9)row=9;
 for(unsigned i=0;i<v->count&&y+row<ph-66;i++,y+=row){
  rect(18,y,pw-36,row-2,v->accent[i]?0x28486a:0x1b2431);
  if(v->accent[i])rect(18,y,4,row-2,0x60a5fa);
  glyph_text(28,y+(row>14?4:0),scale,v->lines[i],v->accent[i]?0xffffff:0xd8e2eb);
 }
 rect(18,ph-62,pw-36,42,0x21344b);
 glyph_text(28,ph-56,1,prompt,0x57e0d9);glyph_text(28,ph-40,2,typed,0xffffff);
 return picker_gop->blt(picker_gop,picker_pixels,2,0,0,0,0,pw,ph,(size_t)pw*4);
}
static void view_print(const pick_view *v,const char *prompt){
 ST->out->clear(ST->out);print(v->title);print("\r\n");
 for(unsigned i=0;i<v->count;i++){print(v->lines[i]);print("\r\n");}
 print(prompt);
}
static status picker_input(pick_view *v,const char *prompt,char *out,size_t cap){
 size_t n=0;key k;out[0]=0;view_print(v,prompt);
 if(picker_graphics){
  if(picker_draw(v,prompt,out)){
   picker_graphics=0;picker_release();print("GOP_UNAVAILABLE\r\n");
  }else if(!picker_announced){
   picker_announced=1;print("PICKER_GOP_RENDER_OK\r\n");
   if(picker_draw(v,prompt,out))return ERR(7);
  }
 }
 for(;;){
  status s=input(&k);if(s)return s;
  if(k.scan==0x17)return ERR(21);
  if(k.scan==1||k.scan==2||k.scan==9||k.scan==10){out[0]=k.scan==1?'U':k.scan==2?'J':k.scan==9?'P':'N';out[1]=0;return 0;}
  if(k.unicode==13){print("\r\n");return 0;}
  if(k.unicode==8){if(n){out[--n]=0;if(!picker_graphics)print("\b \b");}}
  else if(k.unicode>=32&&k.unicode<=126&&n+1<cap){
   char c[2]={(char)k.unicode,0};out[n++]=c[0];out[n]=0;if(!picker_graphics)print(c);
  }
  if(picker_graphics&&picker_draw(v,prompt,out)){picker_graphics=0;picker_release();view_print(v,prompt);print(out);}
 }
}
static int picker_toggle(const char *s){
 if(!tn_equal(s,"G",2)&&!tn_equal(s,"g",2))return 0;
 picker_graphics=!picker_graphics;picker_announced=0;
 if(picker_graphics){if(picker_open()){picker_graphics=0;picker_release();print("GOP_UNAVAILABLE\r\n");}else print("PICKER_GOP_ACTIVE\r\n");}
 else picker_release();
 return 1;
}
static void detail_view(unsigned di_index){
 pick_view all,screen;unsigned page=0;char in[16];disk_identity *x=&identities[di_index];disk *d=&disks[di_index];
 identify_disk(di_index);view_init(&all,"DISK DETAILS");disk_view_row(&all,di_index);
 {char *l=view_line(&all);append(l,PICK_COLS,"MEDIA ID=");append_num(l,PICK_COLS,d->id);append(l,PICK_COLS," IO ALIGN=");append_num(l,PICK_COLS,d->align);}
 /* Split long path into displayable, paged pieces; hash never truncated. */
 for(size_t off=0;x->path[off]&&all.count<20u;){
  char *l=view_line(&all);size_t i=0;append(l,PICK_COLS,"PATH ");
  while(x->path[off]&&i<56u){char c[2]={x->path[off++],0};append(l,PICK_COLS,c);i++;}
 }
 for(unsigned i=0;i<nv&&all.count+3<=PICK_LINES;i++)if(volumes[i].parent==di_index)volume_view_row(&all,i);
 for(;;){
  unsigned first=page*10u,last=first+10u;
  view_init(&screen,"DISK DETAILS / NO WRITE");if(last>all.count)last=all.count;
  for(unsigned i=first;i<last;i++)view_text(&screen,all.lines[i]);
  if(picker_input(&screen,"N/P pages | G GUI | Enter back: ",in,sizeof(in)))break;
  if(picker_toggle(in))continue;
  if(tn_equal(in,"N",2)||tn_equal(in,"n",2)){if(last<all.count)page++;continue;}
  if(tn_equal(in,"P",2)||tn_equal(in,"p",2)){if(page)page--;continue;}
  break;
 }
}
static size_t textlen(const char *s){size_t n=0;while(s[n])n++;return n;}
static void picker_geometry(unsigned *cols,unsigned *rows){
 size_t c=80,r=25;conout *out=ST->out;
 if(out&&out->mode&&out->mode->mode>=0&&out->query){
  size_t a=0,b=0;if(!out->query(out,(size_t)out->mode->mode,&a,&b)&&a>=40&&b>=12){c=a;r=b;}
 }
 /* A common width also fits the narrowest supported GOP surface.
  * Leave room for cursor, title, footer, and a final CRLF. */
 *cols=(unsigned)(c>73?72:c-1);*rows=(unsigned)(r>23?17:r-6);
 if(!picker_open()){unsigned scale=pw>=1000&&ph>=600?2:1;unsigned gc=(pw-56)/(6*scale),gr=(ph-148)/(7*scale+5);if(gc<*cols)*cols=gc;if(gr>4&&gr-2<*rows)*rows=gr-2;if(!picker_graphics)picker_release();}
}
static unsigned wrapped_count(const pick_view *v,unsigned width){
 unsigned n=0;for(unsigned j=0;j<v->count;j++){size_t len=textlen(v->lines[j]);n+=(unsigned)(len?(len+width-1)/width:1);}
 return n;
}
static void append_wrapped(pick_view *out,const pick_view *in,unsigned width){
 for(unsigned j=0;j<in->count;j++){
  const char *p=in->lines[j];size_t left=textlen(p);
  if(!left){view_text(out,"");continue;}
  while(left&&out->count<PICK_LINES){
   unsigned n=left>width?width:(unsigned)left;char *line=view_line(out);
   cp(line,p,n);line[n]=0;p+=n;left-=n;
  }
 }
}
static int picker(unsigned purpose){
 int volume_mode=(purpose==1u||purpose==3u);
 unsigned count=volume_mode?nv:nd,page=0,focus=0,cols,rows,page_count=0,starts[MAX_DISKS+1];char in[24];
 const char *prompt=purpose==0?"TARGET DISK INDEX: ":purpose==1?"IMAGE VOLUME INDEX: ":purpose==2?"SOURCE DISK INDEX: ":"DESTINATION VOLUME INDEX: ";
 if(!count)return -1;
 picker_geometry(&cols,&rows);
 /* Build stable page boundaries from actual rendered row lengths.
  * No item is hidden merely because a long model/serial wraps. */
 for(unsigned first=0;first<count;){
  unsigned last=first,used=0;starts[page_count++]=first;
  while(last<count){
   pick_view row;unsigned n;view_init(&row,"");
   if(volume_mode)volume_view_row(&row,last);else disk_view_row(&row,last);
   n=wrapped_count(&row,cols);
   if(last>first&&(used+n>rows||last-first>=4u))break;
   used+=n;last++;
  }
  first=last;
 }
 starts[page_count]=count;
 for(;;){
  pick_view view;unsigned first=starts[page],last=starts[page+1];
  view_init(&view,volume_mode?"FILESYSTEM VOLUMES":"PHYSICAL DISKS");
  for(unsigned j=first;j<last;j++){
   pick_view row;view_init(&row,"");
   if(volume_mode)volume_view_row(&row,j);else disk_view_row(&row,j);
   {unsigned old=view.count;append_wrapped(&view,&row,cols);if(j==focus)for(unsigned k=old;k<view.count;k++)view.accent[k]=1;}
  }
  {char *l=view_line(&view);append(l,PICK_COLS,"PAGE ");append_num(l,PICK_COLS,page+1);append(l,PICK_COLS,"/");append_num(l,PICK_COLS,page_count);append(l,PICK_COLS," | FOCUS ");append_num(l,PICK_COLS,focus);}
  view_text(&view,"Up/Down Enter | N/P pages | D index details | G mode | X exit");
  if(picker_input(&view,prompt,in,sizeof(in))){picker_release();return -1;}
  if(picker_toggle(in))continue;
  if(tn_equal(in,"X",2)||tn_equal(in,"x",2)){picker_release();return -1;}
  if(tn_equal(in,"N",2)||tn_equal(in,"n",2)){if(page+1<page_count){page++;focus=starts[page];}continue;}
  if(tn_equal(in,"P",2)||tn_equal(in,"p",2)){if(page){page--;focus=starts[page];}continue;}
  if(tn_equal(in,"U",2)){if(focus){focus--;if(focus<first)page--;}continue;}
  if(tn_equal(in,"J",2)){if(focus+1<count){focus++;if(focus>=last)page++;}continue;}
  if((in[0]=='D'||in[0]=='d')&&in[1]==' '){
   int j=decimal(in+2,count);if(j>=0&&(unsigned)j>=first&&(unsigned)j<last)detail_view(volume_mode?volumes[j].parent:(unsigned)j);
   continue;
  }
  {int n=*in?decimal(in,count):(int)focus;if(n>=0&&(unsigned)n>=first&&(unsigned)n<last){
    picker_release();ST->out->clear(ST->out);return n;
   }}
 }
}

/* Main menu and policy decisions share the same keyboard/GOP implementation.
 * Explicit destructive authorization remains separate from menu selection. */
static int operator_choice(const char *title,const char *prompt,const char *const *items,unsigned count){
 unsigned focus=0;char in[24];
 if(!count||count>PICK_LINES-3)return -1;
 for(;;){
  pick_view v;view_init(&v,title);
  for(unsigned i=0;i<count;i++){
   char *l=view_line(&v);append_num(l,PICK_COLS,i);append(l,PICK_COLS,"  ");append(l,PICK_COLS,items[i]);v.accent[v.count-1]=(uint8_t)(i==focus);
  }
  view_text(&v,"Up/Down then Enter, or index + Enter | G mode | X exit");
  if(picker_input(&v,prompt,in,sizeof(in))){picker_release();return -1;}
  if(picker_toggle(in))continue;
  if(tn_equal(in,"X",2)||tn_equal(in,"x",2)){picker_release();return -1;}
  if(tn_equal(in,"U",2)||tn_equal(in,"P",2)){if(focus)focus--;continue;}
  if(tn_equal(in,"J",2)||tn_equal(in,"N",2)){if(focus+1<count)focus++;continue;}
  {int n=*in?decimal(in,count):(int)focus;if(n>=0){picker_release();ST->out->clear(ST->out);return n;}}
 }
}
