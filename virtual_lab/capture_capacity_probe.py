#!/usr/bin/env python3
"""Capture real disposable BlockIo disks to a smaller, real FAT32 target.
Host decoder independently checks every expanded byte and GPT preservation.
No host mount or destructive host operation; all writes are to lab files.
"""
from __future__ import annotations
import hashlib, json, re, struct, subprocess, sys, threading, uuid, zlib, shutil
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT))
import test_runner as t
MIB=1024*1024
SIZE=96*MIB
BS=512
LAST=SIZE//BS-1
PARTS=[(2048,18431),(65536,81919)]


def prepare_boot_disk(kind, efi):
    """Stage the tested EFI directly, independently of the writable server VMFS."""
    image = t.DISKS_DIR / f"capture-{kind}-boot.raw"
    with image.open("wb") as f:
        f.truncate(16 * MIB)  # FAT16 boot volume, distinct from source and target.
    subprocess.run(["mkfs.fat", "--invariant", "-F", "16", "-n", "TITANBOOT",
                    str(image)], check=True)
    for directory in ("::/EFI", "::/EFI/BOOT"):
        subprocess.run(["mmd", "-i", str(image), directory], check=True)
    boot_file = "::/EFI/BOOT/BOOTX64.EFI"
    subprocess.run(["mcopy", "-i", str(image), str(efi), boot_file], check=True)
    staged = subprocess.run(["mcopy", "-i", str(image), boot_file, "-"],
                            stdout=subprocess.PIPE, check=True).stdout
    digest = hashlib.sha256(staged).hexdigest()
    if not staged or digest != t._sha256(efi):
        raise RuntimeError(f"{kind}: FAT boot file differs from {efi}")
    print("CAPTURE_BOOT_MEDIA", kind, "efi_sha256", digest, flush=True)
    return image


def attach_boot_disk(cmd, image):
    """Retain the common VM hardware and replace only its server staging drive."""
    staging = f"if=virtio,format=raw,file=fat:rw:{t.VMFS_SERVER}"
    slots = [i for i in range(1, len(cmd))
             if cmd[i - 1] == "-drive" and cmd[i] == staging]
    if len(slots) != 1:
        raise RuntimeError("Expected exactly one server staging drive")
    i = slots[0]
    cmd[i:i + 1] = [
        f"if=none,id=captureboot,format=raw,readonly=on,file={image}",
        "-device", "virtio-blk-pci,drive=captureboot,bootindex=1",
    ]


def wait_for_menu(kind, stats, proc):
    # In CI #359 OVMF logged Load Error, then started PXE before TITAN ran.
    # A failed lookup of a non-bootable data disk alone is normal.
    menu = "Choice (1-6):"
    try:
        marker = t._wait_tail_any(stats, [menu, "Start PXE over", "No bootable option"], 60)
    except TimeoutError:
        marker = "menu timeout"
    if marker != menu:
        tail = stats.get("tail", b"")[-1024:]
        raise RuntimeError(f"{kind}: boot failed before TITAN menu ({marker}), "
                           f"QEMU exit={proc.poll()}, serial tail={tail!r}")


