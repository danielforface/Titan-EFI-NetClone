/* Experimental object LAN protocol. Static isolated subnet; all control
 * messages are keyed, image manifest and object hashes verified. No PXE or
 * DHCP service, no Windows identity provisioning. FEC is systematic RS.
 * One primary pass, then indexed shared/unicast repairs. No global hold. */
#define NC_K 32u
#define NC_R 8u
#define NC_S 1400u
#define NC_BLOCK (NC_K*NC_S)
#define NC_BLOCKS ((CHUNK+NC_BLOCK-1u)/NC_BLOCK)
#define NC_RX_WINDOW 2u
#define CTRL_HEAD 64u
#define CTRL_MAC 32u
#define CTRL_SEG 1024u
#define NET_IDLE 30000ull /* 300 s without meaningful progress */
#define ENROLL_IDLE 30000ull
enum {C_HELLO=1,C_OFFER,C_GET_MAN,C_MAN,C_READY,C_START,C_END,C_GET_OBJ,C_PROGRESS,C_DONE,C_ACK,C_RECEIPT};
typedef struct {uint8_t type;uint64_t session,arg;uint32_t aux;uint16_t len;uint8_t hash[32];const uint8_t *data;} control;
static void hmac16(const uint8_t key16[16],const uint8_t *data,size_t n,uint8_t out[32]){
 uint8_t pad[64],inner[32];tn_sha256_ctx c;
 for(unsigned i=0;i<64;i++)pad[i]=(uint8_t)((i<16?key16[i]:0)^0x36);
 tn_sha256_init(&c);tn_sha256_update(&c,pad,64);tn_sha256_update(&c,data,n);tn_sha256_final(&c,inner);
 for(unsigned i=0;i<64;i++)pad[i]=(uint8_t)((i<16?key16[i]:0)^0x5c);
 tn_sha256_init(&c);tn_sha256_update(&c,pad,64);tn_sha256_update(&c,inner,32);tn_sha256_final(&c,out);
 z(pad,sizeof(pad));z(inner,sizeof(inner));
}
static int read_secret(uint8_t out[16]){
 char a[33];size_t n=0;key k;z(a,sizeof(a));
 print("SESSION KEY (32 random hex characters, not echoed): ");
 for(;;){
  if(input(&k)||k.scan==0x17){z(a,sizeof(a));return 0;}
  if(k.unicode==13)break;
  if(k.unicode==8){if(n)n--;continue;}
  if(k.unicode<128&&hex_digit((char)k.unicode)>=0&&n<32)a[n++]=(char)k.unicode;
 }
 print("\r\n");if(n!=32){z(a,sizeof(a));return 0;}
 for(unsigned i=0;i<16;i++)out[i]=(uint8_t)(hex_digit(a[2*i])*16+hex_digit(a[2*i+1]));
 z(a,sizeof(a));return 1;
}
static status ctrl_send(tn_net *n,ip4 to,const uint8_t secret[16],unsigned kind,
                        uint64_t session,const uint8_t hash[32],uint64_t arg,uint32_t aux,
                        const void *payload,size_t bytes){
 uint8_t b[CTRL_HEAD+CTRL_SEG+CTRL_MAC];
 if(bytes>CTRL_SEG||kind<C_HELLO||kind>C_RECEIPT)return ERR(2);
 z(b,CTRL_HEAD);cp(b,"TNC1",4);b[4]=(uint8_t)kind;be(b+8,session,8);if(hash)cp(b+16,hash,32);
 be(b+48,arg,8);be(b+56,aux,4);be(b+60,bytes,2);
 if(bytes)cp(b+CTRL_HEAD,payload,bytes);
 hmac16(secret,b,CTRL_HEAD+bytes,b+CTRL_HEAD+bytes);
 return net_send(n,to,b,CTRL_HEAD+bytes+CTRL_MAC);
}
static int ctrl_parse(const uint8_t *b,size_t n,const uint8_t secret[16],control *c){
 uint8_t h[32];size_t len;
 if(n<CTRL_HEAD+CTRL_MAC||!tn_equal(b,"TNC1",4)||b[4]<C_HELLO||b[4]>C_RECEIPT||b[5]||b[6]||b[7]||b[62]||b[63])return 0;
 len=(size_t)getbe(b+60,2);
 if(len>CTRL_SEG||n!=CTRL_HEAD+len+CTRL_MAC)return 0;
 hmac16(secret,b,CTRL_HEAD+len,h);if(!tn_equal(h,b+CTRL_HEAD+len,32))return 0;
 c->type=b[4];c->session=getbe(b+8,8);cp(c->hash,b+16,32);c->arg=getbe(b+48,8);c->aux=(uint32_t)getbe(b+56,4);
 c->len=(uint16_t)len;c->data=b+CTRL_HEAD;return 1;
}
static int ctrl_matches(const control *c,uint64_t session,const uint8_t hash[32]){
 return c->session==session&&tn_equal(c->hash,hash,32);
}
static uint64_t make_nonce(void){
 uint64_t n=0;uint32_t a,b;
 if(BS->monotonic(&n))return 0;
 __asm__ __volatile__("rdtsc":"=a"(a),"=d"(b));
 n^=((uint64_t)b<<32)|a;return n?n:1;
}
static unsigned block_k(size_t bytes){return (unsigned)((bytes+NC_S-1u)/NC_S);}
static unsigned block_r(unsigned k){return (k+3u)/4u;}
typedef struct {
 unsigned ready,done,receipt,pending,offered;
 uint64_t cid,last_sent,last_cid,progress,nonce;
} peer_state;
typedef struct {
 tn_net *n;bundle *b;tn_gf *gf;uint8_t *payload,*symbols;
 uint8_t secret[16],hash[32];uint64_t session,tag,progress_at,repairs,primary_objects;
 unsigned expected,ready,done,receipts,frozen;
 peer_state peers[256];
} server_state;
static void server_control(server_state *s){
 uint8_t dg[TN_DATAGRAM];size_t bytes;ip4 from;control c;
 for(unsigned work=0;work<64&&net_receive(s->n,dg,&bytes,&from);work++){
  peer_state *p;
  if(!is_lab_peer(from)||!ctrl_parse(dg,bytes,s->secret,&c))continue;
  p=&s->peers[from.a[3]];
  if(c.type==C_HELLO&&c.session==0&&!c.len&&c.arg&&(!s->frozen||p->ready)&&(!p->ready||p->nonce==c.arg)){
   uint8_t nonce[8];be(nonce,c.arg,8);p->offered=1;p->nonce=c.arg;
   (void)ctrl_send(s->n,from,s->secret,C_OFFER,s->session,s->hash,s->b->size,0,nonce,8);
   continue;
  }
  if(!p->offered||!ctrl_matches(&c,s->session,s->hash)||c.len)continue;
  if(c.type==C_GET_MAN&&!s->frozen&&c.arg<s->b->size&&c.arg%CTRL_SEG==0){
   size_t n=s->b->size-(size_t)c.arg;if(n>CTRL_SEG)n=CTRL_SEG;
   (void)ctrl_send(s->n,from,s->secret,C_MAN,s->session,s->hash,c.arg,0,s->b->manifest+(size_t)c.arg,n);
  }else if(c.type==C_READY&&c.arg==p->nonce){
   if(!p->ready&&!s->frozen&&s->ready<s->expected){
    p->ready=1;s->ready++;s->progress_at=net_ticks;
    print("LAN_READY peer=");num(from.a[3]);print(" TOTAL=");num(s->ready);print("\r\n");
   }
   if(p->ready&&s->frozen)(void)ctrl_send(s->n,from,s->secret,C_START,s->session,s->hash,0,0,0,0);
  }else if(p->ready&&c.type==C_GET_OBJ&&!p->done&&c.arg<s->b->m.count){
   tn_object o;if(tn_manifest_at(&s->b->m,c.arg,&o)||!o.stored)continue;
   if(!p->pending&&(p->last_cid!=c.arg||!p->last_sent||net_ticks-p->last_sent>=100ull)){p->pending=1;p->cid=c.arg;}
  }else if(p->ready&&c.type==C_PROGRESS&&c.arg<=s->b->m.bytes*2ull&&c.arg>p->progress){
   p->progress=c.arg;s->progress_at=net_ticks;
  }else if(p->ready&&c.type==C_DONE&&c.arg==s->b->m.count){
   if(!p->done){p->done=1;s->done++;p->pending=0;s->progress_at=net_ticks;print("LAN_CLIENT_VERIFIED peer=");num(from.a[3]);print("\r\n");}
   (void)ctrl_send(s->n,from,s->secret,C_ACK,s->session,s->hash,s->b->m.count,0,0,0);
  }else if(p->ready&&p->done&&!p->receipt&&c.type==C_RECEIPT&&c.arg==s->b->m.count){
   p->receipt=1;s->receipts++;s->progress_at=net_ticks;
  }
 }
}
static status server_object(server_state *s,uint64_t cid,ip4 to){
 tn_object o;uint8_t digest[32],dg[TN_DATAGRAM];status e;
 if(tn_manifest_at(&s->b->m,cid,&o))return ERR(7);
 if(!o.stored)return 0;
 if((e=bundle_payload(s->b,&o,s->payload)))return e;
 tn_sha256(s->payload,o.stored,digest);if(!tn_equal(digest,o.payload_digest,32))return ERR(7);
 for(uint32_t block=0,off=0;off<o.stored;block++,off+=NC_BLOCK){
  size_t bytes=o.stored-off;unsigned k,r;tn_packet p;
  if(bytes>NC_BLOCK)bytes=NC_BLOCK;
  k=block_k(bytes);r=block_r(k);
  z(s->symbols,(size_t)k*NC_S);cp(s->symbols,s->payload+off,bytes);
  if(tn_fec_encode(s->gf,k,r,NC_S,s->symbols,s->symbols+(size_t)k*NC_S))return ERR(7);
  p.session=s->session;p.image_tag=s->tag;p.chunk=cid;p.block=block;p.k=(uint16_t)k;p.r=(uint16_t)r;p.length=NC_S;p.crc=0;
  for(unsigned j=0;j<k+r;j++){
   int n;p.symbol=(uint16_t)j;n=tn_pack(dg,sizeof(dg),&p,s->symbols+(size_t)j*NC_S);
   if(n<0)return ERR(7);
   if((e=net_send(s->n,to,dg,(size_t)n)))return e;
   if((j&7u)==7u)server_control(s);
  }
  server_control(s);
  if(net_escape())return ERR(21);
 }
 return 0;
}
static status lan_server(void){
 int vi,expected,pace;char name[33];bundle b;server_state *s=0;status e=ERR(21),c;
 z(&b,sizeof(b));
 vi=browser(1);if(vi<0)return ERR(21);
 print("IMAGE DIRECTORY NAME: ");if(line(name,sizeof(name))||!name_ok(name))return ERR(2);
 if((e=bundle_open(&b,&volumes[vi],name)))goto done;
 expected=choice("REQUIRED CLIENTS (1-128): ",129);if(expected<1){e=ERR(21);goto done;}
 pace=choice("PACING MICROSECONDS PER DATAGRAM (0-5000): ",5001);if(pace<0){e=ERR(21);goto done;}
 if((e=BS->alloc(4,sizeof(*s),(void **)&s)))goto done;
 z(s,sizeof(*s));s->expected=(unsigned)expected;s->b=&b;
 if(!read_secret(s->secret)){e=ERR(21);goto done;}
 tn_sha256(b.manifest,b.size,s->hash);s->tag=getbe(s->hash,8);s->session=make_nonce();if(!s->session){e=ERR(7);goto done;}
 if((e=BS->alloc(4,sizeof(tn_gf),(void **)&s->gf))||
    (e=BS->alloc(4,CHUNK,(void **)&s->payload))||
    (e=BS->alloc(4,(NC_K+NC_R)*NC_S,(void **)&s->symbols)))goto done;
 tn_gf_init(s->gf);
 if((e=timer_open())||(e=net_open(&s->n,1,(unsigned)pace,0)))goto done;
 print("LAN_IMAGE_SHA256=");hex(s->hash,32);print("\r\nLAN_WAIT_READY\r\n");
 s->progress_at=net_ticks;
 while(s->ready<s->expected){
  server_control(s);if(net_ticks-s->progress_at>=ENROLL_IDLE||net_escape()){e=ERR(18);goto done;}BS->stall(1000);
 }
 s->frozen=1;print("LAN_PRIMARY_BEGIN\r\n");
 for(unsigned j=0;j<3;j++){if((e=ctrl_send(s->n,group,s->secret,C_START,s->session,s->hash,0,0,0,0)))goto done;BS->stall(50000);server_control(s);}
 for(uint64_t cid=0;cid<b.m.count;cid++){
  if(!destination_ok(&volumes[vi])){e=ERR(13);goto done;}
  if((e=server_object(s,cid,group)))goto done;
  s->primary_objects++;
  if((cid+1)%256u==0||cid+1==b.m.count){print("LAN_PRIMARY_OBJECTS=");num(cid+1);print("\r\n");}
 }
 if((e=net_drain_tx(s->n)))goto done;
 print("LAN_PRIMARY_END\r\n");
 s->progress_at=net_ticks;
 {uint64_t last_end=0;unsigned cursor=2;
  while(s->receipts<s->expected){
   unsigned first=0,matches=0;uint64_t cid=0;
   server_control(s);
   if(!last_end||net_ticks-last_end>=100){
    (void)ctrl_send(s->n,group,s->secret,C_END,s->session,s->hash,b.m.count,0,0,0);last_end=net_ticks;
   }
   for(unsigned j=0;j<253;j++){unsigned i=2+(cursor-2+j)%253;if(s->peers[i].pending){first=i;cid=s->peers[i].cid;break;}}
   if(first){
    ip4 to=server_ip;cursor=first==254?2:first+1;
    for(unsigned i=2;i<=254;i++){peer_state *p=&s->peers[i];
     if(p->pending&&p->cid==cid){p->pending=0;p->last_sent=net_ticks;p->last_cid=cid;matches++;}
    }
    if(matches>1)to=group;else to.a[3]=(uint8_t)first;
    if((e=server_object(s,cid,to)))goto done;
    s->repairs++;print("LAN_REPAIR_OBJECT=");num(cid);print(" PEERS=");num(matches);print("\r\n");
   }else BS->stall(1000);
   if(net_ticks-s->progress_at>=NET_IDLE||net_escape()){e=ERR(18);goto done;}
  }
 }
 e=net_drain_tx(s->n);if(e)goto done;
 print("LAN_SERVER_ALL_VERIFIED=");num(s->done);print(" RECEIPTS=");num(s->receipts);
 print(" PRIMARY_OBJECTS=");num(s->primary_objects);print(" REPAIR_OBJECTS=");num(s->repairs);
 print(" TX_SUBMITTED=");num(s->n->submitted);print(" TX_COMPLETED=");num(s->n->completed);print(" TX_ERRORS=");num(s->n->tx_errors);print("\r\n");
done:
 if(s){
  c=net_close(s->n);if(!e)e=c;
  if(s->symbols)BS->free(s->symbols);
  if(s->payload)BS->free(s->payload);
  if(s->gf)BS->free(s->gf);
  z(s->secret,sizeof(s->secret));BS->free(s);
 }
 timer_close();bundle_close(&b);return e;
}
typedef struct {uint8_t present[NC_K+NC_R];uint8_t received,done;} rx_block;
typedef struct {
 uint64_t cid,stamp;unsigned active,done_blocks;
 rx_block blocks[NC_BLOCKS];
 uint8_t payload[CHUNK];
 uint8_t symbols[NC_BLOCKS][(NC_K+NC_R)*NC_S];
} rx_object;
typedef struct {
 tn_net *n;tn_gf *gf;tn_manifest m;uint8_t secret[16],hash[32],disk_id[32];
 uint64_t session,tag,nonce,completed,bytes,progress_at,stamp;
 uint8_t *manifest,*bits,*raw;void *raw0,*scratch;size_t manifest_size,scratch_size;
 disk *target;rx_object *slots[NC_RX_WINDOW];unsigned started,ended;
 uint64_t recovered,duplicates,evicted,bad,primary_completed;
} client_state;
static int client_control(client_state *c,const uint8_t *dg,size_t n,ip4 from,control *msg){
 return tn_equal(from.a,server_ip.a,4)&&ctrl_parse(dg,n,c->secret,msg)&&ctrl_matches(msg,c->session,c->hash);
}
static status client_offer(client_state *c){
 uint8_t dg[TN_DATAGRAM];size_t n;ip4 from;control msg;uint64_t deadline=net_ticks+ENROLL_IDLE,next=0;
 while(net_ticks<deadline){
  if(!next||net_ticks>=next){(void)ctrl_send(c->n,server_ip,c->secret,C_HELLO,0,0,c->nonce,0,0,0);next=net_ticks+100;}
  if(net_receive(c->n,dg,&n,&from)&&tn_equal(from.a,server_ip.a,4)&&ctrl_parse(dg,n,c->secret,&msg)&&
     msg.type==C_OFFER&&msg.session&&msg.len==8&&getbe(msg.data,8)==c->nonce&&msg.arg>=128&&msg.arg<=MAX_INDEX+128ull){
   c->session=msg.session;c->manifest_size=(size_t)msg.arg;cp(c->hash,msg.hash,32);c->tag=getbe(c->hash,8);return 0;
  }
  if(net_escape())return ERR(21);
  BS->stall(1000);
 }
 return ERR(18);
}
static status client_manifest(client_state *c){
 uint8_t dg[TN_DATAGRAM],hash[32];size_t n;ip4 from;control msg;status s;
 if((s=BS->alloc(4,c->manifest_size,(void **)&c->manifest)))return s;
 for(size_t off=0;off<c->manifest_size;){
  size_t need=c->manifest_size-off;uint64_t deadline=net_ticks+1500,next=0;int received=0;
  if(need>CTRL_SEG)need=CTRL_SEG;
  while(net_ticks<deadline){
   if(!next||net_ticks>=next){(void)ctrl_send(c->n,server_ip,c->secret,C_GET_MAN,c->session,c->hash,off,0,0,0);next=net_ticks+100;}
   if(net_receive(c->n,dg,&n,&from)&&client_control(c,dg,n,from,&msg)&&msg.type==C_MAN&&msg.arg==off&&msg.len==need){
    cp(c->manifest+off,msg.data,need);received=1;break;
   }
   if(net_escape())return ERR(21);
   BS->stall(500);
  }
  if(!received)return ERR(18);
  off+=need;
 }
 tn_sha256(c->manifest,c->manifest_size,hash);
 if(!tn_equal(hash,c->hash,32)||tn_manifest_open(&c->m,c->manifest,c->manifest_size))return ERR(7);
 print("LAN_MANIFEST_VERIFIED LOGICAL=");num(c->m.bytes);print(" HASH=");hex(c->hash,32);print("\r\n");
 return 0;
}
static int has_chunk(const client_state *c,uint64_t cid){return (c->bits[cid/8]>>(cid&7))&1u;}
static status client_commit_object(client_state *c,const tn_object *o,const uint8_t *payload){
 status s;
 if(has_chunk(c,o->id))return 0;
 if(tn_object_decode(o,payload,o->stored,c->raw,CHUNK))return ERR(27);
 if((s=write_checked(c->target,c->disk_id,o->id*c->m.chunk,o->expanded,c->raw)))return s;
 c->bits[o->id/8]|=(uint8_t)(1u<<(o->id&7));c->completed++;c->bytes+=o->expanded;c->progress_at=net_ticks;
 if((c->completed%64u)==0||c->completed==c->m.count){print("LAN_COMMITTED_OBJECTS=");num(c->completed);print(" BYTES=");num(c->bytes);print("\r\n");}
 return 0;
}
static rx_object *client_slot(client_state *c,uint64_t cid){
 rx_object *r=0;for(unsigned i=0;i<NC_RX_WINDOW;i++)if(c->slots[i]->active&&c->slots[i]->cid==cid)return c->slots[i];
 for(unsigned i=0;i<NC_RX_WINDOW;i++)if(!c->slots[i]->active){r=c->slots[i];break;}
 if(!r){r=c->slots[0];for(unsigned i=1;i<NC_RX_WINDOW;i++)if(c->slots[i]->stamp<r->stamp)r=c->slots[i];c->evicted++;}
 r->active=1;r->cid=cid;r->stamp=++c->stamp;r->done_blocks=0;z(r->blocks,sizeof(r->blocks));return r;
}
static status client_datagram(client_state *c,const uint8_t *dg,size_t n,ip4 from){
 tn_packet p;tn_object o;rx_object *r;rx_block *b;unsigned k,parity,blocks;size_t bytes,off;int recovered;status s;
 if(!tn_equal(from.a,server_ip.a,4)||tn_unpack(&p,dg,n)||p.session!=c->session||p.image_tag!=c->tag||p.chunk>=c->m.count)return 0;
 if(tn_manifest_at(&c->m,p.chunk,&o)||!o.stored)return 0;
 if(has_chunk(c,p.chunk)){c->duplicates++;return 0;}
 blocks=(o.stored+NC_BLOCK-1u)/NC_BLOCK;if(p.block>=blocks||p.block>=NC_BLOCKS||p.length!=NC_S)return 0;
 off=(size_t)p.block*NC_BLOCK;bytes=o.stored-off;if(bytes>NC_BLOCK)bytes=NC_BLOCK;
 k=block_k(bytes);parity=block_r(k);if(p.k!=k||p.r!=parity||p.symbol>=k+parity)return 0;
 c->started=1;r=client_slot(c,p.chunk);b=&r->blocks[p.block];
 if(b->done||b->present[p.symbol]){c->duplicates++;return 0;}
 cp(r->symbols[p.block]+(size_t)p.symbol*NC_S,dg+TN_PACKET_HEADER,NC_S);
 b->present[p.symbol]=1;b->received++;
 if(b->received<k)return 0;
 recovered=tn_fec_recover(c->gf,k,parity,NC_S,r->symbols[p.block],b->present,c->scratch,c->scratch_size);
 if(recovered<0)return 0;
 c->recovered+=(uint64_t)recovered;cp(r->payload+off,r->symbols[p.block],bytes);b->done=1;r->done_blocks++;
 c->progress_at=net_ticks;
 if(r->done_blocks!=blocks)return 0;
 s=client_commit_object(c,&o,r->payload);r->active=0;
 if(s==ERR(27)){c->bad++;return 0;} /* integrity mismatch => request object again */
 return s;
}
static status client_transfer(client_state *c){
 uint8_t dg[TN_DATAGRAM];size_t n;ip4 from;control msg;status s;uint64_t ready_at=0,last_report=0,next_repair=0,repair_id=UINT64_MAX,scan=0;
 c->progress_at=net_ticks;
 while(c->completed<c->m.count){
  if(!c->started&&(!ready_at||net_ticks-ready_at>=100)){
   (void)ctrl_send(c->n,server_ip,c->secret,C_READY,c->session,c->hash,c->nonce,0,0,0);ready_at=net_ticks;
  }
  for(unsigned work=0;work<128&&net_receive(c->n,dg,&n,&from);work++){
   if(client_control(c,dg,n,from,&msg)&&!msg.len){
    if(msg.type==C_START)c->started=1;
    if(msg.type==C_END&&msg.arg==c->m.count){if(!c->ended)c->primary_completed=c->completed;c->started=1;c->ended=1;}
   }else if((s=client_datagram(c,dg,n,from)))return s;
  }
  if(c->ended){
   while(scan<c->m.count&&has_chunk(c,scan))scan++;
   if(scan<c->m.count){
    tn_object o;if(tn_manifest_at(&c->m,scan,&o))return ERR(7);
    if(!o.stored){if((s=client_commit_object(c,&o,0)))return s;continue;}
    if(repair_id!=scan||net_ticks>=next_repair){
     (void)ctrl_send(c->n,server_ip,c->secret,C_GET_OBJ,c->session,c->hash,scan,0,0,0);
     repair_id=scan;next_repair=net_ticks+120+(c->n->station.a[3]%17u);
    }
   }
  }
  if(net_ticks-last_report>=100){(void)ctrl_send(c->n,server_ip,c->secret,C_PROGRESS,c->session,c->hash,c->bytes,0,0,0);last_report=net_ticks;}
  if(net_ticks-c->progress_at>=NET_IDLE||net_escape())return ERR(18);
  BS->stall(100);
 }
 if(!media_still(c->target,c->disk_id)||(s=c->target->b->flush(c->target->b)))return ERR(7);
 /* Whole-target readback, keeping the control plane alive. */
 {tn_sha256_ctx h;uint8_t digest[32];tn_sha256_init(&h);last_report=0;
  for(uint64_t off=0;off<c->m.bytes;){
   size_t len=c->m.bytes-off>CHUNK?CHUNK:(size_t)(c->m.bytes-off);
   if(!media_still(c->target,c->disk_id))return ERR(13);
   if((s=readblock(c->target,off,len,c->raw)))return s;
   tn_sha256_update(&h,c->raw,len);off+=len;
   if(net_ticks-last_report>=100){
    (void)ctrl_send(c->n,server_ip,c->secret,C_PROGRESS,c->session,c->hash,c->bytes+off,0,0,0);last_report=net_ticks;
   }
   for(unsigned work=0;work<64&&net_receive(c->n,dg,&n,&from);work++){}
  }
  tn_sha256_final(&h,digest);if(!tn_equal(digest,c->m.source,32))return ERR(7);
 }
 {uint64_t deadline=net_ticks+NET_IDLE,next=0;int ack=0;
  while(net_ticks<deadline){
   if(!next||net_ticks>=next){(void)ctrl_send(c->n,server_ip,c->secret,C_DONE,c->session,c->hash,c->m.count,0,0,0);next=net_ticks+100;}
   if(net_receive(c->n,dg,&n,&from)&&client_control(c,dg,n,from,&msg)&&msg.type==C_ACK&&msg.arg==c->m.count&&!msg.len){ack=1;break;}
   if(net_escape())return ERR(21);
   BS->stall(1000);
  }
  if(!ack)return ERR(18);
  for(unsigned j=0;j<4;j++){(void)ctrl_send(c->n,server_ip,c->secret,C_RECEIPT,c->session,c->hash,c->m.count,0,0,0);BS->stall(25000);}
  if((s=net_drain_tx(c->n)))return s;
 }
 print("LAN_CLIENT_COMMITTED SHA256=");hex(c->m.source,32);print(" PRIMARY_OBJECTS=");num(c->primary_completed);
 print(" FEC_RECOVERED=");num(c->recovered);print(" DUPLICATE=");num(c->duplicates);
 print(" EVICTED=");num(c->evicted);print(" BAD_OBJECTS=");num(c->bad);print("\r\n");
 return 0;
}
static status lan_client(void){
 client_state *c=0;status s=ERR(21),close_status;int host,di;size_t align;
 host=choice("UNIQUE CLIENT HOST NUMBER (2-254): ",255);if(host<2)return ERR(21);
 if((s=BS->alloc(4,sizeof(*c),(void **)&c)))return s;
 z(c,sizeof(*c));
 if(!read_secret(c->secret)){s=ERR(21);goto done;}
 c->nonce=make_nonce();if(!c->nonce){s=ERR(7);goto done;}
 if((s=timer_open())||(s=net_open(&c->n,(unsigned)host,0,1))||(s=client_offer(c))||(s=client_manifest(c)))goto done;
 di=browser(0);if(di<0){s=ERR(21);goto done;}
 c->target=&disks[di];
 if(!confirm_disk(c->target,&c->m,0,c->disk_id)){s=ERR(15);goto done;}
 align=c->target->align>4096?c->target->align:4096;
 c->scratch_size=tn_fec_scratch(NC_R,NC_S);
 if((s=BS->alloc(4,sizeof(tn_gf),(void **)&c->gf))||
    (s=BS->alloc(4,(size_t)((c->m.count+7)/8),(void **)&c->bits))||
    (s=BS->alloc(4,CHUNK+align,&c->raw0))||
    (s=BS->alloc(4,c->scratch_size,&c->scratch)))goto done;
 c->raw=(uint8_t *)(((uintptr_t)c->raw0+align-1)&~(uintptr_t)(align-1));z(c->bits,(size_t)((c->m.count+7)/8));
 for(unsigned i=0;i<NC_RX_WINDOW;i++){if((s=BS->alloc(4,sizeof(rx_object),(void **)&c->slots[i])))goto done;c->slots[i]->active=0;}
 tn_gf_init(c->gf);print("LAN_CLIENT_READY\r\n");s=client_transfer(c);
done:
 close_status=net_close(c->n);if(!s)s=close_status;timer_close();
 for(unsigned i=0;i<NC_RX_WINDOW;i++)if(c->slots[i])BS->free(c->slots[i]);
 if(c->scratch)BS->free(c->scratch);
 if(c->raw0)BS->free(c->raw0);
 if(c->bits)BS->free(c->bits);
 if(c->gf)BS->free(c->gf);
 if(c->manifest)BS->free(c->manifest);
 z(c->secret,sizeof(c->secret));BS->free(c);
 return s;
}
