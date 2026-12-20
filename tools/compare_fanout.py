#!/usr/bin/env python3
"""Paired QEMU RAW runs on a localhost Ethernet switch. Linux, TCG or KVM, no PCAP.

Requires qemu-system-x86, ovmf, dosfstools and mtools. The switch uses bounded
online counters and measures host elapsed time, including TCP backpressure
and VM scheduling. Never compare these intervals to real Ethernet speed or
timestamps from a guest's independent virtual clock.
"""
from __future__ import annotations
import argparse
from collections import Counter
from contextlib import ExitStack
import json
from pathlib import Path
import re
import shutil
import socket
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import threading
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
import setup_env as env
import test_runner as t
from tools.qemu_loss_bridge import BufferedBridge, LossBridge

MIB = 1 << 20
SOURCE_300 = "4a5ee1b1927913fed2e283078aa9efe6d6e41300c598b61a9877f30165a5b9ca"


def check(ok, msg):
    if not ok:
        raise RuntimeError(msg)


def mac(i):
    return bytes.fromhex("5254001234") + bytes([i + 1])


class Switch:
    """Fixed MAC addresses, no injection, observe only once per ingress frame.

    LossBridge holds its switch lock when calling allow(). The packet time
    is sampled before forwarding, never counted as a receipt by a guest.
    """
    def __init__(self, n, size):
        self.n = n
        self.size = size
        self.first = self.eof = None
        self.eof_seq = None
        self.max_data_seq = None
        self.flush = {}
        self.counts = Counter()
        self.clients = {mac(i): i for i in range(1, n+1)}
        self.hosts = [mac(i) for i in range(n+1)]

    def allow(self, frame, dest):
        multi = frame[0] & 1
        if not multi and frame[:6] != self.hosts[dest]:
            return False
        # Multicast from server is seen on N egress ports. Count on port 1.
        if multi and dest != 1:
            return True
        if len(frame) < 42 or frame[12:14] != b"\x08\x00" or frame[23] != 17:
            return True
        off = 14 + (frame[14] & 15)*4
        if off < 34 or off+8 > len(frame) or int.from_bytes(frame[20:22], "big") & 0x3fff:
            return True
        _, port, length = struct.unpack_from("!HHH", frame, off)
        if length < 8 or off + length > len(frame):
            return True
        start, size, src = off+8, length-8, frame[6:12]
        if port == 9000 and src == self.hosts[0] and size >= 12:
            seq, raw = struct.unpack_from("!QI", frame, start)
            if 0 < raw <= 1460 and raw+12 == size:
                if seq == 0 and self.first is None:
                    self.first = time.monotonic()
                if self.max_data_seq is None or seq > self.max_data_seq:
                    self.max_data_seq = seq
                self.counts["multicast_data" if multi else "direct_data"] += 1
                self.counts["data_bytes_including_repeats"] += raw
            if raw == 0 and size == 12 and self.first is not None and self.eof is None:
                self.eof = time.monotonic()
                self.eof_seq = seq
        elif port == 9001 and dest == 0 and src in self.clients:
            tag = frame[start:start+4]
            if tag == b"NCFB" and size in (36, 40):
                self.counts["feedback"] += 1
                written, flags = struct.unpack_from("!QI", frame, start+24)
                if self.first is not None and flags & 1 and written == self.size:
                    self.flush.setdefault(self.clients[src], time.monotonic())
            elif tag == b"NCBM" and size == 44:
                self.counts["bitmap_frames"] += 1
                self.counts["bitmap_bits"] += int.from_bytes(frame[start+12:start+44], "little").bit_count()
        return True

    def incomplete(self):
        """Describe partial ingress only. Never infer loss or goodput without EOF."""
        start = self.first
        return dict(counters=dict(self.counts), highest_data_seq=self.max_data_seq,
                    eof_sequence=self.eof_seq,
                    first_data_to_snapshot_s=None if start is None else time.monotonic()-start,
                    first_data_to_first_eof_s=None if self.eof is None else self.eof-start,
                    first_data_to_flush_s={k: v-start for k, v in self.flush.items()},
                    missing_flush=[i for i in range(1, self.n+1) if i not in self.flush])

    def result(self):
        check(self.first is not None and self.eof is not None and self.eof > self.first,
              "Missing first data or EOF")
        check(len(self.flush) == self.n, "Incomplete wire flush observations")
        delays = {k: v - self.first for k,v in self.flush.items()}
        last = max(delays.values())
        check(last > 0 and self.counts["data_bytes_including_repeats"] >= self.size,
              "Incomplete stream observations")
        frames = self.counts["multicast_data"] + self.counts["direct_data"]
        check(0 < self.eof_seq <= frames, "invalid RAW sequence span")
        return dict(counters=self.counts, first_data_to_first_eof_s=self.eof-self.first,
                    forward_records=self.eof_seq, repeated_data=frames-self.eof_seq,
                    repeated_bytes=self.counts["data_bytes_including_repeats"]-self.size,
                    first_data_to_flush_s=delays, first_data_to_last_flush_s=last,
                    source_mib_per_s_to_last_flush=self.size/MIB/last)


