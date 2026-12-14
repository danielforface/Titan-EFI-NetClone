from pathlib import Path
import hashlib,struct,tempfile,unittest
from host.legacy import convert
class LegacyImport(unittest.TestCase):
    def test_sparse_multipart_and_zero_after_data(self):
        with tempfile.TemporaryDirectory() as d:
            p=Path(d);src=p/"old.img";data=b"\x83"*4096+bytes(4096)+b"\xe7"*512
            stream=struct.pack("<8sIIQ",b"NCLSPRS1",1,512,len(data))+struct.pack("<II",1,4096)+data[:4096]+struct.pack("<II",0,4096)+struct.pack("<II",1,512)+data[-512:]+struct.pack("<II",2,0)
            src.write_bytes(stream[:1031]);(p/"old.img.p001").write_bytes(stream[1031:])
            im=convert(src,p/"bundle",chunk=4096)
            self.assertEqual(im.verify(),hashlib.sha256(data).hexdigest())
            self.assertEqual(im.restore(p/"out"),hashlib.sha256(data).hexdigest())
            self.assertEqual((p/"out").read_bytes(),data)
    def test_incomplete_and_extra_and_gap_refused(self):
        with tempfile.TemporaryDirectory() as d:
            p=Path(d);src=p/"old.img";h=struct.pack("<8sIIQ",b"NCLSPRS1",1,512,512)+struct.pack("<II",0,512)
            for stream in (h,h+struct.pack("<II",2,0)+b"x"):
                src.write_bytes(stream)
                with self.assertRaises(ValueError):convert(src,p/"out")
                self.assertFalse((p/"out").exists())
            src.write_bytes(h+struct.pack("<II",2,0));(p/"old.img.p002").write_bytes(b"x")
            with self.assertRaises(ValueError):convert(src,p/"out")
            (p/"old.img.p002").unlink();(p/"old.img.pending").write_bytes(b"1")
            with self.assertRaises(ValueError):convert(src,p/"out")
    def test_raw_requires_exact_capacity(self):
        with tempfile.TemporaryDirectory() as d:
            p=Path(d);src=p/"old.img";src.write_bytes(bytes(512)+b"\xf1"*512)
            with self.assertRaises(ValueError):convert(src,p/"out")
            with self.assertRaises(ValueError):convert(src,p/"out",512)
            im=convert(src,p/"out",1024,512,chunk=512)
            self.assertEqual(im.verify(),hashlib.sha256(src.read_bytes()).hexdigest())
