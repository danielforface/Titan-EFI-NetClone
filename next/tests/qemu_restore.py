"""Real firmware capture -> experimental firmware local restore.
Synthetic file targets only, prefilled nonzero to prove ZERO overwrite.
"""
from __future__ import annotations
import argparse,json,re,shutil,socket,subprocess,tempfile,time
from pathlib import Path
from .qemu_capture import firmware,Console,fixture,vm,extract,run,MIB,SIZE,ANSI
from host.image import Image,filehash
def select_catalog(con,exercise=False):
    seen=set();blocked=set();chosen=None;returning=False
    log=con.wait("IMAGE INDEX:",30)
    for _ in range(32):
        page=log.rsplit("IMAGE CATALOG",1)[-1]
        matches=re.findall(r"IMAGE \[(\d+)\] (INDEX OK|RESUME ONLY|IMPORT REQUIRED|INVALID / BLOCKED) \| ([^\n\r]+)",page)
        for idx,state,name in matches:
            seen.add(state)
            if state=="INDEX OK" and name.strip().casefold()=="capture":chosen=idx
            if exercise and state!="INDEX OK" and state not in blocked:
                con.send(idx);con.wait("IMAGE_NOT_SELECTABLE",30)
                log=con.wait("IMAGE INDEX:",30);blocked.add(state)
        if chosen is not None and (not exercise or {"RESUME ONLY","IMPORT REQUIRED","INVALID / BLOCKED"}<=blocked):
            if any(idx==chosen and state=="INDEX OK" for idx,state,_ in matches):
                con.send(chosen);return
            returning=True
        con.send("P" if returning else "N");log=con.wait("IMAGE INDEX:",30)
    raise AssertionError(f"catalog missing selectable capture or states {seen}: {log[-3000:]}")
def restore_vm(root,dest,target,mode,efi):
    code,template=firmware();vars=root/f"restore-{mode}.vars";shutil.copyfile(template,vars)
    boot=root/f"restore-{mode}-boot";(boot/"EFI/BOOT").mkdir(parents=True);shutil.copyfile(efi,boot/"EFI/BOOT/BOOTX64.EFI")
    with socket.socket() as rs:rs.bind(("127.0.0.1",0));port=rs.getsockname()[1]
    cmd=["qemu-system-x86_64","-machine","q35","-cpu","qemu64","-m","512","-smp","1","-display","none","-monitor","none","-no-reboot","-net","none",
         "-drive",f"if=pflash,format=raw,readonly=on,file={code}","-drive",f"if=pflash,format=raw,file={vars}",
         "-drive",f"if=none,id=boot,format=raw,file=fat:rw:{boot}","-device","virtio-blk-pci,drive=boot,bootindex=1",
         "-drive",f"if=none,id=source,format=raw,file={dest}","-device","virtio-blk-pci,drive=source",
         "-drive",f"if=none,id=target,format=raw,cache=writethrough,file={target}","-device","virtio-blk-pci,drive=target",
         "-chardev",f"socket,id=serial,host=127.0.0.1,port={port},server=on,wait=on","-serial","chardev:serial"]
    if mode=="verify":
        target_pos=cmd.index(f"if=none,id=target,format=raw,cache=writethrough,file={target}")-1
        extra=[]
        for i in range(5):
            dummy=root/f"picker-dummy-{i}.raw"
            with dummy.open("wb") as f:f.truncate((8+i)*MIB)
            extra+=["-drive",f"if=none,id=dummy{i},format=raw,file={dummy}","-device",f"virtio-blk-pci,drive=dummy{i}"]
        cmd[target_pos:target_pos]=extra
    con=None;sock=None
    with (root/f"restore-{mode}-qemu.txt").open("wb") as err:
        proc=subprocess.Popen(cmd,stdout=subprocess.DEVNULL,stderr=err)
        try:
            for _ in range(200):
                try:sock=socket.create_connection(("127.0.0.1",port),timeout=.5);break
                except OSError:
                    if proc.poll() is not None:raise RuntimeError("QEMU exited")
                    time.sleep(.05)
            else:raise TimeoutError("QEMU serial")
            sock.settimeout(.25);con=Console(sock)
            con.wait("OPERATION:",60);con.send(1)
            log=con.wait("IMAGE VOLUME INDEX:",30)
            if mode=="verify":
                con.send("G");con.wait("IMAGE VOLUME INDEX:",30)
                con.send("G");con.wait("PICKER_GOP_RENDER_OK",30)
                log=con.text
            matches=sorted(set(re.findall(r"VOLUME \[(\d+)\] PARENT=\d+ FREE=\d+ LABEL=CAPTURE ID=",log)))
            if len(matches)!=1:raise AssertionError(f"ambiguous image volume: {log[-3000:]}")
            con.send(matches[0]);select_catalog(con,exercise=(mode=="verify"))
            log=con.wait("TARGET DISK INDEX:",30)
            for _ in range(12):
                page=log.rsplit("PHYSICAL DISKS",1)[-1]
                matches=sorted(set(re.findall(r"DISK \[(\d+)\] BYTES="+str(SIZE)+r" SECTOR=512 ID=([0-9a-f]{16}) RW",page)))
                if len(matches)==1:break
                con.send("N");log=con.wait("TARGET DISK INDEX:",30)
            else:raise AssertionError(f"target not reachable by paging: {log[-3000:]}")
            if mode=="verify":
                assert "PAGE 2/" in log or "PAGE 3/" in log or "PAGE 4/" in log
            idx,id=matches[0];con.send(idx)
            con.wait("RESTORE POLICY",30);con.send(1 if mode=="fast" else 0)
            con.wait("TYPE 16-HEX TARGET ID:",30);con.send("0000000000000000" if mode=="wrong" else id)
            if mode=="wrong":con.wait("REFUSED TARGET IDENTITY",30);con.wait("DONE - press Enter",30);return
            con.wait("TYPE ERASE TO AUTHORIZE:",30);con.send("ERASE")
            con.wait("RESTORE_FAILED" if mode=="corrupt" else ("RESTORE_FLUSHED_FAST" if mode=="fast" else "RESTORE_VERIFIED SHA256="),240)
            con.wait("DONE - press Enter",20)
        finally:
            if con:print(f"--- restore {mode} console tail ---\n{ANSI.sub('',con.text)[-1800:]}",flush=True)
            if sock:sock.close()
            if proc.poll() is None:proc.terminate()
            try:proc.wait(10)
            except subprocess.TimeoutExpired:proc.kill();proc.wait(10)
