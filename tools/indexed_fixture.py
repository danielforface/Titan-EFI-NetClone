"""Independent TITANIX1 fixture for the actual mature EDK II executable."""
from pathlib import Path
import hashlib,struct,uuid,shutil
CHUNK=4*1024*1024
def digest(b):return hashlib.sha256(b).digest()
def repeated_lz4(byte,n):
    # One literal, overlapping offset-one match, five terminal literals.
    ext=n-1-5-4-15
    return bytes([0x1f,byte,1,0])+bytes([255])*(ext//255)+bytes([ext%255,0x50])+bytes([byte])*5
def build(source,bundle):
    source=Path(source);bundle=Path(bundle)
    if bundle.exists():shutil.rmtree(bundle)
    total=source.stat().st_size
    assert total>=6*CHUNK and total%CHUNK==0
    with source.open("r+b") as f:
        f.seek(CHUNK);f.write(bytes(CHUNK))
        f.write(bytes([83])*4096+bytes(CHUNK-4096))
        f.write(b"Z"*CHUNK)
    bundle.mkdir();entries=[];part=0;end=0;h=hashlib.sha256()
    with source.open("rb") as f:
        for i in range(total//CHUNK):
            raw=f.read(CHUNK);h.update(raw)
            if i==1:codec,payload=1,b""
            elif i==2:codec,payload=2,struct.pack(">III",1,0,4096)+raw[:4096]
            elif i==3:codec,payload=3,repeated_lz4(ord("Z"),CHUNK)
            else:codec,payload=0,raw
            if payload and end+len(payload)>CHUNK:part+=1;end=0
            if payload:
                with (bundle/f"part-{part:08}.bin").open("ab") as out:out.write(payload)
            entries.append(struct.pack(">QIIQII32s32s",i,part,codec,end,len(raw),len(payload),digest(raw),digest(payload)))
            end+=len(payload)
    header=struct.pack(">8sIIQQ32s16s",b"TITANIX1",1,512,total,CHUNK,h.digest(),uuid.UUID(int=343).bytes)
    m=header+struct.pack(">Q",len(entries))+b"".join(entries)
    (bundle/"manifest.tix").write_bytes(m+digest(m)+b"TICMIT01")
    return h.hexdigest()
