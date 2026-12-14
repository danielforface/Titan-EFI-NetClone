import argparse
import os
import socket
import struct
import threading
import time
from dataclasses import dataclass
from typing import Dict, Optional, Tuple

try:
    # Reuse the existing NetClone multicast sender logic (supports sparse + multipart).
    from multicast_send import iter_image_payloads
    from reliable_transport import ReliableSender, DEFAULT_CHUNK
except Exception:  # pragma: no cover
    iter_image_payloads = None
    ReliableSender = None
    DEFAULT_CHUNK = 1024


# Minimal DHCPv4 + TFTP server intended for a small lab switch.
# - DHCP: offers/acks addresses from a pool, provides bootfile + next-server.
# - TFTP: serves a single tree from a tftp root (RRQ only).
# This is not production-grade; it is designed to match the NetClone workflow.


def ip4_to_bytes(ip: str) -> bytes:
    return socket.inet_aton(ip)


def bytes_to_ip4(b: bytes) -> str:
    return socket.inet_ntoa(b)


def mac_to_str(chaddr16: bytes, hlen: int) -> str:
    mac = chaddr16[:hlen]
    return ":".join(f"{x:02x}" for x in mac)


def checksum_not_needed():
    # Placeholder to keep intent clear; UDP checksum is handled by OS.
    return None


DHCP_MAGIC = b"\x63\x82\x53\x63"

# DHCP options
OPT_SUBNET_MASK = 1
OPT_ROUTER = 3
OPT_DNS = 6
OPT_REQ_IP = 50
OPT_LEASE_TIME = 51
OPT_MSG_TYPE = 53
OPT_SERVER_ID = 54
OPT_PARAM_REQ = 55
OPT_TFTP_SERVER = 66
OPT_BOOTFILE = 67
OPT_VENDOR_CLASS = 60
OPT_END = 255

# DHCP message types
DHCPDISCOVER = 1
DHCPOFFER = 2
DHCPREQUEST = 3
DHCPACK = 5
DHCPNAK = 6


def parse_dhcp_options(opts: bytes) -> Dict[int, bytes]:
    out: Dict[int, bytes] = {}
    i = 0
    while i < len(opts):
        code = opts[i]
        i += 1
        if code == 0:  # pad
            continue
        if code == OPT_END:
            break
        if i >= len(opts):
            break
        ln = opts[i]
        i += 1
        if i + ln > len(opts):
            break
        out[code] = opts[i : i + ln]
        i += ln
    return out


def build_dhcp_options(pairs: Tuple[Tuple[int, bytes], ...]) -> bytes:
    out = bytearray()
    out += DHCP_MAGIC
    for code, val in pairs:
        if val is None:
            continue
        out.append(code)
        out.append(len(val))
        out += val
    out.append(OPT_END)
    return bytes(out)


def pack_bootp(
    *,
    op: int,
    htype: int,
    hlen: int,
    hops: int,
    xid: int,
    secs: int,
    flags: int,
    ciaddr: bytes,
    yiaddr: bytes,
    siaddr: bytes,
    giaddr: bytes,
    chaddr: bytes,
    sname: bytes,
    file_field: bytes,
    options: bytes,
) -> bytes:
    chaddr16 = (chaddr + b"\x00" * 16)[:16]
    sname64 = (sname + b"\x00" * 64)[:64]
    file128 = (file_field + b"\x00" * 128)[:128]

    fixed = struct.pack(
        "!BBBBIHH4s4s4s4s16s64s128s",
        op,
        htype,
        hlen,
        hops,
        xid,
        secs,
        flags,
        ciaddr,
        yiaddr,
        siaddr,
        giaddr,
        chaddr16,
        sname64,
        file128,
    )
    return fixed + options


@dataclass
class Lease:
    ip: str
    mac: str
    expires_at: float


