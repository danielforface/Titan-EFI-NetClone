import ctypes as C,hashlib,random,unittest
from host.native import lib
class Context(C.Structure):
    _fields_=[("h",C.c_uint32*8),("bytes",C.c_uint64),("buf",C.c_uint8*64),("used",C.c_size_t)]
class StreamHash(unittest.TestCase):
    def test_chunk_boundaries(self):
        r=random.Random(343)
        lib.tn_sha256_init.argtypes=[C.POINTER(Context)]
        lib.tn_sha256_update.argtypes=[C.POINTER(Context),C.c_void_p,C.c_size_t]
        lib.tn_sha256_final.argtypes=[C.POINTER(Context),C.c_void_p]
        for n in (0,1,55,56,63,64,65,119,120,127,128,129,4096,1024*1024+7):
            data=r.randbytes(n)
            for step in (1,63,64,65,4096):
                if n>4096 and step==1:continue
                c=Context();out=C.create_string_buffer(32);lib.tn_sha256_init(C.byref(c))
                lib.tn_sha256_update(C.byref(c),None,0)
                for i in range(0,n,step):
                    b=data[i:i+step];lib.tn_sha256_update(C.byref(c),b,len(b))
                lib.tn_sha256_final(C.byref(c),out)
                self.assertEqual(out.raw,hashlib.sha256(data).digest())