def fixture(path,kind):
    if kind=="exact":
        data=bytearray(SIZE)
        for off in range(0,SIZE,65536):
            data[off:off+4096]=bytes([1+(off//65536)%251])*4096
    else:
        data=bytearray(b"\x5a")*SIZE
    if kind=="compact":
        table=bytearray(128*128)
        typ=uuid.UUID("ebd0a0a2-b9e5-4433-87c0-68b6b72699c7").bytes_le
        for i,(a,b) in enumerate(PARTS):
            struct.pack_into("<16s16sQQQ72s",table,i*128,typ,uuid.UUID(int=i+1).bytes_le,a,b,0,b"\0"*72)
        crc=zlib.crc32(table)
        guid=uuid.UUID(int=10).bytes_le
        def header(cur,alt,entry):
            h=bytearray(BS)
            struct.pack_into("<8sIIIIQQQQ16sQIII",h,0,b"EFI PART",0x10000,92,0,0,cur,alt,34,LAST-33,guid,entry,128,128,crc)
            struct.pack_into("<I",h,16,zlib.crc32(h[:92]))
            return h
        mbr=bytearray(BS);mbr[450]=0xee
        struct.pack_into("<II",mbr,454,1,LAST);mbr[510:512]=b"\x55\xaa"
        data[:BS]=mbr;data[BS:2*BS]=header(1,LAST,2)
        data[2*BS:34*BS]=table
        data[(LAST-32)*BS:LAST*BS]=table
        data[LAST*BS:]=header(LAST,1,LAST-32)
    path.write_bytes(data)
    if kind=="compact":
        start=34
        for a,b in PARTS:
            data[start*BS:a*BS]=b"\0"*((a-start)*BS);start=b+1
        data[start*BS:(LAST-32)*BS]=b"\0"*((LAST-32-start)*BS)
    return hashlib.sha256(data).hexdigest()
def expanded(path):
    data=path.read_bytes()
    magic,version,bs,size=struct.unpack_from("<8sIIQ",data)
    assert (magic,version,bs,size)==(b"NCLSPRS1",1,BS,SIZE)
    p=24;n=0;h=hashlib.sha256()
    while p+8<=len(data):
        kind,length=struct.unpack_from("<II",data,p);p+=8
        if kind==2:
            assert length==0 and n==size and p==len(data)
            return h.hexdigest()
        assert kind in (0,1) and length>0 and length%BS==0 and n+length<=size
        if kind==1:
            assert p+length<=len(data)
            h.update(data[p:p+length]);p+=length
        else:
            h.update(b"\0"*length)
        n+=length
    raise AssertionError("missing EOF")
def run_case(kind,index):
    firmware=t._find_ovmf()
    source=t.DISKS_DIR/f"capture-{kind}-source.raw"
    target=t.DISKS_DIR/f"capture-{kind}-fat.raw"
    out=t.LAB_DIR/f"capture-{kind}.img"
    expected=fixture(source,kind)
    boot=prepare_boot_disk(kind,t.VMFS_SERVER/"NetCloneApp.efi")
    with target.open("wb") as f:f.truncate(64*MIB)
    subprocess.run(["mkfs.fat","-F","32","-n","CAPTURE",str(target)],check=True)
    vars_fd=None
    if firmware.mode=="split":
        vars_fd=t.OVMF_DIR/f"CAPTURE_{index}_VARS.fd"
        shutil.copyfile(firmware.vars,vars_fd)
    port=5030+index
    cmd=t.qemu_cmd(name=f"capture-{kind}",firmware=firmware,vars_fd=vars_fd,
        vmfs_dir=t.VMFS_SERVER,disk_img=source,serial_port=port,
        mcast="239.0.0.1",link_port=1290+index,net_listen=True,
        mac=f"52:54:00:12:35:{index:02x}",mem_mb=512)
    attach_boot_disk(cmd,boot)
    cmd+=["-drive",f"if=virtio,format=raw,file={target}"]
    log=t.LOGS_DIR/f"capture_{kind}.txt"
    stop=threading.Event();stats={};sock=None
    with (t.LOGS_DIR/f"capture_{kind}_stderr.txt").open("wb") as err:
        proc=subprocess.Popen(cmd,stdout=subprocess.DEVNULL,stderr=err)
        try:
            sock=t._connect_tcp_with_retry(port,timeout_s=15)
            threading.Thread(target=t._serial_reader,args=(sock,log,stop,stats),daemon=True).start()
            wait_for_menu(kind,stats,proc);t._send_keys(sock,"1")
            t._wait_tail(stats,"Choose 1 or 2 (explicit",20)
            t._send_keys(sock,"2" if kind=="compact" else "1")
            t._wait_tail(stats,"Choice (press 0-",30)
            t._send_keys(sock,t._match_unique_virtual_disk(stats,SIZE))
            t._wait_tail(stats,"Select destination volume (",30)
            # Wait for the volume list, not the earlier physical-disk prompt.
            import time
            deadline=time.monotonic()+30
            while time.monotonic()<deadline:
                tail=stats.get("tail",b"").decode(errors="ignore").replace("\r","\n")
                section=tail.split("Select destination volume (")[-1]
                matches=re.findall(r"\[(\d)\] Filesystem volume:\s*Label:\s*CAPTURE\b",section)
                if len(matches)==1 and "Choice (press 0-" in section:break
                time.sleep(.05)
            else:raise AssertionError("cannot uniquely identify writable CAPTURE volume")
            t._send_keys(sock,matches[0])
            t._wait_tail(stats,"Type name only;",30);t._send_keys(sock,"capture\r")
            t._wait_tail(stats,"Choice 1 or 2 (no Enter):",30)
            t._send_keys(sock,"2" if kind=="compact" else "1")
            if kind=="compact":
                t._wait_tail(stats,"Press Z to authorize normalization",30);t._send_keys(sock,"Z")
            if kind=="refuse":
                t._wait_tail(stats,"CAPTURE_CAPACITY_REFUSED",90)
            else:
                t._wait_tail(stats,"CAPTURE_COMMITTED",120)
                if kind=="compact":t._wait_tail(stats,"normalized source stream SHA256",20)
                else:t._wait_tail(stats,"BACKUP FAST COMPLETE",20)
        finally:
            stop.set()
            if sock is not None:sock.close()
            if proc.poll() is None:proc.terminate()
            try:proc.wait(timeout=7)
            except subprocess.TimeoutExpired:proc.kill();proc.wait(timeout=7)
    listing=subprocess.run(["mdir","-i",str(target),"::/"],check=True,capture_output=True,text=True).stdout
    if kind=="refuse":
        assert subprocess.run(["mcopy","-i",str(target),"::/capture.img.pending",str(out)+".pending"],capture_output=True).returncode!=0
        assert subprocess.run(["mcopy","-i",str(target),"::/capture.img",str(out)],capture_output=True).returncode!=0
    else:
        subprocess.run(["mcopy","-i",str(target),"::/capture.img",str(out)],check=True)
        assert expanded(out)==expected
        assert out.stat().st_size<64*MIB
        pending=t.LAB_DIR/f"capture-{kind}.pending"
        assert subprocess.run(["mcopy","-i",str(target),"::/capture.img.pending",str(pending)],capture_output=True).returncode!=0
    print("QEMU_CAPTURE_PASS",kind,"source_bytes",SIZE,"stored_bytes",out.stat().st_size if out.exists() else 0,flush=True)
    return {"mode":kind,"expected":expected,"stored":out.stat().st_size if out.exists() else 0}
if __name__=="__main__":
    result=[run_case(kind,i) for i,kind in enumerate(("exact","compact","refuse"),1)]
    (t.LAB_DIR/"report_capture.json").write_text(json.dumps(result,indent=2))
