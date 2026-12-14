/* UEFI UDP4 transport adapter, isolated IPv4 LAN. Callback work is bounded
 * to completion publication. Every TX buffer remains owned until completion.
 * No boot service or protocol calls from the callback. */
#ifndef TN_UDP_EFI_H
#define TN_UDP_EFI_H
#define TN_PORT 9434u
#define TN_TX_SLOTS 32u
#define TN_RX_SLOTS 64u
#define TN_DATAGRAM 1450u
static const guid G_UDP_SB={0x83f01464,0x99bd,0x45e5,{0xb3,0x83,0xaf,0x63,0x05,0xd8,0xe9,0xe6}};
static const guid G_UDP={0x3ad9df29,0x4501,0x478d,{0xb1,0xf8,0x7f,0x7f,0xe7,0x0e,0x50,0xf3}};
typedef struct {uint8_t a[4];} ip4;
typedef struct {ip4 src;uint16_t sport;ip4 dst;uint16_t dport;} udp_session;
typedef struct {uint32_t len;uint32_t pad;void *buf;} udp_fragment;
typedef struct {udp_session *session;ip4 *gateway;uint32_t len,count;udp_fragment frag[1];} udp_tx;
typedef struct {uint8_t time[16];void *recycle;udp_session session;uint32_t len,count;udp_fragment frag[1];} udp_rx;
typedef struct {void *event;status result;union{udp_rx *rx;udp_tx *tx;} packet;} udp_token;
typedef struct {
 uint8_t broadcast,promiscuous,any_port,duplicate,tos,ttl,no_fragment,pad;
 uint32_t receive_timeout,transmit_timeout;
 uint8_t default_address;ip4 station,mask;uint8_t pad2;uint16_t station_port;
 ip4 remote;uint16_t remote_port;uint16_t pad3;
} udp_config;
typedef struct udp4 udp4;
struct udp4 {
 void *mode;
 status(EFIAPI *configure)(udp4 *,udp_config *);
 status(EFIAPI *groups)(udp4 *,uint8_t,ip4 *);
 void *routes;
 status(EFIAPI *transmit)(udp4 *,udp_token *);
 status(EFIAPI *receive)(udp4 *,udp_token *);
 status(EFIAPI *cancel)(udp4 *,udp_token *);
 status(EFIAPI *poll)(udp4 *);
};
typedef struct binding binding;
struct binding {status(EFIAPI *create)(binding *,handle *);status(EFIAPI *destroy)(binding *,handle);};
_Static_assert(sizeof(udp_config)==36&&offsetof(udp_config,station_port)==26,"UDP4 config ABI");
_Static_assert(sizeof(udp_session)==12&&offsetof(udp_tx,frag)==24&&offsetof(udp_rx,frag)==48,"UDP4 data ABI");
_Static_assert(sizeof(udp_token)==24,"UDP4 token ABI");
typedef struct {udp_token token;volatile uint32_t done;unsigned active;udp_tx tx;udp_session session;uint8_t data[TN_DATAGRAM];} txslot;
typedef struct {udp_token token;volatile uint32_t done;unsigned active;} rxslot;
typedef struct {
 binding *sb;handle child;udp4 *u;ip4 station;
 txslot tx[TN_TX_SLOTS];rxslot rx[TN_RX_SLOTS];
 unsigned rx_cursor,pace_us,configured;
 uint64_t submitted,completed,tx_errors,rx_packets,rx_errors;
} tn_net;
static const ip4 group={{239,255,42,21}};
static const ip4 server_ip={{192,168,10,1}};
static volatile uint64_t net_ticks;
static void *net_timer;
static void EFIAPI net_notify(void *event,void *ctx){(void)event;*(volatile uint32_t *)ctx=1;}
static void EFIAPI net_tick(void *event,void *ctx){(void)event;(void)ctx;net_ticks++;}
static status timer_open(void){
 status s;net_ticks=0;net_timer=0;
 s=BS->create_event(0x80000200u,8u,net_tick,0,&net_timer);
 if(s)return s;
 s=BS->set_timer(net_timer,1u,100000ull); /* 10ms */
 if(s){BS->close_event(net_timer);net_timer=0;}
 return s;
}
static void timer_close(void){if(net_timer){BS->set_timer(net_timer,0,0);BS->close_event(net_timer);net_timer=0;}}
static int is_lab_peer(ip4 ip){return ip.a[0]==192&&ip.a[1]==168&&ip.a[2]==10&&ip.a[3]>=2&&ip.a[3]<=254;}
static int net_escape(void){
 key k;return !ST->in->read(ST->in,&k)&&k.scan==0x17;
}
static void connect_network(void){
 handle *h=0;size_t count=0;
 if(BS->locate_handles(2,&G_PCI,0,&count,&h))return;
 for(size_t i=0;i<count;i++){pci_io *p=0;uint8_t c[3];
  if(!BS->protocol(h[i],&G_PCI,(void **)&p)&&!p->pci_read(p,0,9,3,c)&&c[2]==2)
   (void)BS->connect(h[i],0,0,1);
 }
 BS->free(h);
}
static void net_reap(tn_net *n){
 (void)n->u->poll(n->u);
 for(unsigned i=0;i<TN_TX_SLOTS;i++){
  txslot *t=&n->tx[i];
  if(t->active&&t->done){t->active=0;t->done=0;if(t->token.result)n->tx_errors++;else n->completed++;}
 }
}
static status arm(tn_net *n,rxslot *r){
 status s;if(r->active)return 0;
 r->done=0;r->token.result=NOT_READY;r->token.packet.rx=0;
 s=n->u->receive(n->u,&r->token);
 if(!s)r->active=1;
 return s;
}
static int net_receive(tn_net *n,uint8_t *out,size_t *length,ip4 *from){
 net_reap(n);
 for(unsigned j=0;j<TN_RX_SLOTS;j++){
  unsigned i=(n->rx_cursor+j)%TN_RX_SLOTS;rxslot *r=&n->rx[i];udp_rx *p;size_t pos=0;int ok=0;
  if(!r->active){if(arm(n,r))n->rx_errors++;continue;}
  if(!r->done)continue;
  p=r->token.packet.rx;r->active=0;r->done=0;
  if(!r->token.result&&p&&p->len<=TN_DATAGRAM&&p->len&&p->count<=256&&p->session.sport==TN_PORT){
   ok=1;
   for(unsigned f=0;f<p->count;f++){
    size_t len=p->frag[f].len;
    if(!p->frag[f].buf||len>p->len-pos){ok=0;break;}
    cp(out+pos,p->frag[f].buf,len);pos+=len;
   }
   if(pos!=p->len)ok=0;
   if(ok){*from=p->session.src;*length=pos;n->rx_packets++;}
  }
  if(p&&p->recycle)(void)BS->signal(p->recycle);
  r->token.packet.rx=0;
  if(arm(n,r))n->rx_errors++;
  n->rx_cursor=(i+1)%TN_RX_SLOTS;
  if(ok)return 1;
  n->rx_errors++;
 }
 return 0;
}
static status net_send(tn_net *n,ip4 to,const uint8_t *data,size_t len){
 uint64_t deadline=net_ticks+300;unsigned spins=0;status s;
 if(!len||len>TN_DATAGRAM)return ERR(2);
 while(net_ticks<deadline&&spins++<50000u){
  net_reap(n);
  for(unsigned i=0;i<TN_TX_SLOTS;i++){
   txslot *t=&n->tx[i];if(t->active)continue;
   cp(t->data,data,len);t->session.src=n->station;t->session.sport=TN_PORT;t->session.dst=to;t->session.dport=TN_PORT;
   t->tx.session=&t->session;t->tx.gateway=0;t->tx.len=(uint32_t)len;t->tx.count=1;t->tx.frag[0].len=(uint32_t)len;t->tx.frag[0].buf=t->data;
   t->token.packet.tx=&t->tx;t->token.result=NOT_READY;t->done=0;
   s=n->u->transmit(n->u,&t->token);
   if(!s){t->active=1;n->submitted++;if(n->pace_us)BS->stall(n->pace_us);return 0;}
   if(s!=NOT_READY&&s!=ERR(9)){n->tx_errors++;return s;}
  }
  BS->stall(100);
 }
 n->tx_errors++;return ERR(18);
}
static status net_drain_tx(tn_net *n){
 uint64_t deadline=net_ticks+500;unsigned spins=0;
 for(;;){
  unsigned active=0;net_reap(n);
  for(unsigned i=0;i<TN_TX_SLOTS;i++)active+=n->tx[i].active;
  if(!active)return 0;
  if(net_ticks>=deadline||spins++>100000u)return ERR(18);
  BS->stall(100);
 }
}
/* On a firmware teardown failure keep buffers/events alive; never reclaim
 * memory that may still be referenced by a protocol token. */