class DhcpServer:
    def __init__(
        self,
        *,
        iface_ip: str,
        netmask: str,
        router: str,
        dns: Optional[str],
        pool_start: str,
        pool_end: str,
        bootfile: str,
        lease_seconds: int,
    ):
        self.iface_ip = iface_ip
        self.netmask = netmask
        self.router = router
        self.dns = dns or router
        self.pool_start = pool_start
        self.pool_end = pool_end
        self.bootfile = bootfile
        self.lease_seconds = lease_seconds

        self._lock = threading.Lock()
        self._leases_by_mac: Dict[str, Lease] = {}
        self._leases_by_ip: Dict[str, Lease] = {}

        self._pool_ips = self._build_pool(pool_start, pool_end)
        if not self._pool_ips:
            raise ValueError("Empty DHCP pool")

    @staticmethod
    def _build_pool(a: str, b: str) -> Tuple[str, ...]:
        ai = struct.unpack("!I", ip4_to_bytes(a))[0]
        bi = struct.unpack("!I", ip4_to_bytes(b))[0]
        if bi < ai:
            ai, bi = bi, ai
        return tuple(bytes_to_ip4(struct.pack("!I", x)) for x in range(ai, bi + 1))

    def _gc(self):
        now = time.time()
        dead = [mac for mac, l in self._leases_by_mac.items() if l.expires_at <= now]
        for mac in dead:
            ip = self._leases_by_mac[mac].ip
            del self._leases_by_mac[mac]
            if ip in self._leases_by_ip:
                del self._leases_by_ip[ip]

    def _alloc_lease(self, mac: str) -> Lease:
        now = time.time()
        with self._lock:
            self._gc()
            existing = self._leases_by_mac.get(mac)
            if existing and existing.expires_at > now:
                return existing

            # Find first free IP
            for ip in self._pool_ips:
                if ip not in self._leases_by_ip:
                    lease = Lease(ip=ip, mac=mac, expires_at=now + self.lease_seconds)
                    self._leases_by_mac[mac] = lease
                    self._leases_by_ip[ip] = lease
                    return lease

            raise RuntimeError("DHCP pool exhausted")

    def handle(self, data: bytes) -> Optional[bytes]:
        # BOOTP fixed header is 236 bytes, then options.
        if len(data) < 240:
            return None

        (
            op,
            htype,
            hlen,
            hops,
            xid,
            secs,
            flags,
            ciaddr,
            yiaddr,
            siaddr,
            giaddr,
            chaddr16,
            sname64,
            file128,
        ) = struct.unpack("!BBBBIHH4s4s4s4s16s64s128s", data[:236])

        opts = data[236:]
        if not opts.startswith(DHCP_MAGIC):
            return None

        opt_map = parse_dhcp_options(opts[4:])
        msg_type_b = opt_map.get(OPT_MSG_TYPE)
        if not msg_type_b or len(msg_type_b) != 1:
            return None
        msg_type = msg_type_b[0]

        mac = mac_to_str(chaddr16, hlen)
        try:
            lease = self._alloc_lease(mac)
        except Exception:
            return None

        your_ip = ip4_to_bytes(lease.ip)
        server_ip = ip4_to_bytes(self.iface_ip)

        if msg_type == DHCPDISCOVER:
            reply_type = DHCPOFFER
        elif msg_type == DHCPREQUEST:
            reply_type = DHCPACK
        else:
            return None

        options = build_dhcp_options(
            (
                (OPT_MSG_TYPE, bytes([reply_type])),
                (OPT_SERVER_ID, server_ip),
                (OPT_LEASE_TIME, struct.pack("!I", self.lease_seconds)),
                (OPT_SUBNET_MASK, ip4_to_bytes(self.netmask)),
                (OPT_ROUTER, ip4_to_bytes(self.router)),
                (OPT_DNS, ip4_to_bytes(self.dns)),
                (OPT_TFTP_SERVER, self.iface_ip.encode("ascii")),
                (OPT_BOOTFILE, self.bootfile.encode("ascii")),
                (OPT_VENDOR_CLASS, b"PXEClient"),
            )
        )

        # BOOTP file field can also carry boot file.
        file_field = self.bootfile.encode("ascii")

        return pack_bootp(
            op=2,  # reply
            htype=htype,
            hlen=hlen,
            hops=0,
            xid=xid,
            secs=0,
            flags=flags,
            ciaddr=b"\x00\x00\x00\x00",
            yiaddr=your_ip,
            siaddr=server_ip,
            giaddr=b"\x00\x00\x00\x00",
            chaddr=chaddr16[:hlen],
            sname=b"",
            file_field=file_field,
            options=options,
        )