def boot_disk(path, binary, source):
    """Build one fresh disposable FAT32 filesystem per VM, including provisioning."""
    with path.open("xb") as disk:
        disk.truncate((384 if source else 80) * MIB)
    subprocess.run(["mkfs.fat", "--invariant", "-F", "32", "-n", "TITANBOOT",
                    str(path)], check=True)
    for directory in ("::/EFI", "::/EFI/BOOT"):
        subprocess.run(["mmd", "-i", path, directory], check=True)
    for name, src in (("EFI/BOOT/BOOTX64.EFI", binary), ("NetCloneApp.efi", binary),
                      ("source.img", source)):
        if src is None:
            continue
        subprocess.run(["mcopy", "-i", path, src, "::/" + name], check=True)
        # Stream through a fresh temporary file instead of loading 300 MiB in RAM.
        copy = path.with_suffix(".check")
        subprocess.run(["mcopy", "-i", path, "::/" + name, copy], check=True)
        check(t._sha256(src) == t._sha256(copy), f"FAT staging mismatch in {name}")
        copy.unlink()


def stop_vm(proc):
    if proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()


def spawn(stack, work, out, fw, link, index, disk, boot, accel):
    name = "server" if not index else f"client{index}"
    vars_fd = None
    if fw.mode == "split":
        vars_fd = work / f"{name}_VARS.fd"
        shutil.copyfile(fw.vars, vars_fd)
    cmd = t.qemu_cmd(name=name, firmware=fw, vars_fd=vars_fd, vmfs_dir=work,
                     disk_img=disk, serial_port=0, mcast="239.0.0.1", link_port=0,
                     net_listen=False, mac=mac(index).hex(":"), mem_mb=512)
    capture = cmd.index("-object")
    check(cmd[capture+1].startswith("filter-dump,"), "unexpected QEMU object")
    del cmd[capture:capture+2]
    cmd[cmd.index("-netdev")+1] = f"socket,id=net0,connect=127.0.0.1:{link.ports[index]}"
    cmd[cmd.index(f"if=virtio,format=raw,file=fat:rw:{work}")] = f"if=virtio,format=raw,file={boot}"
    address = str(work / f"{name}.sock")
    cmd[cmd.index("-chardev")+1] = f"socket,id=charserial,path={address},server=on,wait=off"
    cmd += ["-accel", "kvm" if accel == "kvm" else "tcg,thread=single"]
    err = stack.enter_context((out / f"{name}_stderr.txt").open("wb"))
    proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=err)
    stack.callback(stop_vm, proc)
    sock = stack.enter_context(socket.socket(socket.AF_UNIX, socket.SOCK_STREAM))
    deadline = time.monotonic() + 20
    while True:
        try:
            sock.connect(address)
            break
        except (FileNotFoundError, ConnectionRefusedError):
            check(proc.poll() is None and time.monotonic() < deadline, f"{name} serial unavailable")
            time.sleep(0.03)
    sock.settimeout(0.5)
    stats = {}
    stop = threading.Event()
    reader = threading.Thread(target=t._serial_reader, daemon=True,
                              args=(sock, out / f"{name}_log.txt", stop, stats))
    reader.start()
    stack.callback(reader.join, 2)
    stack.callback(stop.set)
    return sock, stats


