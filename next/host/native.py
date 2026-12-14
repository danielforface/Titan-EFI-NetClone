"""Host bridge to exactly the same freestanding C core used by the firmware self-test."""
import ctypes as C
from pathlib import Path
lib=C.CDLL(str(Path(__file__).resolve().parents[1]/"build/libtitan.so"))
P=C.c_void_p; U=C.c_uint; Z=C.c_size_t
lib.tn_gf_init.argtypes=[P]
lib.tn_fec_encode.argtypes=[P,U,U,Z,P,P]
lib.tn_fec_scratch.argtypes=[U,Z]; lib.tn_fec_scratch.restype=Z
lib.tn_fec_recover.argtypes=[P,U,U,Z,P,P,P,Z]
lib.tn_decode.argtypes=[U,P,Z,P,Z]
lib.tn_sha256.argtypes=[P,Z,P]; lib.tn_sha256.restype=None
class Packet(C.Structure):
    _fields_=[("session",C.c_uint64),("image_tag",C.c_uint64),("chunk",C.c_uint64),("block",C.c_uint32),("symbol",C.c_uint16),("k",C.c_uint16),("r",C.c_uint16),("length",C.c_uint16),("crc",C.c_uint32)]
lib.tn_pack.argtypes=[P,Z,C.POINTER(Packet),P]
lib.tn_unpack.argtypes=[C.POINTER(Packet),P,Z]
gf=C.create_string_buffer(256*257+4);lib.tn_gf_init(gf)
lib.tn_gf_set_backend.argtypes=[P,U]
BACKEND="avx2" if lib.tn_gf_set_backend(gf,1)==0 else "scalar"
def digest(data):
    out=C.create_string_buffer(32);lib.tn_sha256(data,len(data),out);return out.raw
def decode(codec, payload, expanded):
    if not 0<expanded<=4*1024*1024: raise ValueError("invalid length")
    out=C.create_string_buffer(expanded)
    if lib.tn_decode(codec,payload,len(payload),out,expanded): raise ValueError("invalid encoding")
    return out.raw
def encode_fec(data,k,r,s):
    if len(data)!=k*s: raise ValueError("data length")
    out=C.create_string_buffer(r*s)
    if lib.tn_fec_encode(gf,k,r,s,data,out):raise ValueError("FEC parameter")
    return out.raw
def recover(symbols,k,r,s):
    if len(symbols)!=k+r: raise ValueError("symbol count")
    if any(x is not None and len(x)!=s for x in symbols):raise ValueError("symbol length")
    if sum(x is not None for x in symbols)<k:return None
    if all(x is not None for x in symbols[:k]):return b"".join(symbols[:k])
    buf=C.create_string_buffer(b"".join(x if x is not None else bytes(s) for x in symbols),len(symbols)*s)
    present=(C.c_uint8*(k+r))(*(x is not None for x in symbols))
    sz=lib.tn_fec_scratch(r,s);scratch=C.create_string_buffer(sz)
    if lib.tn_fec_recover(gf,k,r,s,buf,present,scratch,sz)<0:return None
    return buf.raw[:k*s]
def packet(session,image,chunk,block,symbol,k,r,payload):
    p=Packet(session,image,chunk,block,symbol,k,r,len(payload),0)
    out=C.create_string_buffer(48+len(payload))
    if lib.tn_pack(out,len(out),C.byref(p),payload)<0:raise ValueError("packet encode")
    return out.raw
def parse(data):
    p=Packet()
    if lib.tn_unpack(C.byref(p),data,len(data)): raise ValueError("bad datagram")
    return p,data[48:]
class Manifest(C.Structure):
    _fields_=[("bytes",C.c_uint64),("chunk",C.c_uint64),("count",C.c_uint64),("sector",C.c_uint32),("source",C.c_uint8*32),("uuid",C.c_uint8*16),("index",P)]
class Object(C.Structure):
    _fields_=[("id",C.c_uint64),("offset",C.c_uint64),("part",C.c_uint32),("codec",C.c_uint32),("expanded",C.c_uint32),("stored",C.c_uint32),("digest",C.c_uint8*32),("payload_digest",C.c_uint8*32)]
lib.tn_manifest_open.argtypes=[C.POINTER(Manifest),P,Z]
lib.tn_manifest_at.argtypes=[C.POINTER(Manifest),C.c_uint64,C.POINTER(Object)]
lib.tn_object_decode.argtypes=[C.POINTER(Object),P,Z,P,Z]
class NativeManifest:
    def __init__(self,b):
        self.buf=C.create_string_buffer(b);self.m=Manifest()
        if lib.tn_manifest_open(C.byref(self.m),self.buf,len(b)):raise ValueError("native manifest rejected")
    def decode(self,i,p):
        o=Object()
        if lib.tn_manifest_at(C.byref(self.m),i,C.byref(o)):raise ValueError("native index rejected")
        out=C.create_string_buffer(o.expanded)
        if lib.tn_object_decode(C.byref(o),p,len(p),out,len(out)):raise ValueError("native object rejected")
        return out.raw
class RX(C.Structure):
    _fields_=[("session",C.c_uint64),("image",C.c_uint64),("chunk",C.c_uint64),("block",C.c_uint32),("k",C.c_uint16),("r",C.c_uint16),("bytes",C.c_uint16),("received",C.c_uint16),("symbols",P),("present",P)]
lib.tn_rx_init.argtypes=[C.POINTER(RX),C.c_uint64,C.c_uint64,C.c_uint64,C.c_uint32,U,U,U,P,Z,P,Z]
lib.tn_rx_offer.argtypes=[C.POINTER(RX),P,Z]
lib.tn_rx_finish.argtypes=[C.POINTER(RX),P,P,Z]
class Receiver:
    def __init__(self,session,image,chunk,block,k,r,s):
        self.rx=RX();self.buf=C.create_string_buffer((k+r)*s);self.present=(C.c_uint8*(k+r))()
        sz=lib.tn_fec_scratch(r,s);self.scratch=C.create_string_buffer(sz)
        if lib.tn_rx_init(C.byref(self.rx),session,image,chunk,block,k,r,s,self.buf,len(self.buf),self.present,len(self.present)):raise ValueError("RX init")
    def offer(self,p):return lib.tn_rx_offer(C.byref(self.rx),p,len(p))
    def finish(self):
        n=lib.tn_rx_finish(C.byref(self.rx),gf,self.scratch,len(self.scratch))
        if n<0:return None
        return self.buf.raw[:self.rx.k*self.rx.bytes]
lib.tn_encode_scratch.argtypes=[Z];lib.tn_encode_scratch.restype=Z
lib.tn_encode_exact.argtypes=[P,Z,U,P,Z,P,Z,C.POINTER(U),C.POINTER(Z)]
def encode_exact(data,sector):
    out=C.create_string_buffer(len(data));scratch=C.create_string_buffer(lib.tn_encode_scratch(len(data)))
    c=U();n=Z()
    if lib.tn_encode_exact(data,len(data),sector,out,len(out),scratch,len(scratch),C.byref(c),C.byref(n)):raise ValueError("exact encoding")
    return c.value,out.raw[:n.value]