class TftpTransfer(threading.Thread):
    def __init__(self, *, client_addr: Tuple[str, int], filename: str, root: str):
        super().__init__(daemon=True)
        self.client_addr = client_addr
        self.filename = filename
        self.root = root

    def run(self):
        # Each transfer uses its own ephemeral socket.
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        sock.settimeout(2.0)

        try:
            path = self._resolve_path(self.filename)
            if path is None:
                self._send_error(sock, 1, "File not found")
                return

            with open(path, "rb") as f:
                block = 1
                while True:
                    data = f.read(512)
                    pkt = struct.pack("!HH", 3, block) + data
                    # Retransmit a few times until ACK
                    for _ in range(8):
                        sock.sendto(pkt, self.client_addr)
                        try:
                            ack, addr = sock.recvfrom(2048)
                        except socket.timeout:
                            continue
                        if addr != self.client_addr or len(ack) < 4:
                            continue
                        op, ack_block = struct.unpack("!HH", ack[:4])
                        if op == 4 and ack_block == block:
                            break
                    else:
                        return

                    if len(data) < 512:
                        return
                    block = (block + 1) & 0xFFFF
        finally:
            sock.close()

    def _resolve_path(self, name: str) -> Optional[str]:
        # Normalize and keep inside root.
        name = name.replace("\\", "/")
        while name.startswith("/"):
            name = name[1:]

        full = os.path.realpath(os.path.join(self.root, name))
        root_abs = os.path.realpath(self.root)
        if os.path.commonpath((full, root_abs)) != root_abs:
            return None
        if not os.path.isfile(full):
            return None
        return full

    def _send_error(self, sock: socket.socket, code: int, msg: str):
        pkt = struct.pack("!HH", 5, code) + msg.encode("ascii", "ignore") + b"\x00"
        sock.sendto(pkt, self.client_addr)


class TftpServer(threading.Thread):
    def __init__(self, *, bind_ip: str, root: str):
        super().__init__(daemon=True)
        self.bind_ip = bind_ip
        self.root = root
        self._stop_event = threading.Event()

    def run(self):
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        sock.bind((self.bind_ip, 69))

        try:
            while not self._stop_event.is_set():
                data, addr = sock.recvfrom(2048)
                if len(data) < 4:
                    continue
                op = struct.unpack("!H", data[:2])[0]
                if op != 1:  # RRQ only
                    continue

                # RRQ: <2 op><filename 0><mode 0>...
                rest = data[2:]
                if b"\x00" not in rest:
                    continue
                filename, rest2 = rest.split(b"\x00", 1)
                if b"\x00" not in rest2:
                    continue
                mode, _ = rest2.split(b"\x00", 1)
                mode_s = mode.decode("ascii", "ignore").lower()
                if mode_s not in ("octet", "netascii"):
                    mode_s = "octet"

                fn = filename.decode("ascii", "ignore")
                TftpTransfer(client_addr=addr, filename=fn, root=self.root).start()
        finally:
            sock.close()

    def stop(self):
        self._stop_event.set()


def dhcp_loop(bind_ip: str, dhcp: DhcpServer):
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    sock.bind((bind_ip, 67))

    print(f"DHCP listening on {bind_ip}:67")

    while True:
        data, addr = sock.recvfrom(4096)
        reply = dhcp.handle(data)
        if not reply:
            continue
        # Send broadcast to client port 68.
        try:
            sock.sendto(reply, ("255.255.255.255", 68))
        except OSError:
            # Fallback: send to source host port 68.
            try:
                sock.sendto(reply, (addr[0], 68))
            except OSError:
                pass


def multicast_send_loop(
    *,
    image: str,
    group: str,
    port: int,
    chunk: int,
    ttl: int,
    iface: Optional[str],
    sleep_ms: int,
    rate_mbps: float = 20.0,
    repair_grace: float = 5.0,
):
    if iter_image_payloads is None or ReliableSender is None:
        raise RuntimeError("NetClone sender module is not available")
    if not 1 <= chunk <= 1460:
        raise ValueError("IPv4 1500-MTU payload must be 1..1460 bytes")
    if sleep_ms < 0:
        raise ValueError("negative sleep interval")

    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM, socket.IPPROTO_UDP) as tx:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM, socket.IPPROTO_UDP) as control:
            tx.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, struct.pack("B", ttl))
            if iface:
                tx.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton(iface))
            control.bind((iface or "0.0.0.0", 9001))
            sender = ReliableSender(
                tx, control, group=group, port=port, chunk_size=chunk,
                max_mbps=rate_mbps, min_mbps=min(rate_mbps, 1.0),
                drain_seconds=repair_grace,
            )

            def payloads():
                for payload in iter_image_payloads(image, chunk):
                    yield payload
                    if sleep_ms:
                        time.sleep(sleep_ms / 1000.0)

            print(f"Multicast: {image} -> {group}:{port} rate<= {rate_mbps:g} Mbps", flush=True)
            stats = sender.stream(payloads())
            print(f"Multicast sent={stats.data_bytes} repair={stats.repair_sent}"
                  f" missed={stats.repair_misses}; verify destination hashes", flush=True)

