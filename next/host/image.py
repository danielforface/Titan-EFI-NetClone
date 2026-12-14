"""TITAN Indexed Image prototype v1. Exact mode only; regular files, never block devices."""
from __future__ import annotations
import argparse, ctypes as C, ctypes.util, hashlib, json, os, stat, struct, uuid
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
from collections import deque
from .native import decode, NativeManifest, encode_exact
MAGIC=b"TITANIX1"; END=b"TICMIT01"
HEADER=struct.Struct(">8sIIQQ32s16s")
ENTRY=struct.Struct(">QIIQII32s32s")
COUNT=struct.Struct(">Q")
HASH=32; JOURNAL=ENTRY.size+HASH
MAX_CHUNK=4*1024*1024
MAX_INDEX=64*1024*1024
MAX_PART=(4*1024**3)-1024**2
RAW,ZERO,SPARSE,LZ4=range(4)
def sha(x):return hashlib.sha256(x).digest()
def fail(s):raise ValueError(s)
def regular(path):
    if not stat.S_ISREG(os.stat(path,follow_symlinks=False).st_mode):fail("regular file required; physical disk access prohibited")
def sync(f):f.flush();os.fsync(f.fileno())
def sync_dir(path):
    fd=os.open(path,os.O_DIRECTORY);os.fsync(fd);os.close(fd)
def read_n(f,n):
    data=f.read(n)
    if len(data)!=n:fail("unexpected EOF")
    return data
def filehash(path):
    regular(path)
    with open(path,"rb") as f:return hashlib.file_digest(f,"sha256").digest()
def part_path(root,idx):return root/f"part-{idx:08d}.bin"
def geometry(h):
    m,v,sector,total,chunk,source,uid=HEADER.unpack(h)
    if m!=MAGIC or v!=1 or sector not in (512,4096) or not total or total%sector or not sector<=chunk<=MAX_CHUNK or chunk%sector:fail("invalid image geometry")
    count=(total+chunk-1)//chunk
    if count*ENTRY.size>MAX_INDEX:fail("index exceeds prototype limit")
    return sector,total,chunk,source,uid,count
def lz4_encoder():
    name=ctypes.util.find_library("lz4")
    if not name:return None
    l=C.CDLL(name);l.LZ4_compressBound.argtypes=[C.c_int];l.LZ4_compressBound.restype=C.c_int
    l.LZ4_compress_default.argtypes=[C.c_void_p,C.c_void_p,C.c_int,C.c_int];l.LZ4_compress_default.restype=C.c_int
    def compress(data):
        cap=l.LZ4_compressBound(len(data));out=C.create_string_buffer(cap)
        n=l.LZ4_compress_default(data,out,len(data),cap)
        return out.raw[:n] if n>0 else data
    return compress
COMPRESS=lz4_encoder()
def encode(data,sector):
    return encode_exact(data,sector)
def validate_entry(e,i,total,chunk,lastpart,lastend):
    cid,part,codec,off,raw,stored,dh,ph=e
    if cid!=i or raw!=min(chunk,total-i*chunk) or not 0<raw<=MAX_CHUNK or codec not in (RAW,ZERO,SPARSE,LZ4):fail("entry geometry")
    if stored>raw or (codec==ZERO)!=(stored==0) or (codec==RAW and stored!=raw):fail("invalid stored size")
    if part==lastpart:
        if off!=lastend:fail("noncontiguous part")
    elif part!=lastpart+1 or off!=0 or not stored:fail("part order")
    if off+stored>MAX_PART:fail("part bound")
    return part,off+stored
def payload(root,e):
    _,part,codec,off,raw,stored,dh,ph=e
    if not stored:data=b""
    else:
        p=part_path(root,part);regular(p)
        with open(p,"rb") as f:f.seek(off);data=read_n(f,stored)
    if sha(data)!=ph:fail("stored hash mismatch")
    return data
def expanded(root,e):
    data=decode(e[2],payload(root,e),e[4])
    if sha(data)!=e[6]:fail("expanded hash mismatch")
    return data
