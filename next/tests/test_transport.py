import random, tempfile, unittest
from pathlib import Path
from host.native import Receiver, packet, recover, encode_fec
from host.image import capture
from host.fleet import fixture,transfer
from host.udp_lab import run
class TransportTests(unittest.TestCase):
    def test_receiver_wrong_session_duplicate_corrupt(self):
        r=Receiver(1,2,3,4,2,1,128);d=b"x"*128
        p=packet(1,2,3,4,0,2,1,d)
        self.assertEqual(r.offer(packet(0x1234,2,3,4,0,2,1,d)),-1)
        self.assertEqual(r.offer(packet(1,2,4,4,0,2,1,d)),-1)
        self.assertEqual(r.offer(p+b"x"),-1)
        self.assertEqual(r.offer(p),1);self.assertEqual(r.offer(p),0)
        self.assertEqual(r.offer(packet(1,2,3,4,0,2,1,b"y"*128)),-1)
        self.assertIsNone(r.finish())
        self.assertEqual(r.offer(packet(1,2,3,4,1,2,1,d)),1)
        self.assertEqual(r.finish(),d+d)
    def test_fec_insufficient_then_repair(self):
        k,r,s=8,4,128;data=random.Random(3).randbytes(k*s);enc=data+encode_fec(data,k,r,s)
        a=[enc[i*s:(i+1)*s] for i in range(k+r)]
        for i in range(5):a[i]=None
        self.assertIsNone(recover(a,k,r,s))
        a[0]=data[:s];self.assertEqual(recover(a,k,r,s),data)
    def test_multicast_actual_28(self):
        self.assertEqual(run(28,2)["verified_streams"],28)
    def test_isolated_slow_peer_28(self):
        with tempfile.TemporaryDirectory() as t:
            root=Path(t);src=root/"s";fixture(src,8,65536);im=capture(src,root/"im",chunk=65536)
            r=transfer(im,root/"out",28,.015,burst=True)
            self.assertEqual(r["verified"],28)
            self.assertTrue(all(x==8 for x in r["primary_healthy"]))
            self.assertLess(r["slow_primary"],8)
            self.assertEqual(r["restarts"],1)
if __name__=="__main__":unittest.main()