def key(guest, marker, value, timeout=90):
    sock, stats = guest
    t._wait_tail(stats, marker, timeout)
    t._send_keys(sock, value)


def check_clients(clients):
    # A terminal firmware error returns to the keyboard menu. Waiting for a
    # success marker from that VM afterwards would only burn the full timeout.
    for i, (_, stats) in enumerate(clients, 1):
        for marker in ("[E0401]", "NetClone failed"):
            if t._tail_has(stats, marker):
                raise RuntimeError(f"client{i} terminal firmware error: {marker}")


def drive(guests, source, link, timeout, output):
    server, *clients = guests
    n = len(clients)
    key(server, "Choice (1-6):", "4")
    key(server, "Choose 1 or 2 (explicit", "2")
    key(server, "Choice (press 0-", "0")
    t._wait_tail(server[1], "Select image file", 30)
    key(server, "N/P next/previous page; Esc cancels.", "0")
    key(server, "Press 'S'", "n")
    key(server, "Required ready client count (1-128), then Enter:", f"{n}\r")
    t._wait_tail(server[1], f"REQUIRED_READY={n}", 25)
    for i, guest in enumerate(clients, 1):
        key(guest, "Choice (1-6):", "3")
        key(guest, "Choose 1 or 2 (explicit", "2" if i == 1 else "1")
        key(guest, "Post-restore boot audit:", "1")
        key(guest, "Network receiver storage engine:", "1")
        key(guest, "Client hostname (for example LAB-01)", f"LAB-{i:02d}\r")
        t._wait_tail(guest[1], f"CLIENT_NAME_SELECTED=LAB-{i:02d}", 30)
        t._wait_tail(guest[1], "Choice (press 0-", 30)
        index = t._match_unique_virtual_disk(guest[1], source.stat().st_size)
        t._send_keys(guest[0], index)
        key(guest, "Press uppercase W to authorize", "W")
    for sock, stats in clients:
        t._wait_tail(stats, "Waiting for stream (Calibration Mode or Real Stream)...", 90)
    until = time.monotonic() + 60
    while not t._tail_has(server[1], f"READY_ACTIVE={n} REQUIRED={n}"):
        check(time.monotonic() < until and not link.error, f"READY quorum missing {link.error}")
        t._send_keys(server[0], "r")
        time.sleep(0.5)
    print("FANOUT_READY", n, flush=True)
    start = time.monotonic()
    t._send_keys(server[0], "s")
    t._wait_tail(server[1], f"READY_QUORUM_OK={n};", 45)
    while time.monotonic() - start < timeout:
        check(not link.error, f"switch failure {link.error}")
        check_clients(clients)
        if (t._tail_has(server[1], f"COHORT_FLUSHED: all {n} receivers") and
                t._tail_has(server[1], "TX_PIPE_RESULT") and
                all(t._tail_has(stats, f"PROVISION_JOB_STAGED name=LAB-{i:02d}")
                    for i, (_, stats) in enumerate(clients, 1))):
            # Wait for all named receipts on disk, even with a slow UART.
            text = (output/"server_log.txt").read_text(errors="replace")
            ips = set(re.findall(r"READY_REGISTERED (\d+\.\d+\.\d+\.\d+)", text))
            if len(ips) == n and all(t._fleet_station_progress(text, ip)["flushed"] for ip in ips):
                return time.monotonic()-start
        time.sleep(0.2)
    raise TimeoutError(f"Did not observe completion in {timeout}s")


