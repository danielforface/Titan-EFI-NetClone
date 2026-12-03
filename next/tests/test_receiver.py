import os, subprocess, sys, tempfile, unittest
from pathlib import Path
from host.image import capture, filehash
from host.fleet import fixture
from host.receiver import DurableReceiver, REC
class DurableReceiverTests(unittest.TestCase):
    def setUp(self):
        self.t=tempfile.TemporaryDirectory();self.root=Path(self.t.name)
        self.src=self.root/"source.disk";fixture(self.src,8,65536)
        self.im=capture(self.src,self.root/"image",chunk=65536,part_limit=65536)
        self.job=self.root/"job"
    def tearDown(self):self.t.cleanup()
    def test_restart_process_exit_after_disk_flush(self):
        code="""import os,sys
from pathlib import Path
from host.image import Image
from host.receiver import DurableReceiver
im=Image(Path(sys.argv[1]))
with DurableReceiver(Path(sys.argv[2]),im,create=True) as r:
    r.put(0,im.stored(0))
    r.put(1,im.stored(1),after_flush=lambda:os._exit(71))
"""
        p=subprocess.run([sys.executable,"-c",code,str(self.im.root),str(self.job)])
        self.assertEqual(p.returncode,71)
        with DurableReceiver(self.job,self.im) as r:
            self.assertEqual(r.done,{0})
            for i in r.missing():r.put(i,self.im.stored(i))
            self.assertTrue(r.finish())
            self.assertFalse(r.finish())
        with DurableReceiver(self.job,self.im) as r:
            self.assertTrue(r.committed)
            self.assertEqual(filehash(self.job/"target.disk"),self.im.source)
    def test_torn_record_and_corrupt_target_repair(self):
        with DurableReceiver(self.job,self.im,create=True) as r:
            r.put(0,self.im.stored(0));r.put(1,self.im.stored(1))
        with (self.job/"progress.journal").open("ab") as f:f.write(b"torn")
        with (self.job/"target.disk").open("r+b") as f:f.seek(65536);f.write(b"bad")
        with DurableReceiver(self.job,self.im) as r:
            self.assertEqual(r.done,{0});self.assertEqual((self.job/"progress.journal").stat().st_size,2*REC.size)
            with self.assertRaises(ValueError):r.finish()
            for i in r.missing():r.put(i,self.im.stored(i))
            r.finish()
        with (self.job/"target.disk").open("r+b") as f:f.write(b"bad")
        with self.assertRaisesRegex(ValueError,"committed target changed"):DurableReceiver(self.job,self.im)
    def test_manifest_lock_and_target_binding(self):
        with DurableReceiver(self.job,self.im,create=True) as r:
            with self.assertRaises(BlockingIOError):DurableReceiver(self.job,self.im)
            other=capture(self.src,self.root/"other",chunk=65536,part_limit=65536)
        with self.assertRaisesRegex(ValueError,"manifest mismatch"):DurableReceiver(self.job,other)
        (self.job/"target.disk").rename(self.job/"original")
        (self.job/"target.disk").write_bytes(bytes(self.im.total))
        with self.assertRaisesRegex(ValueError,"identity"):DurableReceiver(self.job,self.im)
    def test_full_invalid_record_fails_closed(self):
        with DurableReceiver(self.job,self.im,create=True) as r:r.put(0,self.im.stored(0))
        with (self.job/"progress.journal").open("r+b") as f:
            f.seek(REC.size-1);b=f.read(1);f.seek(REC.size-1);f.write(bytes([b[0]^1]))
        with self.assertRaisesRegex(ValueError,"journal record"):DurableReceiver(self.job,self.im)