def main():
    p=argparse.ArgumentParser();p.add_argument("--output",type=Path);a=p.parse_args()
    with tempfile.TemporaryDirectory(prefix="titan-restore-") as d:
        root=Path(d);src=root/"source.raw";dest=root/"fat.raw";expected=fixture(src)
        with dest.open("wb") as f:f.truncate(64*MIB)
        run("mkfs.fat","-F","32","-n","CAPTURE",str(dest))
        vm(root,src,dest,"exact",Path("build/TITAN_NEXT_EXPERIMENTAL.EFI").resolve(),experimental=True)
        bundle=extract(dest,root,"first");assert Image(bundle).verify()==expected
        run("mmd","-i",str(dest),"::/pending")
        run("mcopy","-i",str(dest),str(bundle/"capture.header"),"::/pending/capture.header")
        run("mcopy","-i",str(dest),str(bundle/"capture.journal"),"::/pending/capture.journal")
        run("mmd","-i",str(dest),"::/broken")
        bad=root/"manifest.tix";bad.write_bytes(b"bad manifest")
        run("mcopy","-i",str(dest),str(bad),"::/broken/manifest.tix")
        old=root/"old.img";old.write_bytes(b"NCLSPRS1"+bytes(128))
        run("mcopy","-i",str(dest),str(old),"::/old.img")
        efi=Path("build/TITAN_NEXT_EXPERIMENTAL.EFI").resolve()
        resume_dest=root/"resume-fat.raw"
        with resume_dest.open("wb") as f:f.truncate(64*MIB)
        run("mkfs.fat","-F","32","-n","CAPTURE",str(resume_dest))
        vm(root,src,resume_dest,"interrupted",efi,experimental=True)
        vm(root,src,resume_dest,"resume",efi,experimental=True)
        assert Image(extract(resume_dest,root,"resumed")).verify()==expected
        def target(mode):
            t=root/f"{mode}.raw"
            with t.open("wb") as f:
                for _ in range(SIZE//MIB):f.write(b"\xcc"*MIB)
            return t
        for mode in ("verify","fast","wrong"):
            t=target(mode);before=filehash(t).hex();restore_vm(root,dest,t,mode,efi)
            assert filehash(t).hex()==(before if mode=="wrong" else expected)
        # Damage a payload without changing its length, then confirm VERIFY
        # fails before any target write.
        pp=bundle/"part-00000000.bin"
        with pp.open("r+b") as f:b=f.read(1);f.seek(0);f.write(bytes([b[0]^1]))
        run("mcopy","-o","-i",str(dest),str(pp),"::/capture/part-00000000.bin")
        t=target("corrupt");before=filehash(t).hex();restore_vm(root,dest,t,"corrupt",efi)
        assert filehash(t).hex()==before
        assert filehash(src).hex()==expected
        result={"qemu_ovmf":True,"verified_and_fast_restores_byte_exact":True,"prefilled_target_zero_runs":True,"wrong_target_id_refused":True,"gop_picker_toggle_exercised":True,"image_catalog_states_and_blocked_selection":True,"catalog_resume_byte_exact":True,"multi_page_picker_exercised":True,"same_executable_capture_and_restore":True,"corrupt_image_preflight_no_write":True,"source_sha256":expected,"scope":"synthetic file drives, not physical deployment"}
        print("QEMU_NEXT_LOCAL_RESTORE_PASS",json.dumps(result),flush=True)
        if a.output:a.output.write_text(json.dumps(result,indent=2)+"\n")
if __name__=="__main__":main()
