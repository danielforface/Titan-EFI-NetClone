#!/usr/bin/env python3
"""Real QEMU/OVMF mode-6 image reference hashing, no target disk writes.

This is a dedicated UEFI application test, separate from the multicast
restoration benchmark. It checks that the firmware hashes *expanded* original
image bytes, not merely that it displays a menu item.
"""
from __future__ import annotations

import json
import re
import shutil
import socket
import sys
import threading
import time
import subprocess
from pathlib import Path

ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT))
import test_runner as t

def run() -> int:
    firmware=t._find_ovmf()
    source=t.DISKS_DIR/"source.img"
    report=t.LAB_DIR/"report_image_hash.json"
    log=t.LOGS_DIR/"forensic_image_probe.txt"
    t.LOGS_DIR.mkdir(parents=True,exist_ok=True)
    expected=t._sha256(source)
    staged=t.VMFS_SERVER/"NetCloneApp.efi"
    if not staged.is_file() or t._sha256(staged)!=t._sha256(Path("NetCloneApp.efi")):
        raise RuntimeError("Source-image UEFI staging binary did not match expected EFI")
    vars_fd=t.OVMF_DIR/"OVMF_SERVER_VARS.fd" if firmware.mode=="split" else None
    cmd=t.qemu_cmd(name="netclone-image-hash-probe",firmware=firmware,
        vars_fd=vars_fd,vmfs_dir=t.VMFS_SERVER,disk_img=source,
        serial_port=5017,mcast="239.0.0.1",link_port=1281,
        net_listen=True,mac="52:54:00:12:34:41",mem_mb=512)
    err_path=t.LOGS_DIR/"forensic_image_probe_stderr.txt"
    stop=threading.Event()
    stats={}
    sock=None
    error=""
    result=""
    with err_path.open("wb") as err:
        proc=subprocess.Popen(cmd,stdout=subprocess.DEVNULL,stderr=err)
        try:
            sock=t._connect_tcp_with_retry(5017,timeout_s=12)
            worker=threading.Thread(target=t._serial_reader,
                args=(sock,log,stop,stats),daemon=True)
            worker.start()
            t._wait_tail(stats,"Choice (1-6):",timeout_s=60)
            t._send_keys(sock,"6")
            t._wait_tail(stats,"Select destination volume (",timeout_s=30)
            t._wait_tail(stats,"Choice (press 0-",timeout_s=30)
            t._send_keys(sock,"0")
            t._wait_tail(stats,"Select image file (",timeout_s=30)
            t._send_keys(sock,"0")
            t._wait_tail(stats,"BOOT_FORENSIC_IMAGE_EXPANDED_SHA256=",timeout_s=75)
            content=log.read_text(encoding="utf-8",errors="replace")
            matches=re.findall(
                r"BOOT_FORENSIC_IMAGE_EXPANDED_SHA256=([0-9a-f]{64}) bytes=(\d+) type=(RAW|SPARSE)",
                content)
            if not matches:
                raise RuntimeError("UEFI hash marker lacked exact digest, expanded length or type")
            result,size,typ=matches[-1]
            if typ!="RAW" or int(size)!=source.stat().st_size or result!=expected:
                raise RuntimeError("UEFI expanded SHA-256 was not equal to source image bytes")
            print("[qemu] IMAGE REFERENCE SHA256 verified against host bytes",flush=True)
        except Exception as ex:
            error=f"{type(ex).__name__}: {ex}"
        finally:
            stop.set()
            if sock is not None:
                sock.close()
            if proc.poll() is None:
                proc.terminate()
            try:proc.wait(timeout=7)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait(timeout=7)
    data={"success":not error,"error":error,
          "expected_image_sha256":expected,
          "uefi_expanded_image_sha256":result,
          "image_log":str(log)}
    report.write_text(json.dumps(data,indent=2),encoding="utf-8")
    print(json.dumps(data,indent=2),flush=True)
    return 0 if not error else 1

if __name__=="__main__":
    sys.exit(run())