def validate(out, n, size, expected):
    def read(label):
        log = out / f"{label}_log.txt"
        errors = t._scan_patterns(log)["errors"]
        check(not errors, f"{label} serial errors {errors}")
        return log.read_text(errors="replace")

    server = read("server")
    mode = "MULTICAST_FLEET" if n > 1 else "UNICAST_SINGLE"
    for required in ("VERIFY_POLICY=VERIFY", f"READY_QUORUM_OK={n};",
                     f"STREAM_TRANSPORT={mode} ready_cohort={n}",
                     f"COHORT_FLUSHED: all {n} receivers committed and flushed"):
        check(required in server, f"server missing {required}")
    hashes = re.findall(r"IMAGE_EXPANDED_SHA256=([0-9a-fA-F]{64})", server)
    check([value.lower() for value in hashes] == [expected], "server VERIFY mismatch")
    for tag in ("TX_PIPE_RESULT", "TX_REPAIR_PIPE_RESULT"):
        rows = re.findall(r"(?m)^" + tag + r" submitted=(\d+) completed=(\d+) (.*)$", server)
        check(len(rows) == 1, f"missing or repeated {tag}")
        sent, completed, detail = rows[0]
        if tag == "TX_PIPE_RESULT":
            check(sent == completed and "status=Success" in detail and int(sent) > 0,
                  "forward TX did not complete")
        else:
            # A failed repair submission can be retried. Require a terminal
            # disposition for each, then require every disk and flush receipt.
            failed = re.fullmatch(r"failed=(\d+)", detail.strip())
            check(failed and int(sent) == int(completed) + int(failed[1]),
                  "unaccounted repair TX")
            print("FANOUT_REPAIR_LEDGER", sent, completed, detail, flush=True)
    stations = {}
    for i in range(1, n+1):
        content = read(f"client{i}")
        name = f"LAB-{i:02d}"
        for required in ("PXE: Dhcp() -> Success", "STORAGE_REQUEST=SYNC",
                         f"STREAM_EXPECTED_BYTES={size}", "End of stream received.",
                         f"DISK_FLUSHED bytes={size} ", "RX_TEARDOWN_OK",
                         "CLONING COMPLETE.", f"PROVISION_JOB_STAGED name={name} "):
            check(required in content, f"{name} missing {required}")
        if i == 1:
            check("NETWORK_READBACK_MATCH_RECEIVED_BYTES" in content
                  and f"DISK_READBACK_SHA256_MATCH bytes={size}" in content, "missing readback")
        ips = re.findall(r"CLIENT_NET_CONFIG ip=([0-9.]+) ", content)
        check(len(ips) == 1 and ips[0] not in stations, f"duplicate or missing IP {ips}")
        ip = ips[0]
        row = t._fleet_station_progress(server, ip)
        check(row["registered_name"] == [name] and row["monotonic"] and row["flushed"],
              f"Missing durable named progress for {ip}: {row}")
        stations[ip] = row
    return stations


def trial(work, output, binary, source, digest, n, timeout, accel, serial=False):
    output.mkdir(parents=True)
    size = source.stat().st_size
    sw = Switch(n, size)
    sw.serial = serial
    start = time.monotonic()
    try:
        return run_guests(work, output, binary, source, digest, n, timeout, accel, sw)
    except Exception as exc:
        # ExitStack has stopped the guests and bridge before taking a snapshot.
        case = dict(success=False, error=str(exc), accel=accel, clients=n,
                    bytes=size, source_sha256=digest, binary_sha256=t._sha256(binary),
                    trial_elapsed_s=time.monotonic()-start, partial_switch=sw.incomplete())
        (output / "case.json").write_text(json.dumps(case, indent=2))
        print("FANOUT_FAILED", output.name, json.dumps(case), flush=True)
        raise


