"""Real localhost UDP multicast fan-out, no simulation of socket delivery.
Application deliberately erases selected symbols after RX to exercise FEC.
Not a physical link benchmark. TTL 0 = host-local."""
import argparse, hashlib, json, random, socket, time
from pathlib import Path
from .native import Receiver, packet, parse, encode_fec
def run(n=28,groups=8):
    group="239.255.42.19";ip="127.0.0.1";rng=random.Random(19)
    receivers=[];send=socket.socket(socket.AF_INET,socket.SOCK_DGRAM,socket.IPPROTO_UDP)
    send.setsockopt(socket.IPPROTO_IP,socket.IP_MULTICAST_IF,socket.inet_aton(ip))
    send.setsockopt(socket.IPPROTO_IP,socket.IP_MULTICAST_TTL,0);send.setsockopt(socket.IPPROTO_IP,socket.IP_MULTICAST_LOOP,1)
    try:
        port=None
        for _ in range(n):
            s=socket.socket(socket.AF_INET,socket.SOCK_DGRAM,socket.IPPROTO_UDP);s.setsockopt(socket.SOL_SOCKET,socket.SO_REUSEADDR,1)
            s.bind(("",port or 0));port=s.getsockname()[1]
            s.setsockopt(socket.IPPROTO_IP,socket.IP_ADD_MEMBERSHIP,socket.inet_aton(group)+socket.inet_aton(ip))
            s.setsockopt(socket.SOL_SOCKET,socket.SO_RCVBUF,1024*1024);s.settimeout(1);receivers.append(s)
        count=0;dropped=0;duplicates=0;rejected=0;digest=hashlib.sha256();received_hash=[hashlib.sha256() for _ in receivers];start=time.perf_counter()
        for bid in range(groups):
            k,r,slen=64,8,1400;raw=rng.randbytes(k*slen);digest.update(raw);parity=encode_fec(raw,k,r,slen)
            all_data=raw+parity
            ids=list(range(k+r));rng.shuffle(ids)
            # different erased symbol sets for each receiver
            erasures=[set(rng.sample(ids,6)) for _ in receivers]
            rx=[Receiver(1,2,0,bid,k,r,slen) for _ in receivers]
            for sid in ids:
                dg=packet(1,2,0,bid,sid,k,r,all_data[sid*slen:(sid+1)*slen]);send.sendto(dg,(group,port))
                for i,sock in enumerate(receivers):
                    buf,_=sock.recvfrom(2048);count+=1
                    if sid in erasures[i]:dropped+=1;continue
                    assert rx[i].offer(buf)==1
                    if sid%17==0:
                        assert rx[i].offer(buf)==0;duplicates+=1
                    if sid%23==0:
                        bad=bytearray(buf);bad[-1]^=1;assert rx[i].offer(bytes(bad))==-1;rejected+=1
            for i,x in enumerate(rx):
                got=x.finish();assert got==raw;received_hash[i].update(got)
        dt=time.perf_counter()-start
        assert all(x.digest()==digest.digest() for x in received_hash)
        return {"clients":n,"groups":groups,"multicast_datagrams":groups*72,"actual_datagrams_received":count,"injected_erasures":dropped,
           "duplicates_rejected":duplicates,"corrupt_rejected":rejected,"verified_streams":n,"source_sha256":digest.hexdigest(),"seconds":dt,
           "scope":"localhost sockets; controlled erasure injection; not physical UEFI or link throughput"}
    finally:
        for sock in receivers:sock.close()
        send.close()
def main():
    p=argparse.ArgumentParser();p.add_argument("--clients",type=int,default=28);p.add_argument("--groups",type=int,default=8);p.add_argument("--output");a=p.parse_args()
    out=json.dumps(run(a.clients,a.groups),indent=2);print(out)
    if a.output:Path(a.output).write_text(out+"\n")
if __name__=="__main__":main()
