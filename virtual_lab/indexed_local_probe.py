#!/usr/bin/env python3
"""Real legacy-shell local restore of a NEXT bundle onto dirty virtual disk."""
from pathlib import Path
import json,sys,threading,subprocess,re,time,shutil
ROOT=Path(__file__).resolve().parents[1];sys.path.insert(0,str(ROOT))
import test_runner as t
from tools.indexed_fixture import build
def main():
    source=t.DISKS_DIR/"source.img";target=t.DISKS_DIR/"dest.img"
    bundle=t.VMFS_SERVER/"next-fixture"
    expected=build(source,bundle)
    (t.VMFS_SERVER/"source.img").unlink(missing_ok=True)
    with target.open("r+b") as f:
        for _ in range(target.stat().st_size//(1024*1024)):f.write(b"\xcc"*(1024*1024))
    fw=t._find_ovmf();vars_fd=None
    if fw.mode=="split":
        vars_fd=t.OVMF_DIR/"INDEXED_LOCAL_VARS.fd";shutil.copyfile(t.OVMF_DIR/"OVMF_SERVER_VARS.fd",vars_fd)
    cmd=t.qemu_cmd(name="indexed-local",firmware=fw,vars_fd=vars_fd,
        vmfs_dir=t.VMFS_SERVER,disk_img=target,serial_port=5051,mcast="239.0.0.1",
        link_port=1301,net_listen=True,mac="52:54:00:12:35:51",mem_mb=512)
    log=t.LOGS_DIR/"indexed_local.txt";stop=threading.Event();stats={};sock=None
    with (t.LOGS_DIR/"indexed_local_stderr.txt").open("wb") as err:
        proc=subprocess.Popen(cmd,stdout=subprocess.DEVNULL,stderr=err)
        try:
            sock=t._connect_tcp_with_retry(5051,timeout_s=15)
            threading.Thread(target=t._serial_reader,args=(sock,log,stop,stats),daemon=True).start()
            t._wait_tail(stats,"Choice (1-6):",60);t._send_keys(sock,"2")
            t._wait_tail(stats,"Choose 1 or 2 (explicit",30);t._send_keys(sock,"2")
            t._wait_tail(stats,"Post-restore boot audit:",30);t._send_keys(sock,"1")
            t._wait_tail(stats,"Select destination volume (",30)
            t._wait_tail(stats,"Choice (press 0-",30);t._send_keys(sock,"0")
            t._wait_tail(stats,"Select image file",60)
            # Unique catalogue entry is the real NEXT bundle, not an .img.
            time.sleep(.2);t._send_keys(sock,"0")
            t._wait_tail(stats,"Select physical disk",120)
            t._wait_tail(stats,"Choice (press 0-",30)
            t._send_keys(sock,t._match_unique_virtual_disk(stats,target.stat().st_size))
            t._wait_tail(stats,"Press uppercase W",30);t._send_keys(sock,"W")
            t._wait_tail(stats,"RESTORE VERIFIED COMPLETE",120)
        finally:
            stop.set()
            if sock:sock.close()
            if proc.poll() is None:proc.terminate()
            try:proc.wait(7)
            except subprocess.TimeoutExpired:proc.kill();proc.wait(7)
    assert t._sha256(target)==expected==t._sha256(source)
    txt=log.read_text(errors="replace")
    assert "INDEXED_IMAGE_OPEN" in txt
    m=re.search(r"LOCAL_SPARSE_BATCH records=(\d+) writeCalls=(\d+) committed=(\d+) status=Success",txt)
    assert m and int(m[3])==target.stat().st_size and int(m[2])<int(m[1])
    result={"source_sha256":expected,"target_sha256":t._sha256(target),"records":int(m[1]),"write_calls":int(m[2]),"qemu":True}
    (t.LAB_DIR/"report_indexed_local.json").write_text(json.dumps(result,indent=2)+"\n")
    print("TITAN_INDEXED_LOCAL_PASS",result,flush=True)
if __name__=="__main__":main()
