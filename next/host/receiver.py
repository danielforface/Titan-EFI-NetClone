"""Durable, file-only target receiver. Linux reference adapter, not firmware.
Each job is bound to one trusted manifest and one exclusively created regular file.
The journal is a recovery hint; every recorded chunk is re-read before reuse.
"""
from __future__ import annotations
import fcntl, hashlib, os, stat, struct, uuid
from pathlib import Path
from .image import sync, sync_dir, sha

HEADER=struct.Struct(">8s32s16sQQQ")
REC=struct.Struct(">Q32s32s")
MAGIC=b"TNRXJOB1"
COMMIT=b"TNRXEND1"

def open_regular(path,flags):
    fd=os.open(path,flags|os.O_NOFOLLOW|os.O_CLOEXEC|os.O_NONBLOCK,0o600)
    if not stat.S_ISREG(os.fstat(fd).st_mode):
        os.close(fd);raise ValueError("only regular target files permitted")
    return os.fdopen(fd,"r+b" if flags & os.O_RDWR else "rb",buffering=0)

def write_all(f,data):
    view=memoryview(data)
    while view:
        n=f.write(view)
        if not n:raise OSError("short write")
        view=view[n:]

class DurableReceiver:
    def __init__(self,root,im,*,create=False):
        self.root=Path(root);self.im=im;self.done=set();self.committed=False
        self.target=self.journal=self.lock=None
        try:
            if create:self.root.mkdir(mode=0o700)
            if not self.root.is_dir() or self.root.is_symlink():raise ValueError("invalid job directory")
            self.lock=open_regular(self.root/"lock",os.O_RDWR|os.O_CREAT)
            fcntl.flock(self.lock,fcntl.LOCK_EX|fcntl.LOCK_NB)
            if create:
                self.target=open_regular(self.root/"target.disk",os.O_RDWR|os.O_CREAT|os.O_EXCL)
                self.target.truncate(im.total);sync(self.target)
                st=os.fstat(self.target.fileno())
                self.header=HEADER.pack(MAGIC,im.manifest_hash,uuid.uuid4().bytes,st.st_dev,st.st_ino,im.total)
                with open_regular(self.root/"job.header",os.O_RDWR|os.O_CREAT|os.O_EXCL) as f:
                    write_all(f,self.header+sha(self.header));sync(f)
                self.journal=open_regular(self.root/"progress.journal",os.O_RDWR|os.O_CREAT|os.O_EXCL)
                sync(self.journal);sync_dir(self.root)
            else:
                with open_regular(self.root/"job.header",os.O_RDONLY) as f:
                    h=f.read(HEADER.size+33)
                if len(h)!=HEADER.size+32 or sha(h[:-32])!=h[-32:]:raise ValueError("job header integrity")
                self.header=h[:-32];magic,image,job,dev,ino,total=HEADER.unpack(self.header)
                if magic!=MAGIC or image!=im.manifest_hash or total!=im.total:raise ValueError("job/manifest mismatch")
                self.target=open_regular(self.root/"target.disk",os.O_RDWR)
                st=os.fstat(self.target.fileno())
                if (st.st_dev,st.st_ino,st.st_size)!=(dev,ino,total):raise ValueError("target identity/geometry mismatch")
                self.journal=open_regular(self.root/"progress.journal",os.O_RDWR)
                self._replay()
                if (self.root/"verified.commit").exists():
                    with open_regular(self.root/"verified.commit",os.O_RDONLY) as f:
                        marker=f.read(80)
                    if marker!=self._marker() or self.missing() or self._fullhash()!=im.source:raise ValueError("committed target changed")
                    self.committed=True
        except BaseException:
            self.close();raise
    def _read_chunk(self,i):
        e=self.im.entries[i];self.target.seek(i*self.im.chunk);return self.target.read(e[4])
    def _replay(self):
        self.journal.seek(0);records=set();offset=0
        while True:
            b=self.journal.read(REC.size)
            if not b:break
            if len(b)!=REC.size:
                self.journal.truncate(offset);sync(self.journal);break
            i,digest,check=REC.unpack(b)
            if check!=sha(self.header+b[:-32]) or i>=len(self.im.entries) or digest!=self.im.entries[i][6]:
                raise ValueError("invalid progress journal record")
            records.add(i);offset+=REC.size
        self.done={i for i in records if sha(self._read_chunk(i))==self.im.entries[i][6]}
        self.journal.seek(0,os.SEEK_END)
    def missing(self):
        return sorted(set(range(len(self.im.entries)))-self.done)
    def put(self,i,stored,*,after_flush=None):
        if self.committed:raise ValueError("job already committed")
        if not 0<=i<len(self.im.entries):raise ValueError("chunk id")
        data=self.im.native.decode(i,stored)
        if i in self.done and sha(self._read_chunk(i))==self.im.entries[i][6]:return False
        self.done.discard(i)
        self.target.seek(i*self.im.chunk);write_all(self.target,data);sync(self.target)
        if sha(self._read_chunk(i))!=self.im.entries[i][6]:raise IOError("chunk readback mismatch")
        if after_flush:after_flush()
        payload=struct.pack(">Q32s",i,self.im.entries[i][6])
        self.journal.seek(0,os.SEEK_END);write_all(self.journal,payload+sha(self.header+payload));sync(self.journal)
        self.done.add(i);return True
    def _fullhash(self):
        if os.fstat(self.target.fileno()).st_size!=self.im.total:raise ValueError("target geometry changed")
        self.target.seek(0)
        h=hashlib.sha256()
        left=self.im.total
        while left:
            b=self.target.read(min(1024**2,left))
            if not b:raise IOError("short target")
            h.update(b);left-=len(b)
        if os.fstat(self.target.fileno()).st_size!=self.im.total:raise ValueError("target geometry changed")
        return h.digest()
    def _marker(self):
        return COMMIT+sha(self.header)+self.im.source
    def finish(self):
        if self.missing():raise ValueError("incomplete target")
        sync(self.target)
        if self._fullhash()!=self.im.source:raise ValueError("full readback mismatch")
        if self.committed:return False
        # O_EXCL for pending name; remove only a stale private job pending marker.
        pending=self.root/"verified.pending"
        if pending.exists():
            with open_regular(pending,os.O_RDONLY):pass
            pending.unlink()
        with open_regular(pending,os.O_RDWR|os.O_CREAT|os.O_EXCL) as f:
            write_all(f,self._marker());sync(f)
        os.link(pending,self.root/"verified.commit");sync_dir(self.root)
        pending.unlink();sync_dir(self.root)
        self.committed=True;return True
    def close(self):
        for name in ("journal","target","lock"):
            f=getattr(self,name,None)
            if f:f.close();setattr(self,name,None)
    def __enter__(self):return self
    def __exit__(self,*args):self.close()

def main():
    import argparse,json
    from .image import Image
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("image",type=Path);p.add_argument("job",type=Path)
    p.add_argument("--create",action="store_true",help="exclusive new private job directory")
    a=p.parse_args();im=Image(a.image)
    with DurableReceiver(a.job,im,create=a.create) as r:
        missing=r.missing()
        for i in missing:r.put(i,im.stored(i))
        r.finish()
        print(json.dumps({"verified":r.committed,"repaired_chunks":len(missing),"target_sha256":im.source.hex()}))
if __name__=="__main__":main()