class Interrupted(RuntimeError):pass
def prepared(f, start, count, total, chunk, sector, workers):
    """Bounded read/encode pipeline, always yield in canonical chunk order."""
    def work(raw):
        codec,stored=encode(raw,sector)
        return len(raw),codec,stored,sha(raw),sha(stored)
    if workers==1:
        for i in range(start,count):yield work(read_n(f,min(chunk,total-i*chunk)))
        return
    pending=deque()
    with ThreadPoolExecutor(max_workers=workers) as pool:
        for i in range(start,count):
            pending.append(pool.submit(work,read_n(f,min(chunk,total-i*chunk))))
            if len(pending)>=2*workers:yield pending.popleft().result()
        while pending:yield pending.popleft().result()

def capture(src,root,chunk=1024**2,sector=512,part_limit=1024**3,stop_after=None,workers=1):
    src=Path(src);root=Path(root);regular(src)
    if not 1<=workers<=4:fail("workers must be 1..4")
    if not chunk<=part_limit<=MAX_PART:fail("invalid part limit")
    size=src.stat().st_size;source=filehash(src)
    if root.exists() and not root.is_dir():fail("output not directory")
    root.mkdir(exist_ok=True)
    hpath=root/"capture.header";jpath=root/"capture.journal";manifest=root/"manifest.tix"
    if manifest.exists():fail("committed image is immutable")
    if not hpath.exists():
        if any(root.iterdir()):fail("unrecognized nonempty output")
        h=HEADER.pack(MAGIC,1,sector,size,chunk,source,uuid.uuid4().bytes)
        geometry(h)
        with hpath.open("xb") as f:f.write(h);sync(f)
        sync_dir(root)
    else:
        h=hpath.read_bytes()
        if len(h)!=HEADER.size:fail("bad capture header")
    s,total,ch,expected,uid,count=geometry(h)
    if (s,total,ch,expected)!=(sector,size,chunk,source):fail("source changed or geometry mismatch; resume refused")
    entries=[];part=0;end=0
    # Validate journal and every acknowledged object. A torn final journal record is not committed.
    if not jpath.exists():
        with jpath.open("xb") as j:sync(j)
        sync_dir(root)
    regular(jpath)
    with jpath.open("r+b") as j:
        while True:
            rec=j.read(JOURNAL)
            if not rec:break
            if len(rec)<JOURNAL:j.truncate(len(entries)*JOURNAL);sync(j);break
            if sha(rec[:ENTRY.size])!=rec[ENTRY.size:]:fail("journal checksum invalid")
            if len(entries)>=count:fail("extra journal record")
            e=ENTRY.unpack(rec[:ENTRY.size]);part,end=validate_entry(e,len(entries),total,ch,part,end)
            expanded(root,e);entries.append(e)
    # Orphan bytes may have reached disk before the corresponding journal entry.
    for p in sorted(root.glob("part-*.bin")):
        regular(p)
        idx=int(p.stem.split("-")[1])
        if idx>part: p.unlink()
        elif idx==part:
            if p.stat().st_size<end:fail("part truncated")
            with p.open("r+b") as f:f.truncate(end);sync(f)
    sync_dir(root)
    with src.open("rb") as f,jpath.open("ab") as j:
        f.seek(len(entries)*ch)
        for raw_size,codec,stored,raw_hash,stored_hash in prepared(f,len(entries),count,total,ch,s,workers):
            i=len(entries)
            if len(stored)>part_limit:fail("object exceeds part size")
            if stored and end+len(stored)>part_limit:part+=1;end=0
            e=(i,part,codec,end,raw_size,len(stored),raw_hash,stored_hash)
            if stored:
                p=part_path(root,part);new=not p.exists()
                with p.open("ab") as dst:
                    if dst.tell()!=end:fail("part offset mismatch")
                    dst.write(stored);sync(dst)
                if new:sync_dir(root)
            rec=ENTRY.pack(*e);j.write(rec+sha(rec));sync(j);entries.append(e);end+=len(stored)
            if stop_after is not None and len(entries)>=stop_after:raise Interrupted("injected capture interruption")
    # Prove the expansion corresponds to the original preflight source hash.
    full=hashlib.sha256()
    for e in entries:full.update(expanded(root,e))
    if full.digest()!=source or filehash(src)!=source:fail("capture/source changed")
    expected_parts={}
    for e in entries:
        if e[5]:expected_parts[e[1]]=e[3]+e[5]
    if set(root.glob("part-*.bin"))!={part_path(root,p) for p in expected_parts}:fail("unexpected part before commit")
    for p,n in expected_parts.items():
        if part_path(root,p).stat().st_size!=n:fail("part length mismatch before commit")
    content=h+COUNT.pack(count)+b"".join(ENTRY.pack(*e) for e in entries)
    temp=root/"manifest.pending"
    with temp.open("wb") as f:f.write(content+sha(content)+END);sync(f)
    os.link(temp,manifest) # publish once, never overwrite existing committed image
    sync_dir(root);temp.unlink();sync_dir(root)
    return Image(root)
