"""Real TCP streams with QEMU's 4-byte Ethernet length framing."""
import socket
import struct
import threading
import time
import unittest
from tools.qemu_loss_bridge import BufferedBridge


def packet(src, dest, number, size=60):
    return struct.pack("!IBBI", size, src, dest, number) + bytes(size-6)


def read(sock, length):
    data = bytearray()
    while len(data) < length:
        chunk = sock.recv(length - len(data))
        if not chunk:
            raise EOFError
        data.extend(chunk)
    return data


class Route:
    @staticmethod
    def allow(frame, dest):
        return frame[1] in (dest, 255)


class BufferedBridgeTest(unittest.TestCase):
    def connect(self):
        bridge = BufferedBridge(3)
        bridge.fault = Route()
        bridge.start()
        sockets = [socket.create_connection(("127.0.0.1", p), timeout=3)
                   for p in bridge.ports]
        for sock in sockets:
            self.addCleanup(sock.close)
        self.addCleanup(bridge.close)
        end = time.monotonic() + 3
        while len(bridge.peers) < 3:
            self.assertLess(time.monotonic(), end, bridge.error)
            time.sleep(.005)
        return bridge, sockets

    def test_fragmented_prefix_payload_and_fanout(self):
        bridge, (server, first, second) = self.connect()
        msg = packet(0, 255, 0, 65536)
        for chunk in (msg[:1], msg[1:4], msg[4:555], msg[555:]):
            server.sendall(chunk)
        for peer in (first, second):
            self.assertEqual(read(peer, len(msg)), msg)
        bridge.close()
        self.assertIsNone(bridge.error)
        self.assertFalse(any(t.is_alive() for t in bridge.threads))

    def test_simultaneous_ingress_preserves_each_source(self):
        bridge, (server, first, second) = self.connect()
        senders = []
        for i, sock in enumerate((first, second), 1):
            data = b"".join(packet(i, 0, n) for n in range(2048))
            sender = threading.Thread(target=sock.sendall, args=(data,))
            sender.start()
            senders.append(sender)
        received = read(server, 2 * 2048 * 64)
        parts = {1: [], 2: []}
        for off in range(0, len(received), 64):
            size, src, dest, number = struct.unpack_from("!IBBI", received, off)
            self.assertEqual((size, dest), (60, 0))
            parts[src].append(number)
        for seq in parts.values():
            self.assertEqual(seq, list(range(2048)))
        for sender in senders:
            sender.join(3)
        stats = bridge.metrics()
        self.assertEqual(stats["limit_per_port_bytes"], 4 * 1024 * 1024)
        self.assertLessEqual(max(stats["max_queue_bytes"]), bridge.LIMIT)
        self.assertIsNone(bridge.error)

    def test_blocked_egress_does_not_block_reverse_traffic(self):
        bridge, (server, slow, fast) = self.connect()
        bridge.peers[1].setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 8192)
        slow.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 8192)
        data = packet(0, 1, 1, 4092) * 512
        server.sendall(data)
        end = time.monotonic() + 2
        while bridge.metrics()["max_queue_bytes"][1] < 512 * 1024:
            self.assertLess(time.monotonic(), end, bridge.error)
            time.sleep(.005)
        ack = packet(2, 0, 99)
        fast.sendall(ack)
        self.assertEqual(read(server, len(ack)), ack)
        self.assertIsNone(bridge.error)

    def test_invalid_length_and_eof_fail(self):
        for data, reason in [(struct.pack("!I", 65537), "length"),
                             (b"\x00\x00", "EOF")]:
            bridge, sockets = self.connect()
            sockets[0].sendall(data)
            sockets[0].shutdown(socket.SHUT_WR)
            self.assertTrue(bridge.stop.wait(2))
            self.assertIn(reason, bridge.error)
            bridge.close()
