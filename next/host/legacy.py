"""Import complete legacy NCLSPRS1 or explicitly sized RAW multipart files.

No physical devices. Read-only legacy input; new bundle only. Two streaming
passes, no expanded temporary disk. Legacy omitted bytes cannot be recovered.
"""
from __future__ import annotations
import argparse, hashlib, re, struct, uuid
from pathlib import Path
from .image import (MAGIC, END, HEADER, ENTRY, COUNT, MAX_CHUNK, MAX_INDEX,
                    MAX_PART, Image, regular, sync, sync_dir, part_path, encode, sha)
LEGACY=struct.Struct("<8sIIQ")
REC=struct.Struct("<II")
class Parts:
    def __init__(self,base):
        self.base=Path(base);regular(self.base)
        if self.base.with_name(self.base.name+".pending").exists():raise ValueError("legacy pending image")
        self.paths=[self.base];found={}
        for p in self.base.parent.iterdir():
            m=re.fullmatch(re.escape(self.base.name)+r"\.p([0-9]{3})",p.name,re.I)
            if m:
                n=int(m.group(1))
                if n==0 or n in found:raise ValueError("ambiguous part numbering")
                regular(p);found[n]=p
        if sorted(found)!=list(range(1,len(found)+1)):raise ValueError("missing legacy multipart segment")
        self.paths.extend(found[n] for n in sorted(found))
        self.size=sum(p.stat().st_size for p in self.paths)
        self.f=None;self.i=0
    def __enter__(self):return self
    def __exit__(self,*_):
        if self.f:self.f.close()
    def read(self,n):
        out=bytearray()
        while len(out)<n:
            if self.f is None:
                if self.i>=len(self.paths):break
                self.f=self.paths[self.i].open("rb");self.i+=1
            b=self.f.read(n-len(out))
            if b:out.extend(b)
            else:self.f.close();self.f=None
        return bytes(out)
    def exact(self,n):
        b=self.read(n)
        if len(b)!=n:raise ValueError("legacy image truncated")
        return b
def geometry(base,raw_bytes,sector):
    with Parts(base) as r:
        h=r.read(LEGACY.size)
        if h[:8]==b"NCLSPRS1":
            if len(h)!=LEGACY.size:raise ValueError("truncated sparse header")
            _,v,s,n=LEGACY.unpack(h)
            if v!=1 or s not in (512,4096) or not n or n%s:raise ValueError("invalid sparse geometry")
            if raw_bytes is not None:raise ValueError("RAW flag on sparse input")
            return n,s,True
        if raw_bytes is None or sector not in (512,4096) or raw_bytes<=0 or raw_bytes%sector or r.size!=raw_bytes:
            raise ValueError("RAW requires explicit expected full source bytes and sector")
        return raw_bytes,sector,False
def chunks(base,total,sector,sparse,chunk):
    with Parts(base) as r:
        if not sparse:
            if r.size!=total:raise ValueError("RAW size changed")
            for off in range(0,total,chunk):yield r.exact(min(chunk,total-off))
            if r.read(1):raise ValueError("trailing RAW bytes")
            return
        if r.exact(LEGACY.size)!=LEGACY.pack(b"NCLSPRS1",1,sector,total):raise ValueError("header changed")
        produced=0;remaining=0;kind=0
        while produced<total:
            buf=bytearray()
            want=min(chunk,total-produced)
            while len(buf)<want:
                if not remaining:
                    kind,remaining=REC.unpack(r.exact(REC.size))
                    if kind not in (0,1) or not remaining or remaining%sector or remaining>total-produced-len(buf):
                        raise ValueError("invalid or early sparse record")
                n=min(want-len(buf),remaining)
                buf.extend(r.exact(n) if kind==1 else bytes(n));remaining-=n
            produced+=len(buf);yield bytes(buf)
        if remaining or REC.unpack(r.exact(REC.size))!=(2,0) or r.read(1):raise ValueError("missing EOF or trailing sparse bytes")
def convert(base,out,raw_bytes=None,sector=512,chunk=MAX_CHUNK,part_limit=1024**3):
    base=Path(base);out=Path(out)
    total,sector,sparse=geometry(base,raw_bytes,sector)
    if not sector<=chunk<=MAX_CHUNK or chunk%sector or not chunk<=part_limit<=MAX_PART:raise ValueError("invalid output geometry")
    count=(total+chunk-1)//chunk
    if count*ENTRY.size>MAX_INDEX:raise ValueError("index exceeds limit")
    if out.exists():raise ValueError("destination must not exist")
    # Validate complete legacy stream before creating any output.
    pre=hashlib.sha256()
    for b in chunks(base,total,sector,sparse,chunk):pre.update(b)
    source=pre.digest()
    out.mkdir()
    header=HEADER.pack(MAGIC,1,sector,total,chunk,source,uuid.uuid4().bytes)
    with (out/"capture.header").open("xb") as f:f.write(header);sync(f)
    sync_dir(out)
    h=hashlib.sha256();entries=[];part=end=0
    with (out/"capture.journal").open("xb") as journal:
        for i,b in enumerate(chunks(base,total,sector,sparse,chunk)):
            h.update(b);codec,payload=encode(b,sector)
            if payload and end+len(payload)>part_limit:part+=1;end=0
            if payload:
                with part_path(out,part).open("ab") as f:
                    if f.tell()!=end:raise ValueError("part offset mismatch")
                    f.write(payload);sync(f)
            e=ENTRY.pack(i,part,codec,end,len(b),len(payload),sha(b),sha(payload))
            journal.write(e+sha(e));sync(journal);entries.append(e);end+=len(payload)
    if len(entries)!=count or h.digest()!=source:raise ValueError("legacy input changed")
    # Independent decode before publishing a manifest, including every part hash.
    from .image import expanded
    verify=hashlib.sha256()
    for e in entries:verify.update(expanded(out,ENTRY.unpack(e)))
    if verify.digest()!=source:raise ValueError("conversion verification failed")
    manifest=header+COUNT.pack(count)+b"".join(entries)
    with (out/"manifest.pending").open("xb") as f:f.write(manifest+sha(manifest)+END);sync(f)
    import os
    os.link(out/"manifest.pending",out/"manifest.tix");sync_dir(out)
    (out/"manifest.pending").unlink();sync_dir(out)
    return Image(out)
if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__);p.add_argument("legacy");p.add_argument("bundle");p.add_argument("--raw-bytes",type=int);p.add_argument("--sector",type=int,default=512)
    a=p.parse_args();im=convert(a.legacy,a.bundle,a.raw_bytes,a.sector)
    print("LEGACY_IMPORT_VERIFIED",im.verify(),im.stats())