def run_guests(work, output, binary, source, digest, n, timeout, accel, sw):
    work.mkdir()
    size = sw.size
    fw = t._find_ovmf()
    disks = [work / f"disk{i}.raw" for i in range(n+1)]
    boots = [work / f"boot{i}.raw" for i in range(n+1)]
    for i in range(n+1):
        # Keep the original host fixture outside every VM. The server reads
        # only its verified FAT copy. All other exposed disks are scratch files.
        env.create_blank_image(disks[i], size//MIB)
        boot_disk(boots[i], binary, None if i else source)
    with ExitStack() as stack:
        # The legacy transport serializes all peer writes under the same lock.
        # Keep it reproducible, but run a matched pair with per-port FIFOs by default.
        link = LossBridge(n + 1) if sw.serial else BufferedBridge(n + 1)
        link.fault = sw
        link.start()
        stack.callback(link.close)
        guests = [spawn(stack, work, output, fw, link, i, disks[i], boots[i], accel)
                  for i in range(n+1)]
        try:
            wall = drive(guests, source, link, timeout, output)
        finally:
            # Stop before normal VM shutdown can be mistaken for early EOF.
            link.close()
            timing = dict(backend="serial_tcp") if sw.serial else link.metrics()
            (output / "ports.json").write_text(json.dumps(timing, indent=2))
        check(not link.error, f"switch failure {link.error}")
    hashes = [t._sha256(path) for path in disks[1:]]
    check(len(hashes) == n and all(h == digest for h in hashes), f"target mismatch: {hashes}")
    stations = validate(output, n, size, digest)
    for log in sorted(output.glob("*_log.txt")):
        for line in log.read_text(errors="replace").splitlines():
            if line.startswith(("REPLAY_CREDIT_RESULT", "REPAIR_WINDOW_RESULT",
                                "REPLAY_GUARD_RESULT", "TX_PIPE_RESULT", "SERVER_UI_RESULT",
                                "JOB_FLUSH_RESULT", "RX_DIAG_RESULT", "RX_DISK_RESULT")):
                print("LAB_COUNTERS", accel, output.name, log.stem, line[:400])
    tx = re.search(r"(?m)^TX_PIPE_RESULT submitted=(\d+) ", (output/"server_log.txt").read_text(errors="replace"))
    check(tx and int(tx[1]) == sw.eof_seq+1, "forward and EOF ledgers disagree")
    case = dict(success=True, accel=accel, clients=n, bytes=size, seed=12345, source_sha256=digest,
                binary_sha256=t._sha256(binary), destination_sha256=hashes, stations=stations,
                send_key_to_staged_and_dashboard_s=wall, host_switch=sw.result(), ports=timing)
    (output / "case.json").write_text(json.dumps(case, indent=2))
    print("FANOUT_PASS", output.name, json.dumps(case), flush=True)
    return case


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--before", type=Path, required=True)
    p.add_argument("--after", type=Path, required=True)
    p.add_argument("--clients", type=int, choices=(1, 2, 4, 8), default=4)
    p.add_argument("--mib", type=int, choices=(24, 64, 300), default=300)
    p.add_argument("--output", type=Path, required=True)
    p.add_argument("--accel", choices=("tcg", "kvm"), default="tcg")
    p.add_argument("--serial-bridge", action="store_true",
                   help="reproduce the per-frame synchronous switch used through run 369")
    p.add_argument("--timeout", type=int, default=900)
    args = p.parse_args()
    check(sys.platform == "linux", "requires Linux")
    for name in ("qemu-system-x86_64", "mkfs.fat", "mmd", "mcopy"):
        check(shutil.which(name), f"missing {name}")
    check(t._sha256(args.before) != t._sha256(args.after), "identical builds")
    args.output.mkdir(parents=True, exist_ok=True)
    check(not any(args.output.iterdir()), "output directory must be empty")
    cases = {}
    with TemporaryDirectory(prefix="titan-fan-") as temp:
        source = Path(temp) / "source.img"
        env.create_source_image(source, args.mib, 12345)
        digest = t._sha256(source)
        check(source.stat().st_size == args.mib*MIB, "source size changed")
        check(args.mib != 300 or digest == SOURCE_300, "unexpected 300 MiB source")
        print("FANOUT_INPUT", args.accel, args.clients, args.mib, digest, flush=True)
        for label, binary in (("before", args.before), ("after", args.after)):
            with TemporaryDirectory(dir=temp) as work:
                try:
                    cases[label] = trial(Path(work) / "lab", args.output / label,
                                         binary.resolve(strict=True), source, digest,
                                         args.clients, args.timeout, args.accel, args.serial_bridge)
                except Exception as exc:
                    import traceback
                    traceback.print_exc()
                    cases[label] = dict(success=False, error=str(exc))
    (args.output / "pair.json").write_text(json.dumps(cases, indent=2))
    check(all(row["success"] for row in cases.values()), "incomplete fanout pair")
    print("MATCHED_FANOUT_PAIR", args.clients, args.mib, digest, flush=True)


if __name__ == "__main__":
    main()
