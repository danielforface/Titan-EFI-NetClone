"""Three real OVMF machines, isolated TCP Ethernet bridge, no host devices.
Drops primary FEC symbols for client A; a complete primary object and first
END/ACK for client B. No fault hooks in the tested firmware executable.
"""
from __future__ import annotations
import argparse,json,re,random,shutil,socket,struct,subprocess,tempfile,threading,time
from pathlib import Path
from . import qemu_capture as cap
from host.image import Image,filehash
MIB=1024*1024
SIZE=16*MIB
KEY="29c6842124e1df369fdd8f0d9bfcc19d" # synthetic CI secret only
class Bridge:
    def __init__(self,n):
        self.listeners=[];self.peers={};self.lock=threading.Lock();self.stop=threading.Event();self.threads=[];self.errors=[]
        self.symbol_drops=0;self.object_drops=0;self.end_dropped=False;self.ack_dropped=False
        for _ in range(n):
            s=socket.socket();s.bind(("127.0.0.1",0));s.listen(1);s.settimeout(.25);self.listeners.append(s)
    @property
    def ports(self):return [s.getsockname()[1] for s in self.listeners]
    def start(self):
        for i,s in enumerate(self.listeners):
            t=threading.Thread(target=self.peer,args=(i,s),daemon=True);self.threads.append(t);t.start()
    def allow(self,src,dest,f):
        if src!=0 or not dest or len(f)<42 or f[12:14]!=b"\x08\x00" or f[23]!=17:return True
        ihl=(f[14]&15)*4;u=14+ihl
        if ihl<20 or len(f)<u+8 or int.from_bytes(f[u+2:u+4],"big")!=9434:return True
        p=f[u+8:]
        multicast=f[30:34]==bytes((239,255,42,21))
        if p[:4]==b"TNP1" and len(p)>=48 and multicast:
            cid=int.from_bytes(p[24:32],"big");sym=int.from_bytes(p[36:38],"big")
            if dest==1 and sym==0:
                self.symbol_drops+=1;return False
            if dest==2 and cid==1:
                self.object_drops+=1;return False
        if p[:4]==b"TNC1" and len(p)>=96 and dest==2:
            if p[4]==7 and not self.end_dropped:
                self.end_dropped=True;return False
            if p[4]==11 and f[30:34]==bytes((192,168,10,3)) and not self.ack_dropped:
                self.ack_dropped=True;return False
        return True
    def read(self,p,n):
        b=bytearray()
        while len(b)<n and not self.stop.is_set():
            try:q=p.recv(n-len(b))
            except socket.timeout:continue
            if not q:return None
            b.extend(q)
        return bytes(b) if len(b)==n else None
    def peer(self,i,listener):
        try:
            while not self.stop.is_set():
                try:p,_=listener.accept();break
                except socket.timeout:continue
            else:return
            with p:
                p.settimeout(5);p.setsockopt(socket.IPPROTO_TCP,socket.TCP_NODELAY,1)
                with self.lock:self.peers[i]=p
                while not self.stop.is_set():
                    h=self.read(p,4)
                    if h is None:break
                    size=struct.unpack("!I",h)[0]
                    if not 14<=size<=65536:raise ValueError("bad ethernet length")
                    f=self.read(p,size)
                    if f is None:break
                    with self.lock:
                        for j,d in list(self.peers.items()):
                            if i!=j and self.allow(i,j,f):
                                try:d.sendall(h+f)
                                except OSError:
                                    # A completed VM may close after its receipt.
                                    self.peers.pop(j,None)
        except (OSError,ValueError) as e:
            if not self.stop.is_set():self.errors.append(repr(e))
        finally:
            with self.lock:self.peers.pop(i,None)
    def close(self):
        self.stop.set()
        for s in self.listeners:s.close()
        with self.lock:
            for s in list(self.peers.values()):
                try:s.shutdown(socket.SHUT_RDWR)
                except OSError:pass
        for t in self.threads:t.join(6)
