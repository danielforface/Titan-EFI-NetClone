"""End-to-end localhost image deployment using real multicast and repair UDP sockets.
The loss schedule is controlled; the manifest is provisioned locally and trusted.
"""
import argparse, hashlib, json, random, socket, tempfile, time
from pathlib import Path
from .image import capture, sync, filehash
from .native import NativeManifest, Receiver, encode_fec, packet

def run(root, clients=28):
    rng=random.Random(343); ip="127.0.0.1"; group="239.255.42.20"
    source=root/"source.disk"; ch=65536
    source.write_bytes(bytes(ch)+rng.randbytes(ch)+b"ABCD"*(ch//4)+
                       rng.randbytes(512)+bytes(ch-512)+rng.randbytes(ch)+bytes(ch))
    im=capture(source,root/"image",chunk=ch,part_limit=2*ch)
    manifest=(im.root/"manifest.tix").read_bytes()
    native=[NativeManifest(manifest) for _ in range(clients)]
    paths=[root/f"target-{i}.disk" for i in range(clients)]
    files=[]; multicast=[]; unicast=[]; tx=socket.socket(socket.AF_INET,socket.SOCK_DGRAM)
    tx.setsockopt(socket.IPPROTO_IP,socket.IP_MULTICAST_IF,socket.inet_aton(ip))
    tx.setsockopt(socket.IPPROTO_IP,socket.IP_MULTICAST_TTL,0)
    tx.setsockopt(socket.IPPROTO_IP,socket.IP_MULTICAST_LOOP,1)
    port=0; k=32;r=8;slen=1400; session=343;tag=int.from_bytes(im.manifest_hash[:8],"big")
    m={"clients":clients,"multicast_sent":0,"multicast_received":0,"unicast_sent":0,"injected_erasures":0}
    done=[set() for _ in range(clients)];start=time.perf_counter()
    def commit(i,cid,stored):
        data=native[i].decode(cid,stored)
        files[i].seek(cid*ch);files[i].write(data);done[i].add(cid)
    def stripe(cid,bid,raw):
        raw=raw.ljust(k*slen,b"\0");a=raw+encode_fec(raw,k,r,slen)
        return [packet(session,tag,cid,bid,j,k,r,a[j*slen:(j+1)*slen]) for j in range(k+r)]
    try:
        for p in paths:files.append(p.open("xb"))
        for i in range(clients):
            sock=socket.socket(socket.AF_INET,socket.SOCK_DGRAM);multicast.append(sock)
            sock.setsockopt(socket.SOL_SOCKET,socket.SO_REUSEADDR,1);sock.bind(("",port));port=sock.getsockname()[1]
            sock.setsockopt(socket.IPPROTO_IP,socket.IP_ADD_MEMBERSHIP,socket.inet_aton(group)+socket.inet_aton(ip));sock.settimeout(2)
            u=socket.socket(socket.AF_INET,socket.SOCK_DGRAM);unicast.append(u);u.bind((ip,0));u.settimeout(2)
        for cid,e in enumerate(im.entries):
            stored=im.stored(cid)
            if not stored:
                for i in range(clients):commit(i,cid,b"")
                continue
            accum=[bytearray() for _ in files]
            for bid,off in enumerate(range(0,len(stored),k*slen)):
                packets=stripe(cid,bid,stored[off:off+k*slen])
                rx=[Receiver(session,tag,cid,bid,k,r,slen) for _ in files]
                erasures=[set(rng.sample(range(k+r),6)) for _ in files]
                for sid,dg in enumerate(packets):
                    tx.sendto(dg,(group,port));m["multicast_sent"]+=1
                    for i,sock in enumerate(multicast):
                        b,_=sock.recvfrom(2048);m["multicast_received"]+=1
                        if (i==clients-1 and cid in (1,2,3)) or sid in erasures[i]:
                            m["injected_erasures"]+=1;continue
                        assert rx[i].offer(b)==1
                for i,x in enumerate(rx):
                    result=x.finish()
                    if result is not None:accum[i].extend(result)
            for i,result in enumerate(accum):
                if len(result)>=len(stored):commit(i,cid,bytes(result[:len(stored)]))
        m["healthy_primary_complete"]=sum(len(d)==len(im.entries) for d in done[:-1])
        m["slow_primary_chunks"]=len(done[-1])
        assert m["healthy_primary_complete"]==clients-1 and m["slow_primary_chunks"]<len(im.entries)
        # Send only missing objects to the last peer. UDP socket delivery is real.
        for i,d in enumerate(done):
            for cid in sorted(set(range(len(im.entries)))-d):
                stored=im.stored(cid);accum=bytearray()
                for bid,off in enumerate(range(0,len(stored),k*slen)):
                    rx=Receiver(session,tag,cid,bid,k,r,slen)
                    for dg in stripe(cid,bid,stored[off:off+k*slen])[:k]:
                        tx.sendto(dg,unicast[i].getsockname());m["unicast_sent"]+=1
                        b,_=unicast[i].recvfrom(2048);assert rx.offer(b)==1
                    result=rx.finish();assert result is not None;accum.extend(result)
                commit(i,cid,bytes(accum[:len(stored)]))
        for f in files:sync(f);f.close()
        assert all(len(d)==len(im.entries) for d in done)
        assert all(filehash(p)==im.source for p in paths)
        m.update(verified=clients,logical_bytes=im.total,payload_bytes=sum(e[5] for e in im.entries),
                 source_sha256=im.source.hex(),seconds=time.perf_counter()-start,
                 scope="real localhost multicast and unicast; injected loss; regular files; no physical network benchmark")
        return m
    finally:
        for f in files:f.close()
        for sock in multicast+unicast:sock.close()
        tx.close()
def main():
    p=argparse.ArgumentParser();p.add_argument("--output");a=p.parse_args()
    with tempfile.TemporaryDirectory() as t:m=run(Path(t))
    out=json.dumps(m,indent=2);print(out)
    if a.output:Path(a.output).write_text(out+"\n")
if __name__=="__main__":main()
