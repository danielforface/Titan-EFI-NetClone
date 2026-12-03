import struct,tempfile,unittest
from pathlib import Path
from tools.bounded_pcap import summarize
class PcapTests(unittest.TestCase):
    def test_packet_aligned_bounded_head_tail(self):
        for endian,magic in [("<",b"\xd4\xc3\xb2\xa1"),(">",b"\xa1\xb2\xc3\xd4")]:
            with tempfile.TemporaryDirectory() as d:
                a,b=Path(d)/"a.pcap",Path(d)/"b.pcap"
                head=magic+bytes(20)
                a.write_bytes(head+b"".join(struct.pack(endian+"IIII",i,0,64,64)+bytes([i])*64 for i in range(100)))
                r=summarize(a,b,1024);out=b.read_bytes()
                self.assertLessEqual(len(out),1024);self.assertEqual(out[:24],head)
                ids=[struct.unpack_from(endian+"I",out,i)[0] for i in range(24,len(out),80)]
                self.assertEqual(ids[0],0);self.assertEqual(ids[-1],99);self.assertEqual(r["packets"],100)
                self.assertEqual((len(out)-24)%80,0)
    def test_truncated(self):
        with tempfile.TemporaryDirectory() as d:
            a,b=Path(d)/"a.pcap",Path(d)/"b.pcap"
            a.write_bytes(b"\xd4\xc3\xb2\xa1"+bytes(20)+struct.pack("<IIII",1,0,64,64)+b"x")
            self.assertEqual(summarize(a,b)["status"],"truncated payload")
            self.assertEqual(b.stat().st_size,24)