def main() -> int:
    ap = argparse.ArgumentParser(description="NetClone minimal PXE server (DHCP + TFTP)")
    ap.add_argument("--iface-ip", required=True, help="Server IPv4 on the switch (e.g. 192.168.10.1)")
    ap.add_argument("--netmask", required=True, help="Subnet mask (e.g. 255.255.255.0)")
    ap.add_argument("--router", required=True, help="Router/gateway to offer (usually same as --iface-ip)")
    ap.add_argument("--dns", default=None, help="DNS server to offer (default: --router)")
    ap.add_argument("--pool-start", required=True, help="DHCP pool start (e.g. 192.168.10.100)")
    ap.add_argument("--pool-end", required=True, help="DHCP pool end (e.g. 192.168.10.200)")
    ap.add_argument(
        "--bootfile",
        default="EFI/BOOT/BOOTX64.EFI",
        help="Boot filename to hand out + serve via TFTP",
    )
    ap.add_argument(
        "--tftp-root",
        default=os.path.join(os.path.dirname(__file__), "tftp-root"),
        help="TFTP root directory",
    )
    ap.add_argument("--lease", type=int, default=3600, help="Lease time seconds")

    ap.add_argument("--image", default=None, help="Optional image to multicast-send automatically")
    ap.add_argument("--mcast-group", default="239.0.0.1", help="Multicast group IPv4")
    ap.add_argument("--mcast-port", type=int, default=9000, help="Multicast UDP port (must match NetClone)")
    ap.add_argument("--mcast-chunk", type=int, default=DEFAULT_CHUNK, help="MTU-safe payload bytes per packet")
    ap.add_argument("--mcast-rate-mbps", type=float, default=20.0, help="Maximum wire Mbps")
    ap.add_argument("--mcast-repair-grace", type=float, default=5.0, help="Late NACK repair window in seconds")
    ap.add_argument("--mcast-ttl", type=int, default=16, help="Multicast TTL")
    ap.add_argument("--mcast-iface", default=None, help="Optional outgoing interface IPv4")
    ap.add_argument("--mcast-sleep-ms", type=int, default=0, help="Optional sleep per packet")

    args = ap.parse_args()

    tftp_root = os.path.abspath(args.tftp_root)
    os.makedirs(tftp_root, exist_ok=True)

    # Basic validation: ensure bootfile exists.
    boot_path = os.path.join(tftp_root, args.bootfile.replace("\\", "/"))
    boot_path = os.path.abspath(boot_path)
    if not os.path.isfile(boot_path):
        raise SystemExit(
            f"Boot file not found under TFTP root: {boot_path}\n"
            f"Place NetCloneApp.efi at: {os.path.join(tftp_root, 'EFI', 'BOOT', 'BOOTX64.EFI')}"
        )

    print("NetClone PXE server")
    print(f"  iface_ip:   {args.iface_ip}")
    print(f"  netmask:    {args.netmask}")
    print(f"  router:     {args.router}")
    print(f"  pool:       {args.pool_start} .. {args.pool_end}")
    print(f"  tftp_root:  {tftp_root}")
    print(f"  bootfile:   {args.bootfile}")
    print("\nRun as Administrator (needs UDP ports 67 and 69).")

    dhcp = DhcpServer(
        iface_ip=args.iface_ip,
        netmask=args.netmask,
        router=args.router,
        dns=args.dns,
        pool_start=args.pool_start,
        pool_end=args.pool_end,
        bootfile=args.bootfile,
        lease_seconds=args.lease,
    )

    tftp = TftpServer(bind_ip=args.iface_ip, root=tftp_root)
    tftp.start()
    print(f"TFTP listening on {args.iface_ip}:69")

    if args.image:
        if not os.path.isfile(args.image) and not os.path.isfile(args.image + ".p001"):
            raise SystemExit(f"Image not found: {args.image} (or multipart parts)")

        threading.Thread(
            target=multicast_send_loop,
            kwargs=dict(
                image=args.image,
                group=args.mcast_group,
                port=args.mcast_port,
                chunk=args.mcast_chunk,
                ttl=args.mcast_ttl,
                iface=args.mcast_iface,
                sleep_ms=args.mcast_sleep_ms,
                rate_mbps=args.mcast_rate_mbps,
                repair_grace=args.mcast_repair_grace,
            ),
            daemon=True,
        ).start()

    # DHCP runs in foreground.
    dhcp_loop(args.iface_ip, dhcp)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
