"""Packet-level checks for the test-only QEMU isolated repair fault."""
import socket
import struct
import unittest

from tools.qemu_loss_bridge import IsolatedRepairFault as Fault


SERVER_IP = socket.inet_aton("192.168.10.1")
# Reverse the usual order to ensure the filter never assumes DHCP order.
IPS = (socket.inet_aton("192.168.10.101"), socket.inet_aton("192.168.10.100"))


def udp(src, dst, src_ip, dst_ip, port, body, source=9000):
    eth = dst + src + b"\x08\x00"
    datagram = struct.pack("!HHHH", source, port, 8 + len(body), 0) + body
    ip = struct.pack("!BBHHHBBH4s4s", 0x45, 0, 20 + len(datagram), 1, 0x4000, 64,
                     17, 0, src_ip, dst_ip)
    return eth + ip + datagram


def data(seq, dst=Fault.GROUP_MAC, ip=Fault.GROUP, source=9000):
    return udp(Fault.SERVER, dst, SERVER_IP, ip, 9000,
               struct.pack("!QI", seq, 1460) + bytes(1460), source)


def feedback(client, expected):
    return udp(Fault.CLIENTS[client], Fault.SERVER, IPS[client], SERVER_IP, 9001,
               struct.pack("!4sIQ", b"NCFB", 3, expected) + bytes(24))


class TestIsolatedRepair(unittest.TestCase):
    def test_requires_later_record_and_independent_progress(self):
        f = Fault()
        for seq in range(f.FIRST, f.END):
            self.assertTrue(f.allow(data(seq), 2))
            self.assertFalse(f.allow(data(seq), 1))
        later = data(f.FIRST + 1, f.CLIENTS[0], IPS[0])
        self.assertFalse(f.allow(later, 1))
        self.assertTrue(f.allow(feedback(0, f.FIRST), 0))
        self.assertTrue(f.allow(feedback(1, f.FIRST), 0))
        self.assertFalse(f.allow(later, 1))
        self.assertTrue(f.allow(feedback(1, f.END), 0))
        self.assertFalse(f.allow(data(f.FIRST, f.CLIENTS[0], IPS[0]), 1))
        self.assertFalse(f.allow(data(f.FIRST + 1, f.CLIENTS[0], IPS[1]), 1))
        self.assertFalse(f.allow(data(f.FIRST + 1, f.CLIENTS[0], IPS[0], 9001), 1))
        self.assertFalse(f.allow(later[:-1] + b"\x01", 1))
        self.assertTrue(f.allow(later, 2))
        self.assertIsNone(f.repair)
        self.assertTrue(f.allow(later, 1))
        self.assertTrue(f.allow(data(f.FIRST), 1))
        self.assertEqual(f.evidence()["distinct_multicast_lost"], f.END - f.FIRST)
        self.assertEqual(f.repair["seq"], f.FIRST + 1)
        self.assertEqual(f.repair["receiver_ip"], "192.168.10.101")

    def test_ignores_control_frames_and_out_of_range(self):
        f = Fault()
        for size in (0, 0xFFFFFFFB, 0xFFFFFFFA):
            self.assertTrue(f.allow(udp(f.SERVER, f.CLIENTS[0], SERVER_IP, IPS[0],
                                        9000, struct.pack("!QI", f.FIRST, size)), 1))
        for frame in (b"", data(f.FIRST)[:-1], data(f.FIRST - 1), data(f.END)):
            self.assertTrue(f.allow(frame, 1))
        self.assertEqual(f.dropped, 0)
        self.assertIsNone(f.repair)