static status net_close(tn_net *n){
 status s=0;if(!n)return 0;
 if(n->configured&&n->u){
  (void)n->u->cancel(n->u,0);net_reap(n);
  for(unsigned i=0;i<TN_RX_SLOTS;i++)if(n->rx[i].done&&n->rx[i].token.packet.rx){
   udp_rx *p=n->rx[i].token.packet.rx;if(p->recycle)(void)BS->signal(p->recycle);n->rx[i].token.packet.rx=0;
  }
  s=n->u->configure(n->u,0);
  if(s){print("UDP_TEARDOWN_UNSAFE: retained buffers\r\n");return s;}
 }
 if(n->child&&n->sb){s=n->sb->destroy(n->sb,n->child);if(s){print("UDP_CHILD_TEARDOWN_UNSAFE\r\n");return s;}}
 for(unsigned i=0;i<TN_TX_SLOTS;i++)if(n->tx[i].token.event)BS->close_event(n->tx[i].token.event);
 for(unsigned i=0;i<TN_RX_SLOTS;i++)if(n->rx[i].token.event)BS->close_event(n->rx[i].token.event);
 BS->free(n);return 0;
}
static status net_open(tn_net **out,unsigned host,unsigned pace,int receiver){
 handle *h=0;size_t count=0;int pick=0;status s;tn_net *n=0;udp_config c;
 *out=0;
 if(host<1||host>254)return ERR(2);
 connect_network();
 s=BS->locate_handles(2,&G_UDP_SB,0,&count,&h);if(s)return s;
 if(!count||count>64){BS->free(h);return ERR(14);}
 for(size_t i=0;i<count;i++){
  const uint8_t *p=0;uint8_t id[32];size_t sz;
  print("NIC [");num(i);print("] ");
  if(!BS->protocol(h[i],&G_PATH,(void **)&p)&&(sz=pathlen(p))){tn_sha256(p,sz,id);print("PATH_ID=");hex(id,8);}
  print("\r\n");
 }
 if(count>1){pick=choice("NIC INDEX: ",(unsigned)count);if(pick<0){BS->free(h);return ERR(21);}}
 if((s=BS->alloc(4,sizeof(*n),(void **)&n))){BS->free(h);return s;}
 z(n,sizeof(*n));n->pace_us=pace;n->station=server_ip;n->station.a[3]=(uint8_t)host;
 s=BS->protocol(h[pick],&G_UDP_SB,(void **)&n->sb);BS->free(h);
 if(s)goto bad;
 if((s=n->sb->create(n->sb,&n->child))||(s=BS->protocol(n->child,&G_UDP,(void **)&n->u)))goto bad;
 z(&c,sizeof(c));c.station=n->station;c.mask.a[0]=c.mask.a[1]=c.mask.a[2]=255;c.station_port=TN_PORT;
 c.ttl=1;c.no_fragment=1;c.transmit_timeout=1000000u;
 s=n->u->configure(n->u,&c);if(s)goto bad;n->configured=1;
 if(receiver){ip4 g=group;if((s=n->u->groups(n->u,1,&g)))goto bad;}
 for(unsigned i=0;i<TN_TX_SLOTS;i++)if((s=BS->create_event(0x200u,8u,net_notify,(void *)&n->tx[i].done,&n->tx[i].token.event)))goto bad;
 for(unsigned i=0;i<TN_RX_SLOTS;i++){
  if((s=BS->create_event(0x200u,8u,net_notify,(void *)&n->rx[i].done,&n->rx[i].token.event)))goto bad;
  if((s=arm(n,&n->rx[i])))goto bad;
 }
 print("UDP4_READY 192.168.10.");num(host);print(" PORT=");num(TN_PORT);print("\r\n");
 *out=n;return 0;
bad:
 (void)net_close(n);return s;
}
#endif
