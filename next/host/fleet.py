"""Deterministic transport experiment. Real C FEC and object validation; virtual delivery clock.
No physical devices, no production network traffic."""
from __future__ import annotations
import argparse, hashlib, json, math, random, tempfile, time, os
from pathlib import Path
from .image import Image, capture, sync, filehash
from .native import encode_fec, recover, decode
K=64; S=1400; R=24
class Peer:
    def __init__(self,i,path):
        self.i=i;self.path=path;self.f=path.open("x+b");self.done=set();self.deferred=set()
        self.primary_done=0;self.recovered=0;self.isolated=False;self.loss_ewma=0.0;self.restarts=0;self.state="AUTHORIZED"
    def commit(self,im,cid,stored):
        data=im.native.decode(cid,stored)
        self.f.seek(cid*im.chunk);self.f.write(data);self.done.add(cid);self.state="RECEIVING"
    def restart(self,im):
        sync(self.f);self.f.close();self.f=self.path.open("r+b");self.restarts+=1
        # Never trust remembered ACK after reset. Revalidate every completed object.
        valid=set()
        for cid in self.done:
            self.f.seek(cid*im.chunk);data=self.f.read(im.entries[cid][4])
            if hashlib.sha256(data).digest()==im.entries[cid][6]:valid.add(cid)
            else:self.deferred.add(cid)
        self.done=valid
    def finish(self,im):
        if len(self.done)!=len(im.entries):raise AssertionError("incomplete")
        self.f.truncate(im.total);sync(self.f);self.f.close();self.state="FLUSHED"
        if filehash(self.path)!=im.source:raise AssertionError("physical-file readback")
        self.state="VERIFIED" # actual identity staging isn't simulated as a successful OS rename
class Metrics:
    def __init__(self):self.data=0;self.initial_parity=0;self.shared=0;self.unicast=0;self.feedback=0;self.suppressed=0;self.duplicate=0;self.deferred=0;self.fec_recovered=0;self.blocks=0;self.samples=[]
    def result(self):return dict(vars(self),wire_payload_bytes=(self.data+self.initial_parity+self.shared+self.unicast)*S)