class VM:
    def __init__(self,root,i,data,efi,bridge):
        self.i=i;self.sock=None;self.con=None;self.proc=None
        code,v=cap.firmware();vars=root/f"lan-{i}.vars";shutil.copyfile(v,vars)
        boot=root/f"lan-{i}-boot";(boot/"EFI/BOOT").mkdir(parents=True);shutil.copyfile(efi,boot/"EFI/BOOT/BOOTX64.EFI")
        with socket.socket() as s:s.bind(("127.0.0.1",0));self.port=s.getsockname()[1]
        mac=f"52:54:00:12:34:{i+1:02x}"
        cmd=["qemu-system-x86_64","-machine","q35","-cpu","qemu64","-m","384","-smp","1","-display","none","-monitor","none","-no-reboot",
             "-drive",f"if=pflash,format=raw,readonly=on,file={code}","-drive",f"if=pflash,format=raw,file={vars}",
             "-drive",f"if=none,id=boot,format=raw,file=fat:rw:{boot}","-device","virtio-blk-pci,drive=boot,bootindex=1",
             "-drive",f"if=none,id=disk,format=raw,cache=writethrough,file={data}","-device","virtio-blk-pci,drive=disk",
             "-netdev",f"socket,id=net0,connect=127.0.0.1:{bridge.ports[i]}","-device",f"e1000,netdev=net0,mac={mac}",
             "-chardev",f"socket,id=serial,host=127.0.0.1,port={self.port},server=on,wait=on","-serial","chardev:serial"]
        self.err=(root/f"lan-{i}-qemu.txt").open("wb")
        self.proc=subprocess.Popen(cmd,stdout=subprocess.DEVNULL,stderr=self.err)
    def connect(self):
        for _ in range(200):
            try:self.sock=socket.create_connection(("127.0.0.1",self.port),timeout=.5);break
            except OSError:
                if self.proc.poll() is not None:raise RuntimeError("QEMU exited")
                time.sleep(.05)
        else:raise TimeoutError("QEMU serial")
        self.sock.settimeout(.25);self.con=cap.Console(self.sock);return self.con
    def close(self):
        if self.con:print(f"--- LAN {self.i} console tail ---\n{cap.ANSI.sub('',self.con.text)[-3500:]}",flush=True)
        if self.sock:self.sock.close()
        if self.proc.poll() is None:self.proc.terminate()
        try:self.proc.wait(10)
        except subprocess.TimeoutExpired:self.proc.kill();self.proc.wait(10)
        self.err.close()
def server_setup(v):
    c=v.connect();c.wait("OPERATION:",90);c.send(2)
    log=c.wait("IMAGE VOLUME INDEX:",30)
    m=re.findall(r"VOLUME \[(\d+)\] PARENT=\d+ FREE=\d+ LABEL=CAPTURE ID=",log)
    if len(m)!=1:raise AssertionError("ambiguous image volume")
    c.send(m[0]);log=c.wait("IMAGE INDEX:",30)
    m=re.findall(r"IMAGE \[(\d+)\] INDEX OK \| capture",log,re.I)
    if len(set(m))!=1:raise AssertionError("capture missing from image catalogue")
    c.send(m[0])
    c.wait("REQUIRED CLIENTS",30);c.send(2)
    c.wait("PACING MICROSECONDS",30);c.send(150)
    c.wait("SESSION KEY",30);c.send(KEY)
    c.wait("LAN_WAIT_READY",60)
def client_setup(v):
    c=v.connect();c.wait("OPERATION:",90);c.send(3)
    c.wait("UNIQUE CLIENT HOST NUMBER",30);c.send(v.i+1)
    c.wait("SESSION KEY",30);c.send(KEY)
    log=c.wait("TARGET DISK INDEX:",180)
    m=re.findall(r"DISK \[(\d+)\] BYTES="+str(SIZE)+r" SECTOR=512 ID=([0-9a-f]{16}) RW",log)
    if len(m)!=1:raise AssertionError("ambiguous target")
    c.send(m[0][0]);c.wait("TYPE 16-HEX TARGET ID:",30);c.send(m[0][1])
    c.wait("TYPE ERASE TO AUTHORIZE:",30);c.send("ERASE")
    c.wait("LAN_CLIENT_READY",30)