class Image:
    def __init__(self,root):
        self.root=Path(root);p=self.root/"manifest.tix";regular(p)
        if not HEADER.size+8+40<=p.stat().st_size<=MAX_INDEX+HEADER.size+48:fail("manifest size")
        b=p.read_bytes()
        if b[-8:]!=END or sha(b[:-40])!=b[-40:-8]:fail("manifest commit hash")
        self.header=b[:HEADER.size]
        self.sector,self.total,self.chunk,self.source,self.uid,count=geometry(self.header)
        if COUNT.unpack_from(b,HEADER.size)[0]!=count or len(b)!=HEADER.size+8+count*ENTRY.size+40:fail("manifest count/length")
        self.manifest_hash=sha(b)
        self.native=NativeManifest(b)
        self.entries=[];part=end=0
        sizes={}
        for i in range(count):
            e=ENTRY.unpack_from(b,HEADER.size+8+i*ENTRY.size)
            part,end=validate_entry(e,i,self.total,self.chunk,part,end)
            if e[5]:sizes[part]=end
            self.entries.append(e)
        for p,size in sizes.items():
            pp=part_path(self.root,p);regular(pp)
            if pp.stat().st_size!=size:fail("part length mismatch")
        if set(self.root.glob("part-*.bin"))!={part_path(self.root,p) for p in sizes}:fail("unexpected part")
    def read(self,i):return self.native.decode(i,self.stored(i))
    def stored(self,i):return payload(self.root,self.entries[i])
    def verify(self):
        h=hashlib.sha256()
        for e in self.entries:h.update(expanded(self.root,e))
        if h.digest()!=self.source:fail("expanded source digest mismatch")
        return h.hexdigest()
    def stats(self):
        return {"expanded":self.total,"payload":sum(e[5] for e in self.entries),"manifest_bytes":(self.root/"manifest.tix").stat().st_size,"chunks":len(self.entries),"codecs":{str(c):sum(e[2]==c for e in self.entries) for c in range(4)}}
    def restore(self,dest):
        dest=Path(dest)
        with dest.open("xb") as f:
            for i in range(len(self.entries)):f.write(self.read(i))
            sync(f)
        if filehash(dest)!=self.source:fail("readback mismatch")
        return self.source.hex()
def main():
    p=argparse.ArgumentParser(description=__doc__);sp=p.add_subparsers(dest="cmd",required=True)
    c=sp.add_parser("capture");c.add_argument("source");c.add_argument("bundle");c.add_argument("--chunk",type=int,default=1024**2);c.add_argument("--sector",type=int,default=512);c.add_argument("--part-limit",type=int,default=1024**3);c.add_argument("--workers",type=int,choices=range(1,5),default=1)
    for cmd in ("verify","info","restore"):
        s=sp.add_parser(cmd);s.add_argument("bundle")
        if cmd=="restore":s.add_argument("target")
    a=p.parse_args()
    if a.cmd=="capture":print(json.dumps(capture(a.source,a.bundle,a.chunk,a.sector,a.part_limit,workers=a.workers).stats(),indent=2))
    else:
        im=Image(a.bundle)
        if a.cmd=="restore":print(im.restore(a.target))
        elif a.cmd=="verify":print(im.verify())
        else:print(json.dumps(im.stats(),indent=2))
if __name__=="__main__":main()
