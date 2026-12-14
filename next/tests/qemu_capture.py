"""Real OVMF capture to disposable FAT32 files; no host mounts or block devices.
All source drives are opened read-only by QEMU. Validate independent SHA-256.
"""
from __future__ import annotations
import argparse, hashlib, json, os, random, re, shutil, socket, subprocess, tempfile, time
from pathlib import Path
from host.image import Image, filehash
MIB=1024*1024
SIZE=96*MIB
ANSI=re.compile(r"\x1b\[[0-?]*[ -/]*[@-~]")
def run(*args):
    return subprocess.run(args,check=True,capture_output=True,text=True)
def firmware():
    pairs=[("/usr/share/OVMF/OVMF_CODE_4M.fd","/usr/share/OVMF/OVMF_VARS_4M.fd"),
           ("/usr/share/OVMF/OVMF_CODE.fd","/usr/share/OVMF/OVMF_VARS.fd")]
    for c,v in pairs:
        if Path(c).is_file() and Path(v).is_file():return c,v
    raise RuntimeError("OVMF code/vars missing")
def fixture(path,random_only=False):
    rng=random.Random(343)
    with path.open("wb") as f:
        for i in range(SIZE//(4*MIB)):
            if random_only or i%4==1:f.write(rng.randbytes(4*MIB))
            elif i%4==0:f.write(bytes(4*MIB))
            elif i%4==2:f.write(b"TITANIX!"*(4*MIB//8))
            else:f.write(rng.randbytes(512)+bytes(4*MIB-512))
    return filehash(path).hex()
class Console:
    def __init__(self,sock):
        self.sock=sock;self.text="";self.start=0
    def wait(self,token,seconds=120):
        limit=time.monotonic()+seconds
        while time.monotonic()<limit:
            clean=ANSI.sub("",self.text).replace("\r","")
            if token in clean[self.start:]:
                self.start=clean.index(token,self.start)+len(token)
                return clean
            try:
                b=self.sock.recv(65536)
                if not b:raise RuntimeError("QEMU serial closed")
                self.text+=b.decode(errors="replace")
            except socket.timeout:pass
        raise TimeoutError(f"waiting for {token!r}; last console:\n{self.text[-5000:]}")
    def send(self,value):self.sock.sendall(str(value).encode()+b"\r")
def vm(root,src,dest,mode,efi,experimental=False):
    code,template=firmware();vars=root/f"{mode}.vars";shutil.copyfile(template,vars)
    boot=root/f"{mode}-boot";(boot/"EFI/BOOT").mkdir(parents=True);shutil.copyfile(efi,boot/"EFI/BOOT/BOOTX64.EFI")
    with socket.socket() as reservation:
        reservation.bind(("127.0.0.1",0));port=reservation.getsockname()[1]
    cmd=["qemu-system-x86_64","-machine","q35","-cpu","qemu64","-m","512","-smp","1","-display","none","-monitor","none","-no-reboot","-net","none",
         "-drive",f"if=pflash,format=raw,readonly=on,file={code}","-drive",f"if=pflash,format=raw,file={vars}",
         "-drive",f"if=none,id=boot,format=raw,file=fat:rw:{boot}","-device","virtio-blk-pci,drive=boot,bootindex=1",
         "-drive",f"if=none,id=source,format=raw,readonly=on,file={src}","-device","virtio-blk-pci,drive=source",
         "-drive",f"if=none,id=target,format=raw,cache=writethrough,file={dest}","-device","virtio-blk-pci,drive=target",
         "-chardev",f"socket,id=serial,host=127.0.0.1,port={port},server=on,wait=on","-serial","chardev:serial"]
    con=None; sock=None
    with (root/f"{mode}-qemu.txt").open("wb") as err:
        proc=subprocess.Popen(cmd,stdout=subprocess.DEVNULL,stderr=err)
        try:
            for _ in range(200):
                try:sock=socket.create_connection(("127.0.0.1",port),timeout=.5);break
                except OSError:
                    if proc.poll() is not None:raise RuntimeError("QEMU exited before serial")
                    time.sleep(.05)
            else:raise TimeoutError("QEMU socket")
            sock.settimeout(.25);con=Console(sock)
            if experimental:
                con.wait("OPERATION:",60);con.send(0)
                log=con.wait("SOURCE DISK INDEX",60)
            else:
                log=con.wait("SOURCE INDEX",60)
            want=64*MIB if mode=="same" else SIZE
            matches=re.findall(r"DISK \[(\d+)\] BYTES="+str(want)+r" SECTOR=",log)
            if len(matches)!=1:raise AssertionError(f"ambiguous source size {want}: {log[-4000:]}")
            con.send(matches[0])
            log=con.wait("DESTINATION VOLUME INDEX" if experimental else "DESTINATION INDEX",30)
            matches=re.findall(r"VOLUME \[(\d+)\] PARENT=(\d+) FREE=\d+ LABEL=CAPTURE",log)
            if len(matches)!=1:raise AssertionError(f"ambiguous CAPTURE volume: {log[-4000:]}")
            con.send(matches[0][0])
            if mode=="same":
                con.wait("REFUSED SAME PHYSICAL DISK",20)
                return
            if experimental:
                con.wait("MODE 0=NEW 1=RESUME",30);con.send(1 if mode=="resume" else 0)
                if mode=="resume":
                    log=con.wait("IMAGE INDEX:",30)
                    m=re.findall(r"IMAGE \[(\d+)\] RESUME ONLY \| capture",log,re.I)
                    assert len(set(m))==1;con.send(m[0])
                else:con.wait("IMAGE NAME",30);con.send("capture")
            else:
                con.wait("IMAGE NAME",30);con.send("capture")
                con.wait("MODE 0=NEW 1=RESUME",30);con.send(1 if mode=="resume" else 0)
            con.wait("TYPE CAPTURE TO AUTHORIZE",30);con.send("CAPTURE")
            if mode=="interrupted":
                con.wait("CAPTURE_BYTES=33554432",180)
                proc.kill();proc.wait(10)
                return
            if mode=="resume":
                con.wait("RESUME_VERIFIED_CHUNKS=",180)
            if mode in ("overwrite","full"):
                if mode=="full":con.wait("CAPTURE_CAPACITY_REFUSED_BEFORE_WRITE",180)
                con.wait("CAPTURE_FAILED",180)
            else:con.wait("CAPTURE_COMMITTED SOURCE_SHA256=",220)
            con.wait("DONE - press Enter",20)
        finally:
            if con:
                (root/f"{mode}-console.txt").write_text(con.text)
                print(f"--- {mode} console tail ---\n{ANSI.sub('',con.text)[-1600:]}",flush=True)
            if sock:sock.close()
            if proc.poll() is None:proc.terminate()
            try:proc.wait(10)
            except subprocess.TimeoutExpired:proc.kill();proc.wait(10)
def extract(dest,root,name):
    out=root/name;out.mkdir()
    run("mcopy","-s","-i",str(dest),"::/capture",str(out))
    return out/"capture"
def main():
    p=argparse.ArgumentParser();p.add_argument("--efi",type=Path,default=Path("build/TITAN_NEXT_CAPTURE.EFI"));p.add_argument("--output",type=Path);a=p.parse_args()
    efi=a.efi.resolve()
    with tempfile.TemporaryDirectory(prefix="titan-qemu-") as d:
        root=Path(d);src=root/"source.raw";dest=root/"target.raw";expected=fixture(src)
        with dest.open("wb") as f:f.truncate(64*MIB)
        run("mkfs.fat","-F","32","-n","CAPTURE",str(dest))
        vm(root,src,dest,"same",efi)
        vm(root,src,dest,"exact",efi)
        assert filehash(src).hex()==expected
        bundle=extract(dest,root,"first");im=Image(bundle)
        assert im.total==SIZE and im.source.hex()==expected and im.verify()==expected
        restored=root/"restored.disk";assert im.restore(restored)==expected
        assert filehash(restored).hex()==expected
        assert sum(e[5] for e in im.entries)<64*MIB
        original={p.name:filehash(p).hex() for p in bundle.iterdir() if p.is_file()}
        vm(root,src,dest,"overwrite",efi)
        again=extract(dest,root,"second")
        assert {p.name:filehash(p).hex() for p in again.iterdir() if p.is_file()}==original
        assert filehash(src).hex()==expected
        resumed_dest=root/"resumed-target.raw"
        with resumed_dest.open("wb") as f:f.truncate(64*MIB)
        run("mkfs.fat","-F","32","-n","CAPTURE",str(resumed_dest))
        vm(root,src,resumed_dest,"interrupted",efi)
        assert subprocess.run(["mdir","-i",str(resumed_dest),"::/capture/manifest.tix"],capture_output=True).returncode!=0
        vm(root,src,resumed_dest,"resume",efi)
        resumed=Image(extract(resumed_dest,root,"resumed"))
        assert resumed.verify()==expected
        assert resumed.entries==im.entries
        assert filehash(src).hex()==expected
        full=root/"full.raw";fullhash=fixture(full,True);full_dest=root/"full-target.raw"
        with full_dest.open("wb") as f:f.truncate(64*MIB)
        run("mkfs.fat","-F","32","-n","CAPTURE",str(full_dest))
        vm(root,full,full_dest,"full",efi)
        assert filehash(full).hex()==fullhash
        assert subprocess.run(["mdir","-i",str(full_dest),"::/capture"],capture_output=True).returncode!=0
        r={"qemu_ovmf":True,"source_readonly":True,"source_sha256":expected,"restored_sha256":expected,
           "logical_bytes":SIZE,"destination_bytes":64*MIB,"image":im.stats(),
           "same_disk_refused":True,"overwrite_refused":True,"insufficient_space_uncommitted":True,"capacity_refused_before_directory":True,"interrupted_capture_resume_verified":True,
           "scope":"real UEFI QEMU Block I/O and FAT32; synthetic files, no physical hardware"}
        print("QEMU_NEXT_CAPTURE_PASS",json.dumps(r),flush=True)
        if a.output:a.output.write_text(json.dumps(r,indent=2)+"\n")
if __name__=="__main__":main()