def main():
    p=argparse.ArgumentParser();p.add_argument("--output",type=Path);a=p.parse_args()
    with tempfile.TemporaryDirectory(prefix="titan-lan-") as d:
        root=Path(d);src=root/"source.raw";fat=root/"fat.raw"
        rng=random.Random(343)
        with src.open("wb") as f:
            f.write(bytes(4*MIB))
            f.write(rng.randbytes(256*1024)+bytes(4*MIB-256*1024))
            f.write(rng.randbytes(128*1024)+bytes(4*MIB-128*1024))
            f.write(b"TITANIX!"*(4*MIB//8))
        expected=filehash(src).hex()
        with fat.open("wb") as f:f.truncate(64*MIB)
        cap.run("mkfs.fat","-F","32","-n","CAPTURE",str(fat))
        cap.SIZE=SIZE
        cap.vm(root,src,fat,"exact",Path("build/TITAN_NEXT_CAPTURE.EFI").resolve())
        im=Image(cap.extract(fat,root,"extracted"));assert im.verify()==expected
        targets=[root/f"target-{i}.raw" for i in (1,2)]
        for t in targets:
            with t.open("wb") as f:
                for _ in range(SIZE//MIB):f.write(b"\xcc"*MIB)
        bridge=Bridge(3);bridge.start();vms=[];errors=[]
        try:
            efi=Path("build/TITAN_NEXT_EXPERIMENTAL.EFI").resolve()
            for i,data in enumerate([fat,*targets]):vms.append(VM(root,i,data,efi,bridge))
            server_setup(vms[0])
            def client(v):
                try:
                    client_setup(v);v.con.wait("LAN_CLIENT_COMMITTED SHA256=",240);v.con.wait("DONE - press Enter",30)
                except BaseException as e:errors.append(repr(e))
            threads=[threading.Thread(target=client,args=(v,),daemon=True) for v in vms[1:]]
            for t in threads:t.start()
            log=vms[0].con.wait("LAN_SERVER_ALL_VERIFIED=2",240);vms[0].con.wait("DONE - press Enter",30)
            for t in threads:t.join(60)
            if errors or any(t.is_alive() for t in threads):raise RuntimeError(f"client failures {errors}")
            s=vms[0].con.text
            repair=re.search(r"REPAIR_OBJECTS=(\d+)",s)
            recovered=re.search(r"FEC_RECOVERED=(\d+)",vms[1].con.text)
            assert repair and int(repair[1])>0 and recovered and int(recovered[1])>0
            assert "RECEIPTS=2" in s
        finally:
            for v in vms:v.close()
            bridge.close()
        assert all(filehash(t).hex()==expected for t in targets)
        assert filehash(src).hex()==expected
        assert bridge.symbol_drops>0 and bridge.object_drops>0 and bridge.end_dropped and bridge.ack_dropped
        result={"actual_uefi_peers":2,"verified":2,"source_sha256":expected,"logical_bytes":SIZE,
                "symbol_drops":bridge.symbol_drops,"object_drops":bridge.object_drops,
                "first_end_dropped":bridge.end_dropped,"first_ack_dropped":bridge.ack_dropped,
                "repair_objects":int(repair[1]),"fec_recovered_client_a":int(recovered[1]),
                "scope":"real OVMF UDP4, static isolated LAN, synthetic file drives, no PXE or physical line-rate qualification"}
        print("QEMU_NEXT_LAN_PASS",json.dumps(result),flush=True)
        if a.output:a.output.write_text(json.dumps(result,indent=2)+"\n")
if __name__=="__main__":main()
