"""Test-only Ethernet bridge for QEMU socket/TCP links.
Drops a complete real-data suffix until the production sender advertises its
exclusive sequence head, and drops the first EOF to each receiver.
No test fault hooks are compiled into the EFI.
"""
import socket
import struct
import threading

class SilentSuffixFault:
    def __init__(self):
        self.dropped = 0
        self.heads = 0
        self.released = False
        self.eof_dropped = set()

    def allow(self, frame, dest):
        if dest == 0 or len(frame) < 54 or frame[6:12] != bytes.fromhex("525400123401"):
            return True
        if frame[12:14] != b"\x08\x00" or frame[23] != 17:
            return True
        ihl = (frame[14] & 15) * 4
        offset = 14 + ihl
        if ihl < 20 or len(frame) < offset + 20 or frame[20:22] != b"\x00\x00" and int.from_bytes(frame[20:22],"big") & 0x3fff:
            return True
        if int.from_bytes(frame[offset+2:offset+4],"big") != 9000:
            return True
        seq, size = struct.unpack_from("!QI", frame, offset+8)
        if size == 0xfffffffa and self.dropped and seq > 2048:
            self.released = True
            self.heads += 1
        if size == 0 and dest not in self.eof_dropped:
            self.eof_dropped.add(dest)
            return False
        if not self.released and seq >= 2048 and (0 < size <= 1460 or size == 0xfffffffc):
            self.dropped += 1
            return False
        return True

class LossBridge:
    def __init__(self, count):
        self.fault = SilentSuffixFault()
        self.listeners = []
        self.peers = {}
        self.lock = threading.Lock()
        self.stop = threading.Event()
        self.threads = []
        self.error = None
        for _ in range(count):
            listener = socket.socket()
            listener.bind(("127.0.0.1", 0))
            listener.listen(1)
            listener.settimeout(0.25)
            self.listeners.append(listener)

    @property
    def ports(self):
        return [x.getsockname()[1] for x in self.listeners]

    def start(self):
        for idx, listener in enumerate(self.listeners):
            t = threading.Thread(target=self._peer, args=(idx, listener), daemon=True)
            self.threads.append(t)
            t.start()

    def _read(self, peer, length):
        out = bytearray()
        while len(out) < length and not self.stop.is_set():
            try:
                chunk = peer.recv(length-len(out))
            except socket.timeout:
                continue
            if not chunk:
                return None
            out.extend(chunk)
        return bytes(out) if len(out) == length else None

    def _peer(self, idx, listener):
        try:
            while not self.stop.is_set():
                try:
                    peer, _ = listener.accept()
                    break
                except socket.timeout:
                    continue
            else:
                return
            with peer:
                peer.settimeout(5)
                peer.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                with self.lock:
                    self.peers[idx] = peer
                while not self.stop.is_set():
                    prefix = self._read(peer, 4)
                    if prefix is None:
                        break
                    length = struct.unpack("!I", prefix)[0]
                    if not 14 <= length <= 65536:
                        raise RuntimeError("Invalid QEMU Ethernet frame length")
                    frame = self._read(peer, length)
                    if frame is None:
                        break
                    with self.lock:
                        for dest, target in self.peers.items():
                            if idx != dest and self.fault.allow(frame, dest):
                                target.sendall(prefix+frame)
        except (OSError, RuntimeError) as exc:
            if not self.stop.is_set():
                self.error = str(exc)
        finally:
            with self.lock:
                self.peers.pop(idx, None)

    def close(self):
        self.stop.set()
        for listener in self.listeners:
            listener.close()
        with self.lock:
            for peer in self.peers.values():
                try:
                    peer.shutdown(socket.SHUT_RDWR)
                except OSError:
                    pass
        for t in self.threads:
            t.join(timeout=6)

    def evidence(self):
        return {"dropped": self.fault.dropped, "head_markers": self.fault.heads,
                "eof_dropped": len(self.fault.eof_dropped), "error": self.error}
