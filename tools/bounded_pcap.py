"""Export bounded, packet-aligned head/tail diagnostics from synthetic classic PCAPs.
Never use on real classroom or customer traffic. No payload analysis.
"""
import argparse
from collections import deque
import json
from pathlib import Path
import struct

MAGIC = {b"\xd4\xc3\xb2\xa1":"<", b"\xa1\xb2\xc3\xd4":">",
         b"\x4d\x3c\xb2\xa1":"<", b"\xa1\xb2\x3c\x4d":">"}
MAX_RECORD = 262144
MAX_FILES = 4
PER_FILE = 4 * 1024 * 1024

def summarize(src, out, limit=PER_FILE):
    if limit < 128 or limit > PER_FILE:
        raise ValueError("invalid export budget")
    report = {"file":src.name,"original_bytes":src.stat().st_size,"packets":0,"exported_bytes":0,"status":"ok"}
    head = bytearray();tail = deque();tail_bytes = 0
    head_budget = (limit-24)//4; tail_budget=limit-24-head_budget
    with src.open("rb") as f:
        header=f.read(24)
        if len(header)!=24 or header[:4] not in MAGIC:
            report["status"]="unsupported/truncated global header";return report
        endian=MAGIC[header[:4]]
        while True:
            rec=f.read(16)
            if not rec:break
            if len(rec)!=16:
                report["status"]="truncated record";break
            _,_,n,orig=struct.unpack(endian+"IIII",rec)
            if n>MAX_RECORD or n>orig:
                report["status"]="invalid record length";break
            payload=f.read(n)
            if len(payload)!=n:
                report["status"]="truncated payload";break
            report["packets"]+=1
            packet=rec+payload
            if not tail and len(head)+len(packet)<=head_budget:
                head.extend(packet);continue
            if len(packet)>tail_budget:
                continue
            tail.append(packet);tail_bytes+=len(packet)
            while tail_bytes>tail_budget:
                tail_bytes-=len(tail.popleft())
    out.write_bytes(header+head+b"".join(tail))
    report["exported_bytes"]=out.stat().st_size
    assert report["exported_bytes"]<=limit
    return report

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument("input",type=Path);p.add_argument("output",type=Path)
    a=p.parse_args();a.output.mkdir(exist_ok=False)
    files=sorted(a.input.glob("*.pcap"))
    reports=[summarize(src,a.output/src.name) for src in files[:MAX_FILES]]
    (a.output/"summary.json").write_text(json.dumps({"captures":reports,"omitted_files":len(files[MAX_FILES:]),"capture_budget_bytes":MAX_FILES*PER_FILE},indent=2)+"\n")
if __name__=="__main__":main()
