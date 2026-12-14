import hashlib, os, random, struct, tempfile, unittest
from pathlib import Path
from host.image import *
from host.native import digest, decode, NativeManifest, encode_exact
from host.fleet import fixture
class ImageTests(unittest.TestCase):
    def setUp(self):
        self.t=tempfile.TemporaryDirectory();self.root=Path(self.t.name);self.src=self.root/"s";fixture(self.src,8,65536);self.bundle=self.root/"im"
    def tearDown(self):self.t.cleanup()
    def cap(self,**kw):return capture(self.src,self.bundle,chunk=65536,part_limit=65536,**kw)
    def test_exact_all_codecs_multipart_and_no_overwrite(self):
        im=self.cap()
        self.assertEqual(im.verify(),filehash(self.src).hex())
        self.assertEqual(set(e[2] for e in im.entries),{0,1,2,3})
        self.assertGreater(len(list(self.bundle.glob("part-*.bin"))),1)
        dest=self.root/"target";im.restore(dest);self.assertEqual(dest.read_bytes(),self.src.read_bytes())
        with self.assertRaises(FileExistsError):im.restore(dest)
        with self.assertRaises(ValueError):self.cap()
    def test_parallel_identical_payload_and_resume(self):
        one=self.cap()
        out=self.root/"parallel"
        with self.assertRaises(Interrupted):capture(self.src,out,chunk=65536,part_limit=65536,workers=4,stop_after=3)
        many=capture(self.src,out,chunk=65536,part_limit=65536,workers=2)
        self.assertEqual(one.entries,many.entries)
        self.assertEqual(one.verify(),many.verify())
    def test_resume_torn_journal_and_orphan_payload(self):
        with self.assertRaises(Interrupted):self.cap(stop_after=3)
        self.assertFalse((self.bundle/"manifest.tix").exists())
        with self.assertRaises(FileNotFoundError):Image(self.bundle)
        j=self.bundle/"capture.journal";j.write_bytes(j.read_bytes()+b"torn")
        p=sorted(self.bundle.glob("part-*.bin"))[-1]
        with p.open("ab") as f:f.write(b"orphan data")
        part_path(self.bundle,int(p.stem.split("-")[1])+1).write_bytes(b"orphan new part")
        im=self.cap();self.assertEqual(im.verify(),filehash(self.src).hex())
    def test_resume_source_mutation(self):
        with self.assertRaises(Interrupted):self.cap(stop_after=2)
        with self.src.open("r+b") as f:f.seek(100000);f.write(b"mutate")
        with self.assertRaisesRegex(ValueError,"source changed"):self.cap()
    def test_resume_corrupt_acknowledged_chunk(self):
        with self.assertRaises(Interrupted):self.cap(stop_after=3)
        p=sorted(self.bundle.glob("part-*.bin"))[0]
        with p.open("r+b") as f:b=f.read(1);f.seek(0);f.write(bytes([b[0]^1]))
        with self.assertRaisesRegex(ValueError,"stored hash"):self.cap()
    def test_commit_manifest_corrupt(self):
        self.cap();p=self.bundle/"manifest.tix";b=bytearray(p.read_bytes());b[100]^=1;p.write_bytes(b)
        with self.assertRaisesRegex(ValueError,"manifest commit"):Image(self.bundle)
    def test_valid_hash_but_invalid_coverage(self):
        self.cap();p=self.bundle/"manifest.tix";b=bytearray(p.read_bytes());struct.pack_into(">Q",b,88,5);b[-40:-8]=sha(b[:-40]);p.write_bytes(b)
        with self.assertRaises(ValueError):Image(self.bundle)
        with self.assertRaises(ValueError):NativeManifest(bytes(b))
    def test_missing_part(self):
        self.cap();next(self.bundle.glob("part-*.bin")).unlink()
        with self.assertRaises(FileNotFoundError):Image(self.bundle)
    def test_corrupt_payload_detected(self):
        self.cap();p=next(self.bundle.glob("part-*.bin"))
        with p.open("r+b") as f:b=f.read(1);f.seek(0);f.write(bytes([b[0]^1]))
        with self.assertRaises(ValueError):Image(self.bundle).verify()
    def test_4kn_last_partial_chunk_and_all_zero(self):
        self.src.write_bytes(bytes(12288));im=capture(self.src,self.bundle,chunk=8192,sector=4096,part_limit=8192)
        self.assertEqual(im.stats()["payload"],0)
        self.assertEqual(im.verify(),filehash(self.src).hex())
        self.assertEqual(im.entries[-1][4],4096)
    def test_unallocated_nonzero_preserved(self):
        self.src.write_bytes(bytes(65536)+b"secret remnants"+bytes(65536-15))
        im=self.cap();dest=self.root/"out";im.restore(dest);self.assertEqual(dest.read_bytes(),self.src.read_bytes())
    def test_sha_reference_and_lz4(self):
        rng=random.Random(456)
        for n in [0,1,55,56,63,64,65,4096,65536]:
            x=rng.randbytes(n);self.assertEqual(digest(x),hashlib.sha256(x).digest())
        if COMPRESS:
            for n in [512,4096,65536]:
                x=(b"abcdef"*n)[:n];self.assertEqual(decode(3,COMPRESS(x),n),x)
                code, packed=encode_exact(x,512)
                self.assertEqual(code,3)
                l=C.CDLL(ctypes.util.find_library("lz4"))
                l.LZ4_decompress_safe.argtypes=[C.c_void_p,C.c_void_p,C.c_int,C.c_int]
                l.LZ4_decompress_safe.restype=C.c_int
                out=C.create_string_buffer(n)
                self.assertEqual(l.LZ4_decompress_safe(packed,out,len(packed),n),n)
                self.assertEqual(out.raw,x)
    def test_decoder_rejects_invalid(self):
        for codec,b,n in [(0,b"x",512),(1,b"x",512),(2,b"\0\0\0\1"+struct.pack(">II",511,2)+b"xx",512),(3,b"\x00\x00\x00",512)]:
            with self.assertRaises(ValueError):decode(codec,b,n)
if __name__=="__main__":unittest.main()
