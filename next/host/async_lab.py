"""Fanned-out UDP with independent receiver workers and durable target jobs.
Host-local synthetic laboratory only. The primary sender never waits for an
individual datagram receipt. Repair is a separate, bounded post-primary phase.
"""
from collections import OrderedDict
import argparse, json, math, random, socket, tempfile, threading, time
from pathlib import Path
from .image import capture, filehash
from .native import Receiver, encode_fec, packet, parse
from .receiver import DurableReceiver

K,R,S=32,8,1400
WINDOW=2
GROUP="239.255.42.21"
IP="127.0.0.1"

class Worker:
    def __init__(self,i,sock,im,root,tag,stop):
        self.i=i;self.sock=sock;self.im=im;self.root=root;self.tag=tag;self.stop=stop
        self.ready=threading.Event();self.active=OrderedDict();self.error=None;self.primary=0;self.rx=0;self.erased=0;self.peak=0
    def run(self):
        try:
            with DurableReceiver(self.root,self.im,create=True) as target:
                for i,e in enumerate(self.im.entries):
                    if e[5]==0:target.put(i,b"")
                self.ready.set()
                while True:
                    try:dg,_=self.sock.recvfrom(2048)
                    except socket.timeout:
                        if self.stop.is_set():break
                        continue
                    self.rx+=1
                    try:h,_=parse(dg)
                    except ValueError:continue
                    if h.session!=17 or h.image_tag!=self.tag or h.chunk>=len(self.im.entries) or h.k!=K or h.r!=R or h.length!=S:continue
                    cid=h.chunk;stored=self.im.entries[cid][5];blocks=math.ceil(stored/(K*S))
                    if cid in target.done or h.block>=blocks:continue
                    if (self.i==27 and cid in (1,2,3)) or (h.symbol+self.i*7+h.block)%10==0:
                        self.erased+=1;continue
                    if cid not in self.active:
                        if len(self.active)==WINDOW:self.active.popitem(last=False)
                        self.active[cid]=({}, {})
                        self.peak=max(self.peak,len(self.active))
                    partial,complete=self.active[cid]
                    if h.block in complete:continue
                    if h.block not in partial:partial[h.block]=Receiver(17,self.tag,cid,h.block,K,R,S)
                    x=partial[h.block]
                    if x.offer(dg)<0:continue
                    if x.rx.received>=K:
                        result=x.finish()
                        if result is not None:complete[h.block]=result;del partial[h.block]
                    if len(complete)==blocks:
                        target.put(cid,b"".join(complete[b] for b in range(blocks))[:stored])
                        del self.active[cid]
                self.primary=len(target.done)
        except BaseException as e:self.error=e
        finally:self.ready.set();self.sock.close()

def run(root,clients=28,pace=.003):
    if clients!=28:raise ValueError("this test uses a fixed 28-peer fault schedule")
    rng=random.Random(343);src=root/"source.disk";ch=65536
    src.write_bytes(bytes(ch)+rng.randbytes(ch)+b"ABCD"*(ch//4)+
                    rng.randbytes(512)+bytes(ch-512)+rng.randbytes(ch)+bytes(ch))
    im=capture(src,root/"image",chunk=ch,part_limit=2*ch)
    tag=int.from_bytes(im.manifest_hash[:8],"big");stop=threading.Event()
    workers=[];threads=[];sockets=[];port=0;sends=0;repairs=0
    tx=socket.socket(socket.AF_INET,socket.SOCK_DGRAM)
    tx.setsockopt(socket.IPPROTO_IP,socket.IP_MULTICAST_IF,socket.inet_aton(IP))
    tx.setsockopt(socket.IPPROTO_IP,socket.IP_MULTICAST_TTL,0)
    tx.setsockopt(socket.IPPROTO_IP,socket.IP_MULTICAST_LOOP,1)
    def packets(cid,bid,data):
        data=data.ljust(K*S,b"\0");symbols=data+encode_fec(data,K,R,S)
        return [packet(17,tag,cid,bid,j,K,R,symbols[j*S:(j+1)*S]) for j in range(K+R)]
    start=time.monotonic()
    try:
        for i in range(clients):
            s=socket.socket(socket.AF_INET,socket.SOCK_DGRAM);sockets.append(s)
            s.setsockopt(socket.SOL_SOCKET,socket.SO_REUSEADDR,1)
            s.setsockopt(socket.SOL_SOCKET,socket.SO_RCVBUF,1024*1024)
            s.bind(("",port));port=s.getsockname()[1]
            s.setsockopt(socket.IPPROTO_IP,socket.IP_ADD_MEMBERSHIP,socket.inet_aton(GROUP)+socket.inet_aton(IP))
            s.settimeout(.15);w=Worker(i,s,im,root/f"job-{i}",tag,stop);workers.append(w)
        for w in workers:
            t=threading.Thread(target=w.run,daemon=True);t.start();threads.append(t)
        for w in workers:
            if not w.ready.wait(5) or w.error:raise RuntimeError("receiver admission failed")
        # No per-datagram barrier. Each socket reader and its writes are independent.
        for cid in range(len(im.entries)):
            data=im.stored(cid)
            for bid,off in enumerate(range(0,len(data),K*S)):
                for dg in packets(cid,bid,data[off:off+K*S]):
                    tx.sendto(dg,(GROUP,port));sends+=1
                    if pace:time.sleep(pace)
        stop.set()
        for t in threads:t.join(5)
        if any(t.is_alive() for t in threads):raise TimeoutError("receiver drain")
        if any(w.error for w in workers):raise RuntimeError([repr(w.error) for w in workers if w.error])
        primary=[w.primary for w in workers]
        # Reopen each durable job from disk. Only missing objects enter repair.
        for w in workers:
            with DurableReceiver(w.root,im) as target:
                with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as rx:
                    rx.bind((IP,0));rx.settimeout(1)
                    for cid in target.missing():
                        data=im.stored(cid);accum=bytearray()
                        for bid,off in enumerate(range(0,len(data),K*S)):
                            p=packets(cid,bid,data[off:off+K*S])
                            x=Receiver(17,tag,cid,bid,K,R,S)
                            for dg in p[:K]:
                                tx.sendto(dg,rx.getsockname());repairs+=1
                                got,_=rx.recvfrom(2048)
                                assert x.offer(got)==1
                            recovered=x.finish()
                            if recovered is None:raise RuntimeError("bounded repair failed")
                            accum.extend(recovered)
                        target.put(cid,bytes(accum[:len(data)]))
                target.finish()
            assert filehash(w.root/"target.disk")==im.source
        return {"clients":clients,"verified":clients,"healthy_primary_complete":sum(n==len(im.entries) for n in primary[:-1]),
                "slow_primary":primary[-1],"primary":primary,"multicast_sent":sends,
                "socket_receives":sum(w.rx for w in workers),"injected_erasures":sum(w.erased for w in workers),
                "unicast_repair_sent":repairs,"max_object_window":max(w.peak for w in workers),
                "logical_bytes":im.total,"source_sha256":im.source.hex(),"seconds":time.monotonic()-start,
                "scope":"localhost independent receive workers; post-primary repair; synthetic files; not physical line rate"}
    finally:
        stop.set()
        for t in threads:t.join(1)
        for s in sockets:s.close()
        tx.close()

if __name__=="__main__":
    p=argparse.ArgumentParser();p.add_argument("--output",type=Path);a=p.parse_args()
    with tempfile.TemporaryDirectory() as t:result=run(Path(t))
    report=json.dumps(result,indent=2);print(report)
    if a.output:a.output.write_text(report+"\n")