def transfer(im,root,clients=28,loss=.015,seed=343,burst=False,slow=True,disconnect=True):
    rng=random.Random(seed);root.mkdir();peers=[Peer(i,root/f"peer-{i:03}.disk") for i in range(clients)]
    metrics=Metrics();parity=4
    for cid,e in enumerate(im.entries):
        raw=im.stored(cid)
        active=[]
        for p in peers:
            if not raw: # manifest authenticates zero objects, no data symbols required
                p.commit(im,cid,b"");p.primary_done+=1;continue
            if disconnect and p.i==clients-1 and 1<=cid<=3:
                p.deferred.add(cid);metrics.deferred+=1;continue
            if p.isolated:
                p.deferred.add(cid);metrics.deferred+=1;continue
            active.append(p)
        if not raw:continue
        parts={p.i:bytearray() for p in active};failed=set();loss_samples={p.i:[0,0] for p in active}
        stripes=[]
        for block_id,off in enumerate(range(0,len(raw),K*S)):
            data=raw[off:off+K*S].ljust(K*S,b"\0");fec=encode_fec(data,K,R,S)
            symbols=[data[i*S:(i+1)*S] for i in range(K)]+[fec[i*S:(i+1)*S] for i in range(R)]
            stripes.append(symbols)
        # Four-way interleave. Shared burst is indexed by physical send order.
        for base in range(0,len(stripes),4):
            group=stripes[base:base+4]
            states=[{p.i:[None]*(K+R) for p in active if p.i not in failed} for _ in group]
            for sid in range(K+parity):
                for b,symbols in enumerate(group):
                    physical=sid*len(group)+b
                    drop_all=burst and base%12==0 and 7<=physical<19
                    for p in active:
                        if p.i in failed:continue
                        rate=.22 if slow and p.i==clients-1 else loss
                        ls=loss_samples[p.i];ls[1]+=1
                        if drop_all or rng.random()<rate:ls[0]+=1;continue
                        states[b][p.i][sid]=symbols[sid]
                        if rng.random()<.01:metrics.duplicate+=1 # identical duplicate never contributes rank
            metrics.data+=K*len(group);metrics.initial_parity+=parity*len(group);metrics.blocks+=len(group)
            for b,symbols in enumerate(group):
                ss=states[b]
                before={i:sum(s is not None for s in a) for i,a in ss.items()}
                need={i:K-v for i,v in before.items() if v<K}
                metrics.fec_recovered+=sum(1 for i,a in ss.items() if i not in need and any(x is None for x in a[:K]))
                # one bounded aggregate repair cycle at a time. Reports carry rank deficit, never packet NACK storms.
                next_parity=K+parity
                for _ in range(3):
                    if not need:break
                    metrics.feedback+=len(need)
                    maxdef=max(need.values())
                    room=K+R-next_parity
                    # shared parity can serve different erasures with the same symbols
                    shared=min(room,maxdef+1) if len(need)>1 else 0
                    if shared:
                        metrics.suppressed+=max(0,sum(need.values())-shared)
                        for sid in range(next_parity,next_parity+shared):
                            metrics.shared+=1
                            for i in need:
                                if rng.random()>=loss:ss[i][sid]=symbols[sid]
                        next_parity+=shared
                    else:
                        for i,d in need.items():
                            # unicast targeted source symbols, including original packet loss.
                            for sid in [j for j in range(K) if ss[i][j] is None][:d+1]:
                                metrics.unicast+=1
                                if rng.random()>=loss:ss[i][sid]=symbols[sid]
                    need={i:K-sum(x is not None for x in a) for i,a in ss.items() if sum(x is not None for x in a)<K}
                for i,a in ss.items():
                    if i in failed:continue
                    result=recover(a,K,R,S)
                    if result is None:failed.add(i)
                    else:parts[i].extend(result)
        for p in active:
            if p.i in failed:
                p.deferred.add(cid);metrics.deferred+=1
            else:p.commit(im,cid,bytes(parts[p.i][:len(raw)]));p.primary_done+=1
        # Learn measured *first transmission* loss, not NACK count. Exclude admitted slow peer.
        rates=sorted(a/b for i,(a,b) in loss_samples.items() if b>=256)
        if rates:
            median=rates[len(rates)//2]
            for p in active:
                a,b=loss_samples[p.i]
                if b>=256:
                    p.loss_ewma=a/b
                    if p.loss_ewma>max(.10,median+.08):
                        p.isolated=True
            rates=sorted(a/b for i,(a,b) in loss_samples.items() if b>=256 and not peers[i].isolated)
        if rates:
            observed=rates[min(len(rates)-1,int(len(rates)*.9))]
            desired=max(2,min(16,math.ceil(K*observed+3*math.sqrt(K*observed*(1-observed)))))
            parity=max(parity-2,min(parity+4,desired))
            metrics.samples.append({"chunk":cid,"p90_loss":observed,"next_parity":parity})
        if disconnect and cid==3:
            peers[-1].restart(im)
    primary=[p.primary_done for p in peers]
    # Catch-up requests arbitrary objects from indexed storage rather than a rolling sequence cache.
    # Transfer through actual FEC reconstruction; retry loss is simulated, bounded with explicit failure.
    for p in peers:
        for cid in sorted(set(range(len(im.entries)))-p.done):
            raw=im.stored(cid);out=bytearray()
            for off in range(0,len(raw),K*S):
                data=raw[off:off+K*S].ljust(K*S,b"\0");fec=encode_fec(data,K,R,S)
                symbols=[data[i*S:(i+1)*S] for i in range(K)]+[fec[i*S:(i+1)*S] for i in range(R)]
                rxs=[None]*(K+R)
                for attempt in range(8):
                    for i in range(K+R):
                        if rxs[i] is None:
                            metrics.unicast+=1
                            if rng.random()>=loss:rxs[i]=symbols[i]
                            if sum(x is not None for x in rxs)>=K:break
                    if sum(x is not None for x in rxs)>=K:break
                decoded=recover(rxs,K,R,S)
                if decoded is None:raise RuntimeError("bounded catchup failed")
                out.extend(decoded)
            p.commit(im,cid,bytes(out[:len(raw)]))
        p.finish(im)
    return {"clients":clients,"verified":sum(p.state=="VERIFIED" for p in peers),"primary_min":min(primary),"primary_max":max(primary),
            "primary_healthy":primary[:-1] if slow else primary,"slow_primary":primary[-1],"restarts":sum(p.restarts for p in peers),
            "source_sha256":im.source.hex(),"metrics":metrics.result()}
def fixture(p,n=8,chunk=1024**2):
    rng=random.Random(42)
    with p.open("wb") as f:
        for i in range(n):
            if i%4==0:f.write(bytes(chunk))
            elif i%4==1:f.write(rng.randbytes(chunk))
            elif i%4==2:f.write((b"TITAN indexed imaging\x00"*chunk)[:chunk])
            else:
                d=bytearray(chunk);d[512:1024]=rng.randbytes(512);f.write(d)
def main():
    ap=argparse.ArgumentParser();ap.add_argument("--clients",type=int,default=28);ap.add_argument("--loss",type=float,default=.015);ap.add_argument("--burst",action="store_true");ap.add_argument("--clean",action="store_true");ap.add_argument("--output")
    a=ap.parse_args()
    if not 1<=a.clients<=128 or not 0<=a.loss<=.25:ap.error("invalid clients/loss")
    with tempfile.TemporaryDirectory() as t:
        root=Path(t);src=root/"source.disk";fixture(src);im=capture(src,root/"image")
        start=time.perf_counter();r=transfer(im,root/"dest",a.clients,a.loss,burst=a.burst,slow=not a.clean,disconnect=not a.clean);r["elapsed_host_seconds"]=time.perf_counter()-start;r["image"]=im.stats()
        result=json.dumps(r,indent=2);print(result)
        if a.output:Path(a.output).write_text(result+"\n")
if __name__=="__main__":main()
