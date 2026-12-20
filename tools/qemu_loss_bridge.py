"""Test-only Ethernet bridge for QEMU socket/TCP links.
Drops a complete real-data suffix until the production sender advertises its
exclusive sequence head and drops the first EOF to each receiver, or
withholds a burst from one receiver until a targeted replay is observed.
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

class IsolatedRepairFault:
    """A burst lost only by VM 1. Observe real NCFB and the L2/L3 repair.

    Keep the oldest hole open until a *later* lost record returns directly.
    This excludes the existing periodic unicast of the oldest sequence.
    The bridge never synthesizes receiver feedback or acknowledgment.
    """
    SERVER = bytes.fromhex("525400123401")
    CLIENTS = (bytes.fromhex("525400123402"), bytes.fromhex("525400123403"))
    GROUP = socket.inet_aton("239.0.0.1")
    GROUP_MAC = bytes.fromhex("01005e000001")
    FIRST, END = 2048, 2080

    def __init__(self):
        self.expected = {}
        self.loss = {}
        self.dropped = 0
        self.repair = None

    def allow(self, frame, dest):
        if self.repair or len(frame) < 42 or frame[12:14] != b"\x08\x00":
            return True
        offset = 14 + (frame[14] & 15) * 4
        if (frame[14] >> 4 != 4 or offset < 34 or len(frame) < offset + 8 or
                frame[23] != 17 or int.from_bytes(frame[20:22], "big") & 0x3fff):
            return True
        src_port, dst_port, length = struct.unpack_from("!HHH", frame, offset)
        if (src_port not in (9000, 9001) or length < 8 or offset + length > len(frame) or
                offset + length != 14 + int.from_bytes(frame[16:18], "big")):
            return True
        src, dst = frame[6:12], frame[:6]
        body = frame[offset + 8:offset + length]
        if dest == 0 and src in self.CLIENTS and dst == self.SERVER and dst_port == 9001:
            if src_port == 9000 and len(body) == 40 and body[:8] == b"NCFB\x00\x00\x00\x03":
                self.expected[src] = (frame[26:30], struct.unpack_from("!Q", body, 8)[0])
            return True
        if dest != 1 or src != self.SERVER or dst_port != 9000 or len(body) <= 12:
            return True
        seq, size = struct.unpack_from("!QI", body)
        if not (self.FIRST <= seq < self.END and 0 < size <= 1460 and size == len(body)-12):
            return True
        target_ip = frame[30:34]
        if dst == self.GROUP_MAC and target_ip == self.GROUP:
            self.loss.setdefault(seq, body)
            self.dropped += 1
            return False
        if dst != self.CLIENTS[0]:
            return True
        laggard, healthy = (self.expected.get(mac) for mac in self.CLIENTS)
        if (src_port == 9000 and laggard and healthy and target_ip == laggard[0] != healthy[0] and
                len(self.loss) == self.END - self.FIRST and seq > self.FIRST and
                laggard[1] <= self.FIRST and healthy[1] > seq and
                body == self.loss.get(seq)):
            self.repair = {
                "seq": seq, "receiver_ip": socket.inet_ntoa(target_ip),
                "receiver_expected": laggard[1], "healthy_expected": healthy[1],
                "healthy_ip": socket.inet_ntoa(healthy[0]),
            }
            return True
        self.dropped += 1
        return False

    def evidence(self):
        return {"dropped": self.dropped, "distinct_multicast_lost": len(self.loss),
                "expected_burst": self.END - self.FIRST,
                "isolated_unicast": self.repair}


class LossBridge:
    def __init__(self, count, *, isolated=False):
        self.fault = IsolatedRepairFault() if isolated else SilentSuffixFault()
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
        if isinstance(self.fault, IsolatedRepairFault):
            return {**self.fault.evidence(), "error": self.error}
        return {"dropped": self.fault.dropped, "head_markers": self.fault.heads,
                "eof_dropped": len(self.fault.eof_dropped), "error": self.error}


class BufferedBridge(LossBridge):
    """QEMU TCP switch with one bounded egress FIFO and writer per port.

    Keep switch observation and routing under one lock. A stalled socket
    never holds it. Queued bytes include QEMU framing and in-flight sendall
    until completion. Full FIFOs backpressure the affected ingress. Socket
    errors, early disconnects and a persistently full port fail the trial.
    """
    LIMIT = 4 * 1024 * 1024
    READ = 64 * 1024
    WRITE = 256 * 1024
    TIMEOUT = 5.0

    def __init__(self, count):
        from collections import deque
        super().__init__(count)
        self._fifo = [deque() for _ in range(count)]
        self._ready = [threading.Condition(self.lock) for _ in range(count)]
        self._room = threading.Condition(self.lock)
        self._pending = [0] * count
        self._peak = [0] * count
        self._waits = [0] * count
        self._sends = [0] * count

    def metrics(self):
        with self.lock:
            return dict(backend="buffered_tcp", limit_per_port_bytes=self.LIMIT,
                        max_queue_bytes=list(self._peak), full_waits=list(self._waits),
                        send_batches=list(self._sends), error=self.error)

    def _halt(self, reason=None):
        with self.lock:
            if not self.stop.is_set() and reason is not None:
                self.error = reason
            self.stop.set()
            for cond in self._ready:
                cond.notify_all()
            self._room.notify_all()

    def close(self):
        self._halt()
        super().close()

    def _route(self, idx, frames):
        with self.lock:
            if self.stop.is_set():
                return
            # One ingress batch is at most a partial frame plus one READ.
            out = {dest: bytearray() for dest in self.peers if dest != idx}
            for packet in frames:
                frame = packet[4:]
                for dest, batch in out.items():
                    if self.fault.allow(frame, dest):
                        batch.extend(packet)
            for dest, data in out.items():
                if not data:
                    continue
                if self._pending[dest] + len(data) > self.LIMIT:
                    self._waits[dest] += 1
                    room = self._room.wait_for(
                        lambda: self.stop.is_set() or
                        self._pending[dest] + len(data) <= self.LIMIT, self.TIMEOUT)
                    if self.stop.is_set():
                        return
                    if not room:
                        raise TimeoutError(f"port {dest} egress queue full")
                self._fifo[dest].append(data)
                self._pending[dest] += len(data)
                self._peak[dest] = max(self._peak[dest], self._pending[dest])
                self._ready[dest].notify()

    def _write(self, idx, peer):
        queue = self._fifo[idx]
        cond = self._ready[idx]
        try:
            while True:
                with self.lock:
                    cond.wait_for(lambda: queue or self.stop.is_set())
                    if self.stop.is_set():
                        return
                    data = queue.popleft()
                    while queue and len(data) + len(queue[0]) <= self.WRITE:
                        data.extend(queue.popleft())
                peer.sendall(data)
                with self.lock:
                    self._pending[idx] -= len(data)
                    self._sends[idx] += 1
                    self._room.notify_all()
        except Exception as exc:
            self._halt(f"port {idx} write: {exc}")

    def _peer(self, idx, listener):
        writer = None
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
                peer.settimeout(self.TIMEOUT)
                peer.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                with self.lock:
                    if self.stop.is_set():
                        return
                    self.peers[idx] = peer
                    writer = threading.Thread(target=self._write, args=(idx, peer), daemon=True)
                    writer.start()
                buf = bytearray()
                while not self.stop.is_set():
                    try:
                        chunk = peer.recv(self.READ)
                    except socket.timeout:
                        continue
                    if not chunk:
                        raise EOFError(f"unexpected EOF, {len(buf)} trailing bytes")
                    buf.extend(chunk)
                    pos, frames = 0, []
                    while len(buf) - pos >= 4:
                        size = struct.unpack_from("!I", buf, pos)[0]
                        if not 14 <= size <= 65536:
                            raise ValueError(f"invalid QEMU frame length {size}")
                        end = pos + 4 + size
                        if end > len(buf):
                            break
                        frames.append(bytes(buf[pos:end]))
                        pos = end
                    if frames:
                        del buf[:pos]
                        self._route(idx, frames)
        except Exception as exc:
            self._halt(f"port {idx} read: {exc}")
        finally:
            with self.lock:
                self.peers.pop(idx, None)
            if writer is not None:
                writer.join(timeout=self.TIMEOUT)
