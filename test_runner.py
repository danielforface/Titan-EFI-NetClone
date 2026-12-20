#!/usr/bin/env python3
"""Automated 2-VM QEMU test harness for NetCloneApp.efi.

What it does:
- (Optional) builds NetCloneApp.efi
- boots two QEMU VMs (server + client) using OVMF
- automates the NetClone menu over serial (TCP chardev)
- captures UEFI serial logs + QEMU stdout/stderr
- compares SHA256 of dest disk vs source disk
- writes virtual_lab/report.json

Networking:
- Windows: uses QEMU socket listen/connect link (multicast bind is unreliable)
- Non-Windows: uses QEMU socket mcast backend

Requires:
- QEMU (qemu-system-x86_64)
- virtual_lab prepared by setup_env.py
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import socket
import subprocess
import sys
import threading
import time
from dataclasses import dataclass
from pathlib import Path


LAB_DIR = Path("virtual_lab")
VMFS_SERVER = LAB_DIR / "vmfs" / "server"
VMFS_CLIENT = LAB_DIR / "vmfs" / "client"
VMFS_CLIENT2 = LAB_DIR / "vmfs" / "client2"
DISKS_DIR = LAB_DIR / "disks"
OVMF_DIR = LAB_DIR / "ovmf"
LOGS_DIR = LAB_DIR / "logs"


ERROR_PATTERNS = [
    re.compile(r"\bERROR\b", re.IGNORECASE),
    re.compile(r"\bE[0-9A-Fa-f]{4}\b"),
    re.compile(r"\bFAIL\b", re.IGNORECASE),
    re.compile(r"\b(?:EFI_TIMEOUT|timed out|timeout)\b(?!\s*=\s*0\b)", re.IGNORECASE),
    re.compile(r"NetClone failed", re.IGNORECASE),
]

SUCCESS_PATTERNS = [
    re.compile(r"End of stream received", re.IGNORECASE),
    re.compile(r"Multicast send finished", re.IGNORECASE),
]


@dataclass(frozen=True)
class Firmware:
    mode: str  # "split" or "single"
    code: Path | None
    vars: Path | None
    fd: Path | None


def _is_windows() -> bool:
    return os.name == "nt"


def _which(exe: str) -> str | None:
    return shutil.which(exe)


def _default_qemu_exe() -> str | None:
    if not _is_windows():
        return None
    p = Path(os.environ.get("ProgramFiles", r"C:\Program Files")) / "qemu" / "qemu-system-x86_64.exe"
    return str(p) if p.is_file() else None


def _sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            b = f.read(1024 * 1024)
            if not b:
                break
            h.update(b)
    return h.hexdigest()


def _find_ovmf() -> Firmware:
    env_code = os.environ.get("OVMF_CODE")
    env_vars = os.environ.get("OVMF_VARS")
    env_fd = os.environ.get("OVMF_FD")

    if env_fd and Path(env_fd).is_file():
        return Firmware(mode="single", code=None, vars=None, fd=Path(env_fd))

    if env_code and env_vars and Path(env_code).is_file() and Path(env_vars).is_file():
        return Firmware(mode="split", code=Path(env_code), vars=Path(env_vars), fd=None)

    candidates: list[tuple[Path, Path]] = []

    # Prefer locally built OVMF from EDK2 (typically includes UEFI Network Stack / UDP4).
    if _is_windows():
        for fv in [
            Path(r"C:\edk2\Build\OvmfX64\RELEASE_VS2019\FV"),
            Path(r"C:\edk2\Build\OvmfX64\DEBUG_VS2019\FV"),
        ]:
            candidates.append((fv / "OVMF_CODE.fd", fv / "OVMF_VARS.fd"))

    # Linux distro locations.
    candidates += [
        (Path("/usr/share/OVMF/OVMF_CODE.fd"), Path("/usr/share/OVMF/OVMF_VARS.fd")),
        (Path("/usr/share/edk2/ovmf/OVMF_CODE.fd"), Path("/usr/share/edk2/ovmf/OVMF_VARS.fd")),
    ]

    # Windows QEMU installs.
    if _is_windows():
        pf = os.environ.get("ProgramFiles", r"C:\Program Files")
        pf86 = os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")
        for base in [
            Path(pf) / "qemu" / "share" / "qemu",
            Path(pf86) / "qemu" / "share" / "qemu",
            Path(pf) / "qemu" / "share",
            Path(pf86) / "qemu" / "share",
        ]:
            candidates.append((base / "OVMF_CODE.fd", base / "OVMF_VARS.fd"))
            candidates.append((base / "edk2-x86_64-code.fd", base / "edk2-i386-vars.fd"))
            candidates.append((base / "edk2-x86_64-secure-code.fd", base / "edk2-i386-vars.fd"))

    for code, vars_ in candidates:
        if code.is_file() and vars_.is_file():
            return Firmware(mode="split", code=code, vars=vars_, fd=None)

    # Single-file fallback.
    for fd in [
        Path("/usr/share/qemu/OVMF.fd"),
        Path(os.environ.get("ProgramFiles", r"C:\Program Files")) / "qemu" / "share" / "qemu" / "OVMF.fd",
    ]:
        if fd.is_file():
            return Firmware(mode="single", code=None, vars=None, fd=fd)

    raise FileNotFoundError(
        "OVMF not found. Run setup_env.py and/or set OVMF_CODE+OVMF_VARS or OVMF_FD."
    )


def _build_if_requested(build_cmd: str, do_build: bool) -> None:
    if not do_build:
        return

    if _is_windows():
        cmd = ["cmd.exe", "/c", build_cmd]
    else:
        cmd = [build_cmd]

    print(f"[build] running: {' '.join(cmd)}")
    p = subprocess.run(cmd, cwd=Path.cwd(), stdout=sys.stdout, stderr=sys.stderr)
    if p.returncode != 0:
        raise RuntimeError(f"Build failed with exit code {p.returncode}")


def _connect_tcp_with_retry(port: int, timeout_s: float) -> socket.socket:
    deadline = time.time() + timeout_s
    last_err: Exception | None = None
    while time.time() < deadline:
        try:
            sock = socket.create_connection(("127.0.0.1", port), timeout=0.5)
            sock.settimeout(0.5)
            return sock
        except Exception as e:
            last_err = e
            time.sleep(0.05)

    raise TimeoutError(f"Timed out connecting to serial TCP server on port {port}: {last_err}")


def _connect_tcp_hostport_with_retry(host: str, port: int, timeout_s: float) -> socket.socket:
    deadline = time.time() + timeout_s
    last_err: Exception | None = None
    while time.time() < deadline:
        try:
            sock = socket.create_connection((host, port), timeout=0.5)
            sock.settimeout(0.5)
            return sock
        except Exception as e:
            last_err = e
            time.sleep(0.05)
    raise TimeoutError(f"Timed out connecting to {host}:{port}: {last_err}")


def _mon_send(monitor: socket.socket, cmd: str) -> None:
    # QEMU human monitor protocol is line oriented.
    if not cmd.endswith("\n"):
        cmd += "\n"
    monitor.sendall(cmd.encode("utf-8"))


def _mon_sendkey(monitor: socket.socket, key: str) -> None:
    _mon_send(monitor, f"sendkey {key}")


def _try_enable_network_stack_once(
    *,
    firmware: Firmware,
    vars_fd: Path,
    vmfs_dir: Path,
    disk_img: Path,
    serial_port: int,
    monitor_port: int,
    link_port: int,
    mcast: str,
    mac: str,
    mem_mb: int,
    log_path: Path,
    mode: str,
) -> None:
    """Best-effort firmware UI automation.

    This uses QEMU monitor `sendkey` to navigate OVMF UI and enable the setting.
    It is intentionally resilient (spams keys) because menu timing varies.
    """

    qemu = _which("qemu-system-x86_64") or _default_qemu_exe()
    if qemu is None:
        raise FileNotFoundError("qemu-system-x86_64 not found on PATH")

    if _is_windows():
        netdev = f"socket,id=net0,listen=127.0.0.1:{link_port}"  # standalone for config
    else:
        netdev = f"socket,id=net0,mcast={mcast}:{link_port}"

    # For firmware setup automation, avoid booting NetClone (it steals focus and timing).
    # Mount an empty FAT volume so OVMF reliably falls back to Boot Manager.
    cfg_vmfs_dir = LAB_DIR / "vmfs" / f"_cfg_empty_{serial_port}_{mode}"
    if cfg_vmfs_dir.exists():
        shutil.rmtree(cfg_vmfs_dir)
    cfg_vmfs_dir.mkdir(parents=True, exist_ok=True)

    cmd: list[str] = [
        qemu,
        "-machine",
        "q35",
        "-fw_cfg",
        "name=opt/org.tianocore/VirtioNetSupport,string=yes",
        "-fw_cfg",
        "name=opt/org.tianocore/IPv4Support,string=yes",
        "-cpu",
        "qemu64",
        "-smp",
        "1",
        "-m",
        str(mem_mb),
        "-no-reboot",
        "-display",
        "none",
        "-netdev",
        netdev,
        "-device",
        f"virtio-net-pci,netdev=net0,mac={mac}",
        "-drive",
        f"if=virtio,format=raw,file={disk_img}",
        "-drive",
        f"if=virtio,format=raw,file=fat:rw:{cfg_vmfs_dir}",
        "-chardev",
        f"socket,id=charserial,host=127.0.0.1,port={serial_port},server=on,wait=off",
        "-serial",
        "chardev:charserial",
        "-monitor",
        f"tcp:127.0.0.1:{monitor_port},server=on,wait=off",
        "-name",
        f"ovmf-config-{mode}",
    ]

    if firmware.mode == "single":
        assert firmware.fd is not None
        cmd += ["-bios", str(firmware.fd)]
    else:
        assert firmware.code is not None
        cmd += [
            "-drive",
            f"if=pflash,format=raw,readonly=on,file={firmware.code}",
            "-drive",
            f"if=pflash,format=raw,file={vars_fd}",
        ]

    stop_evt = threading.Event()
    stats: dict = {}
    serial_sock: socket.socket | None = None
    mon_sock: socket.socket | None = None

    out_path = log_path
    out_path.write_text("", encoding="utf-8")

    # Start paused so we can reliably inject early boot keys.
    cmd.insert(1, "-S")
    p = subprocess.Popen(cmd, cwd=Path.cwd(), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        mon_sock = _connect_tcp_hostport_with_retry("127.0.0.1", monitor_port, timeout_s=10)

        # Begin execution.
        _mon_send(mon_sock, "cont")

        # Start capturing serial after we start (pflash UI output still goes to serial).
        serial_sock = _connect_tcp_with_retry(serial_port, timeout_s=10)
        t = threading.Thread(target=_serial_reader, args=(serial_sock, out_path, stop_evt, stats), daemon=True)
        t.start()

        # Enter UI early: ESC gets the front page; F2 gets Setup.
        # Spam for a couple seconds to catch prompt windows.
        spam_key = "esc" if mode == "esc" else "f2"
        spam_count = 20 if spam_key == "esc" else 60
        for _ in range(spam_count):
            _mon_sendkey(mon_sock, spam_key)
            time.sleep(0.05)
        time.sleep(0.4)

        # If we're at the "Press any key to enter the Boot Manager Menu" prompt, actually press a key.
        try:
            _wait_tail_any(stats, ["Press any key to enter the Boot Manager Menu."], timeout_s=4.0)
            _mon_sendkey(mon_sock, "ret")
            time.sleep(0.2)
            _mon_sendkey(mon_sock, "ret")
            time.sleep(0.2)
        except Exception:
            pass

        # First, reach the boot device picker, then pick "EFI Firmware Setup".
        try:
            _wait_tail_any(stats, ["Please select boot device:"], timeout_s=12.0)
            for _ in range(12):
                _mon_sendkey(mon_sock, "up")
                time.sleep(0.03)
            _mon_sendkey(mon_sock, "ret")
            time.sleep(0.8)
        except Exception:
            pass

        # Firmware setup front page typically prints platform/CPU/RAM info.
        # Kick once with ESC to reach the BootManagerMenuApp UI.
        try:
            _wait_tail_any(stats, ["Standard PC (Q35", "pc-q35"], timeout_s=8.0)
            _mon_sendkey(mon_sock, "esc")
            time.sleep(0.2)
            _mon_sendkey(mon_sock, "esc")
            time.sleep(0.2)
        except Exception:
            pass

        # Now aim to drive BootManagerMenuApp UI (Device Manager/Boot Manager/etc).
        # If we can't see the main menu text, stop here (avoid sending random keys).
        try:
            _wait_tail_any(stats, ["Select Language", "Choisir la Langue"], timeout_s=10.0)
        except Exception:
            return

        # Close any popups; make sure focus leaves the language selector before hitting ENTER.
        for _ in range(3):
            _mon_sendkey(mon_sock, "esc")
            time.sleep(0.1)

        # DOWN once from the language row should land on "Device Manager".
        _mon_sendkey(mon_sock, "down")
        time.sleep(0.15)
        _mon_sendkey(mon_sock, "ret")
        time.sleep(0.9)

        # If we got into Device Manager, open OVMF Platform Configuration.
        # The Network Stack toggle lives there (Network Device List often shows no toggles).
        try:
            _wait_tail_any(stats, ["Device Manager"], timeout_s=2.5)
        except Exception:
            return

        # The Device Manager list typically:
        # 1) Driver Health Manager
        # 2) RAM Disk Configuration
        # 3) OVMF Platform Configuration
        # 4) Network Device List
        for _ in range(2):
            _mon_sendkey(mon_sock, "down")
            time.sleep(0.12)
        _mon_sendkey(mon_sock, "ret")
        time.sleep(0.25)
        _mon_sendkey(mon_sock, "ret")
        time.sleep(0.6)

        # Wait for the configuration page to actually render before doing any checks.
        # (Otherwise the serial tail may still contain the Device Manager list.)
        try:
            _wait_tail_any(
                stats,
                [
                    "OVMF Platform Configuration",
                    "Platform Configuration",
                    "Change Preferred Resolution",
                    "Secure Boot",
                    "Network",
                ],
                timeout_s=8.0,
            )
        except Exception:
            return

        # Best-effort toggle sequence:
        # - try to jump to Network-related entry via 'n'
        # - try SPACE (checkbox-style)
        # - try ENTER then DOWN+ENTER (dropdown-style)
        for _ in range(3):
            _mon_sendkey(mon_sock, "n")
            time.sleep(0.12)

        _mon_sendkey(mon_sock, "spc")
        time.sleep(0.15)

        _mon_sendkey(mon_sock, "ret")
        time.sleep(0.25)
        _mon_sendkey(mon_sock, "down")
        time.sleep(0.15)
        _mon_sendkey(mon_sock, "ret")
        time.sleep(0.25)

        # Save & exit (F10, then 'y').
        _mon_sendkey(mon_sock, "f10")
        time.sleep(0.25)
        _mon_sendkey(mon_sock, "y")
        time.sleep(1.0)

        # Let it run briefly so variable store updates hit disk, then quit cleanly.
        time.sleep(3.0)
        try:
            _mon_send(mon_sock, "quit")
        except Exception:
            pass
        time.sleep(0.5)
    finally:
        stop_evt.set()
        if serial_sock is not None:
            try:
                serial_sock.close()
            except Exception:
                pass
        if mon_sock is not None:
            try:
                mon_sock.close()
            except Exception:
                pass
        if p.poll() is None:
            p.terminate()
            try:
                p.wait(timeout=5)
            except Exception:
                p.kill()


def _auto_enable_network_stack(
    *,
    firmware: Firmware,
    server_vars: Path,
    client1_vars: Path,
    client2_vars: Path | None,
    source_img: Path,
    dest1_img: Path,
    dest2_img: Path | None,
    mem_mb: int,
    mcast: str,
    base_link_port: int,
) -> None:
    """Attempt to enable the OVMF "UEFI Network Stack" setting for all VARS files."""

    LOGS_DIR.mkdir(parents=True, exist_ok=True)
    attempts = [
        (server_vars, VMFS_SERVER, source_img, "52:54:00:12:34:11", "server"),
        (client1_vars, VMFS_CLIENT, dest1_img, "52:54:00:12:34:12", "client1"),
    ]
    if client2_vars is not None and dest2_img is not None:
        attempts.append((client2_vars, VMFS_CLIENT2, dest2_img, "52:54:00:12:34:13", "client2"))

    for i, (vars_fd, vmfs, disk, mac, tag) in enumerate(attempts):
        # Use unique ports per VM config run.
        serial_port = 5101 + i
        monitor_port = 6101 + i
        link_port = base_link_port + 100 + i

        # Two strategies: ESC front page, then F2 setup.
        log1 = LOGS_DIR / f"ovmf_cfg_{tag}_esc.txt"
        try:
            _try_enable_network_stack_once(
                firmware=firmware,
                vars_fd=vars_fd,
                vmfs_dir=vmfs,
                disk_img=disk,
                serial_port=serial_port,
                monitor_port=monitor_port,
                link_port=link_port,
                mcast=mcast,
                mac=mac,
                mem_mb=mem_mb,
                log_path=log1,
                mode="esc",
            )
        except Exception as e:
            print(f"[auto-enable-network-stack] {tag} (esc) best-effort failed: {e}")

        log2 = LOGS_DIR / f"ovmf_cfg_{tag}_f2.txt"
        try:
            _try_enable_network_stack_once(
                firmware=firmware,
                vars_fd=vars_fd,
                vmfs_dir=vmfs,
                disk_img=disk,
                serial_port=serial_port,
                monitor_port=monitor_port,
                link_port=link_port,
                mcast=mcast,
                mac=mac,
                mem_mb=mem_mb,
                log_path=log2,
                mode="f2",
            )
        except Exception as e:
            print(f"[auto-enable-network-stack] {tag} (f2) best-effort failed: {e}")


def _serial_reader(sock: socket.socket, log_path: Path, stop_evt: threading.Event, stats: dict) -> None:
    log_path.parent.mkdir(parents=True, exist_ok=True)
    with log_path.open("wb") as f:
        while not stop_evt.is_set():
            try:
                data = sock.recv(4096)
                if not data:
                    break
                f.write(data)
                f.flush()

                stats["bytes"] = stats.get("bytes", 0) + len(data)
                tail: bytes = stats.get("tail", b"")
                stats["tail"] = (tail + data)[-256 * 1024 :]
            except socket.timeout:
                continue
            except Exception:
                break


def _tail_has(stats: dict, needle: str) -> bool:
    tail: bytes = stats.get("tail", b"")
    return needle.encode("utf-8") in tail


def _full_audit_digest(data: bytes, expected_size: int) -> str:
    """A serial read may end anywhere, including halfway through the digest."""
    pattern = (rb"BOOT_FORENSIC_FULL_DISK_SHA256=([0-9a-f]{64}) bytes="
               + str(expected_size).encode("ascii") + rb" success=1[\r\n]")
    results = re.findall(pattern, data)
    return results[-1].decode("ascii") if results else ""


def _wait_tail(stats: dict, needle: str, timeout_s: float) -> None:
    deadline = time.time() + timeout_s
    while time.time() < deadline:
        if _tail_has(stats, needle):
            return
        time.sleep(0.05)
    raise TimeoutError(f"Timed out waiting for serial marker {needle!r}")


def _wait_tail_any(stats: dict, needles: list[str], timeout_s: float) -> str:
    deadline = time.time() + timeout_s
    while time.time() < deadline:
        for needle in needles:
            if _tail_has(stats, needle):
                return needle
        time.sleep(0.05)
    raise TimeoutError(f"Timed out waiting for any serial marker: {needles!r}")


def _match_unique_virtual_disk(stats: dict, expected_bytes: int) -> str:
    """Select the disposable data disk by expected size, never by arbitrary index.

    Unlike the old hard-coded index '1', this fails closed when the FAT
    staging volume is indistinguishable from the virtual data disk.
    """
    tail = stats.get("tail", b"").decode("utf-8", errors="ignore").replace("\r", "\n")
    candidates = re.findall(
        r"(?m)^\s*\[(\d)\]\s+(\d+)\s+MiB\s+BlockSize=",
        tail,
    )
    expected_mib = expected_bytes // (1024 * 1024)
    matches = [index for index, mib in candidates if int(mib) == expected_mib]
    matches = sorted(set(matches))
    if len(matches) != 1:
        raise RuntimeError(
            f"Cannot uniquely identify disposable disk of {expected_mib} MiB "
            f"(observed={candidates}, matched={matches}); refusing writes"
        )
    return matches[0]


def _send_keys(sock: socket.socket, text: str) -> None:
    sock.sendall(text.encode("utf-8", errors="ignore"))


def _leave_gop(sock: socket.socket, stats: dict, timeout_s: float) -> float:
    """Require a new console transition, never a previous wizard's exit."""
    # The probes run during preflight, long before the 256 KiB tail fills.
    # Reject truncated history rather than accepting an old/replayed marker.
    before = stats.get("tail", b"")
    _send_keys(sock, "g")
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        tail = stats.get("tail", b"")
        if not tail.startswith(before):
            raise RuntimeError("Serial history rolled during GOP transition")
        new = tail[len(before):]
        fallback = new.find(b"TITAN / CONSOLE (explicit G fallback)")
        # NcUiShowRecentLog may replay an earlier GUI_EXIT_CONSOLE.
        end_log = new.find(b"Choose an option from the last prompt.", max(fallback, 0))
        if fallback >= 0 and end_log >= 0 and b"GUI_EXIT_CONSOLE" in new[end_log:]:
            # NcUiToggleGraphics ignores a second G for 350 ms. Measure
            # from the guest's acknowledgement, not host key injection.
            return time.monotonic() + 0.350 + 0.150
        time.sleep(0.05)
    raise TimeoutError("Missing fresh GOP -> console acknowledgement")


def _enter_gop_after_exit(sock: socket.socket, earliest: float) -> None:
    remaining = earliest - time.monotonic()
    if remaining > 0:
        time.sleep(remaining)
    _send_keys(sock, "g")


def _fleet_station_progress(server_text: str, ip: str) -> dict:
    """Accept only named firmware rows matching a registered NCNM identity."""
    names = set(re.findall(
        r"(?m)^PROVISION_NAME_REGISTERED ip=" + re.escape(ip)
        + r" name=([A-Z0-9-]{1,15})\b", server_text))
    rows = re.findall(
        r"(?m)^" + re.escape(ip)
        + r"\s+([A-Z0-9-]{1,15})\s+\[[#.]+\]\s+(\d{1,3})%\s+([A-Z*]+)",
        server_text)
    valid = [(name, int(percent), state) for name, percent, state in rows
             if int(percent) <= 100 and name in names]
    values = [percent for _, percent, _ in valid]
    return {
        "samples": len(values),
        "max_percent": max(values) if values else 0,
        "monotonic": values == sorted(values),
        "flushed": any(percent == 100 and state == "FLUSHED*"
                       for _, percent, state in valid),
        "registered_name": sorted(names),
    }


def _scan_patterns(path: Path) -> dict:
    res: dict[str, list[str]] = {"errors": [], "success": []}
    if not path.is_file():
        return res

    txt = path.read_text("utf-8", errors="ignore")

    # A retry is not a terminal failure, but only a proven successful
    # forward ledger can authorize ignoring its *exact* diagnostic line.
    # Never suppress other errors, failed recovery, or missing ledger.
    retry = re.findall(
        r"(?m)^TX_RETRY_RESULT accepted=(\d+) recovered=(\d+) exhausted=(\d+) pollFaults=(\d+)\s*$", txt)
    ledger = re.findall(
        r"(?m)^TX_PIPE_RESULT submitted=(\d+) completed=(\d+) [^\r\n]* status=Success\s*$", txt)
    if len(retry) == 1 and len(ledger) == 1:
        accepted, recovered, exhausted, _ = map(int, retry[0])
        submitted, completed = map(int, ledger[0])
        if submitted > 0 and submitted == completed and exhausted == 0 and accepted >= recovered:
            txt = re.sub(
                r"(?m)^TX_(?:FORWARD|SUBMIT)_RETRY seq=\d+ attempt=\d+ status=(?:Device Error|Timeout|Out of Resources|Not Ready)[ \t]*\r?$",
                "", txt)
    for pat in ERROR_PATTERNS:
        if pat.search(txt):
            res["errors"].append(pat.pattern)

    for pat in SUCCESS_PATTERNS:
        if pat.search(txt):
            res["success"].append(pat.pattern)

    return res


def qemu_cmd(
    *,
    name: str,
    firmware: Firmware,
    vars_fd: Path | None,
    vmfs_dir: Path,
    disk_img: Path,
    serial_port: int,
    mcast: str,
    link_port: int,
    net_listen: bool,
    mac: str,
    mem_mb: int,
) -> list[str]:
    qemu = _which("qemu-system-x86_64") or _default_qemu_exe()
    if qemu is None:
        raise FileNotFoundError(
            "qemu-system-x86_64 not found on PATH. Install QEMU and retry. "
            "Windows: winget install -e --id QEMU.QEMU"
        )

    if _is_windows():
        if net_listen:
            netdev = f"socket,id=net0,listen=127.0.0.1:{link_port}"
        else:
            netdev = f"socket,id=net0,connect=127.0.0.1:{link_port}"
    else:
        netdev = f"socket,id=net0,mcast={mcast}:{link_port}"

    cmd: list[str] = [
        qemu,
        "-machine",
        "q35",
        "-fw_cfg",
        "name=opt/org.tianocore/VirtioNetSupport,string=yes",
        "-fw_cfg",
        "name=opt/org.tianocore/IPv4Support,string=yes",
        "-cpu",
        "qemu64",
        "-smp",
        "1",
        "-m",
        str(mem_mb),
        "-no-reboot",
        "-display",
        "none",
        "-monitor",
        "none",
        "-netdev",
        netdev,
        "-device",
        f"virtio-net-pci,netdev=net0,mac={mac}",
        # Capture this virtual NIC's traffic for transport fault localization.
        "-object",
        f"filter-dump,id=netdump,netdev=net0,file={LOGS_DIR / (name + '_net.pcap')}",
        "-drive",
        f"if=virtio,format=raw,file={disk_img}",
        "-drive",
        f"if=virtio,format=raw,file=fat:rw:{vmfs_dir}",
        "-chardev",
        f"socket,id=charserial,host=127.0.0.1,port={serial_port},server=on,wait=off",
        "-serial",
        "chardev:charserial",
        "-name",
        name,
    ]

    if firmware.mode == "single":
        assert firmware.fd is not None
        cmd += ["-bios", str(firmware.fd)]
    else:
        assert firmware.code is not None
        assert vars_fd is not None
        cmd += [
            "-drive",
            f"if=pflash,format=raw,readonly=on,file={firmware.code}",
            "-drive",
            f"if=pflash,format=raw,file={vars_fd}",
        ]

    return cmd


def main() -> int:
    ap = argparse.ArgumentParser(description="Run NetClone automated 2-VM QEMU test")
    ap.add_argument("--no-build", action="store_true", help="Skip compiling NetCloneApp.efi")
    ap.add_argument("--build-cmd", default="build.cmd" if _is_windows() else "./build.sh")
    ap.add_argument("--timeout", type=int, default=240, help="Max seconds to wait for test")
    ap.add_argument("--clients", type=int, choices=[1, 2], default=2, help="Number of client VMs (1 or 2)")
    ap.add_argument("--sparse-image", action="store_true", help="Test sequenced v2 zero extents with disposable sparse source")
    ap.add_argument("--indexed-image", action="store_true", help="Test direct NEXT TITANIX1 source in the mature server")
    ap.add_argument("--async-client1", action="store_true", help="Opt client1 into firmware BlockIo2 (when supported)")
    ap.add_argument("--gui-probe", action="store_true", help="Open real GOP server cockpit, screenshot it, then return to CLI before cloning")
    ap.add_argument("--gui-monitor-port", type=int, default=5099)
    fault_modes = ap.add_mutually_exclusive_group()
    fault_modes.add_argument("--isolated-repair-fault", action="store_true",
                             help="Drop a RAW burst only on client1 until a targeted repair arrives")
    fault_modes.add_argument("--silent-suffix-fault", action="store_true", help="Test-only TCP Ethernet bridge: drop data suffix until recovery head; lose first EOF")
    ap.add_argument(
        "--auto-enable-network-stack",
        action="store_true",
        help="Best-effort: try to enable OVMF 'UEFI Network Stack' in all VARS via QEMU monitor sendkey, then run the test.",
    )
    ap.add_argument("--mcast", default="239.0.0.1")
    ap.add_argument("--link-port", type=int, default=1234, help="QEMU socket link port (L2 bridge)")
    ap.add_argument("--serial-server-port", type=int, default=5001)
    ap.add_argument("--serial-client-port", type=int, default=5002, help="Client1 serial TCP port; client2 uses +1")
    ap.add_argument("--mem-mb", type=int, default=512)

    args = ap.parse_args()

    if not LAB_DIR.is_dir():
        raise FileNotFoundError("virtual_lab not found. Run setup_env.py first.")

    _build_if_requested(args.build_cmd, do_build=not args.no_build)

    firmware = _find_ovmf()

    source_img = DISKS_DIR / "source.img"
    dest1_img = DISKS_DIR / "dest.img"
    dest2_img = DISKS_DIR / "dest2.img"
    if not source_img.is_file() or not dest1_img.is_file():
        raise FileNotFoundError("Missing disks. Run setup_env.py first.")
    if args.clients == 2 and not dest2_img.is_file():
        raise FileNotFoundError("Missing dest2.img for 2-client run. Re-run setup_env.py.")

    if args.isolated_repair_fault and (args.clients != 2 or args.sparse_image or
            args.indexed_image or source_img.stat().st_size < 64 * 1024 * 1024):
        raise ValueError("isolated repair requires two clients and >=64MiB RAW")

    if args.sparse_image:
        import struct
        total = source_img.stat().st_size
        if total < 6 * 1024 * 1024 or total % 512 != 0:
            raise ValueError("--sparse-image requires a >=6 MiB, sector-aligned source")
        prefix = 1024 * 1024
        hole = 4 * 1024 * 1024
        with source_img.open("r+b") as f:
            f.seek(prefix)
            f.write(b"\x00" * hole)
        with source_img.open("rb") as f:
            beginning = f.read(prefix)
            f.seek(prefix + hole)
            ending = f.read()
        sparse_path = VMFS_SERVER / "source.img"
        with sparse_path.open("wb") as out:
            out.write(struct.pack("<8sIIQ", b"NCLSPRS1", 1, 512, total))
            out.write(struct.pack("<II", 1, len(beginning)))
            out.write(beginning)
            out.write(struct.pack("<II", 0, hole))
            out.write(struct.pack("<II", 1, len(ending)))
            out.write(ending)
            out.write(struct.pack("<II", 2, 0))
        print(f"[qemu] v2 sparse source: {total} expanded bytes, "
              f"{sparse_path.stat().st_size} stored bytes, 4MiB ZERO",
              flush=True)

    if args.indexed_image:
        if args.sparse_image or args.silent_suffix_fault:raise ValueError("select one source fixture")
        from tools.indexed_fixture import build
        build(source_img,VMFS_SERVER/"next-fixture")
        (VMFS_SERVER/"source.img").unlink(missing_ok=True)

    server_vars = OVMF_DIR / "OVMF_SERVER_VARS.fd"
    client_vars = OVMF_DIR / "OVMF_CLIENT_VARS.fd"
    client2_vars = OVMF_DIR / "OVMF_CLIENT2_VARS.fd"
    if firmware.mode == "split":
        if not server_vars.is_file() or not client_vars.is_file() or (args.clients == 2 and not client2_vars.is_file()):
            assert firmware.vars is not None
            server_vars.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(firmware.vars, server_vars)
            shutil.copy2(firmware.vars, client_vars)
            if args.clients == 2:
                shutil.copy2(firmware.vars, client2_vars)

    if args.auto_enable_network_stack and firmware.mode == "split":
        _auto_enable_network_stack(
            firmware=firmware,
            server_vars=server_vars,
            client1_vars=client_vars,
            client2_vars=client2_vars if args.clients == 2 else None,
            source_img=source_img,
            dest1_img=dest1_img,
            dest2_img=dest2_img if args.clients == 2 else None,
            mem_mb=args.mem_mb,
            mcast=args.mcast,
            base_link_port=args.link_port,
        )

    LOGS_DIR.mkdir(parents=True, exist_ok=True)
    server_log = LOGS_DIR / "server_log.txt"
    client1_log = LOGS_DIR / "client_log.txt"
    client2_log = LOGS_DIR / "client2_log.txt"
    report_path = LAB_DIR / "report.json"

    server_log.write_text("", encoding="utf-8")
    client1_log.write_text("", encoding="utf-8")
    if args.clients == 2:
        client2_log.write_text("", encoding="utf-8")

    server_cmd = qemu_cmd(
        name="netclone-server",
        firmware=firmware,
        vars_fd=server_vars if firmware.mode == "split" else None,
        vmfs_dir=VMFS_SERVER,
        disk_img=source_img,
        serial_port=args.serial_server_port,
        mcast=args.mcast,
        link_port=args.link_port,
        net_listen=True,
        mac="52:54:00:12:34:01",
        mem_mb=args.mem_mb,
    )
    if args.gui_probe:
        # No OS desktop: QEMU HMP screenshots its virtual UEFI GOP framebuffer.
        # The monitor is a diagnostic socket, NOT a NetClone product service.
        at = server_cmd.index("-monitor")
        server_cmd[at + 1] = f"tcp:127.0.0.1:{args.gui_monitor_port},server,nowait"
    client_cmd = qemu_cmd(
        name="netclone-client1",
        firmware=firmware,
        vars_fd=client_vars if firmware.mode == "split" else None,
        vmfs_dir=VMFS_CLIENT,
        disk_img=dest1_img,
        serial_port=args.serial_client_port,
        mcast=args.mcast,
        link_port=args.link_port,
        net_listen=False,
        mac="52:54:00:12:34:02",
        mem_mb=args.mem_mb,
    )

    if args.gui_probe:
        at = client_cmd.index("-monitor")
        client_cmd[at+1] = f"tcp:127.0.0.1:{args.gui_monitor_port+1},server,nowait"

    client2_cmd: list[str] | None = None
    if args.clients == 2:
        client2_cmd = qemu_cmd(
            name="netclone-client2",
            firmware=firmware,
            vars_fd=client2_vars if firmware.mode == "split" else None,
            vmfs_dir=VMFS_CLIENT2,
            disk_img=dest2_img,
            serial_port=args.serial_client_port + 1,
            mcast=args.mcast,
            link_port=args.link_port,
            net_listen=False,
            mac="52:54:00:12:34:03",
            mem_mb=args.mem_mb,
        )

    loss_bridge = None
    if args.silent_suffix_fault or args.isolated_repair_fault:
        if args.clients != 2 or source_img.stat().st_size < 64 * 1024 * 1024 or args.sparse_image:
            raise ValueError("silent suffix test requires two clients and >=64MiB RAW")
        from tools.qemu_loss_bridge import LossBridge
        loss_bridge = LossBridge(3, isolated=args.isolated_repair_fault)
        for cmd, port in zip((server_cmd, client_cmd, client2_cmd), loss_bridge.ports):
            cmd[cmd.index("-netdev")+1] = f"socket,id=net0,connect=127.0.0.1:{port}"

    # Verify guest boot media is exact for this scenario BEFORE powering on.
    # A prior case may have left mutable QEMU VVFAT staging inconsistent.
    staged_expected = _sha256(Path("NetCloneApp.efi"))
    for boot_dir in [VMFS_SERVER, VMFS_CLIENT] + ([VMFS_CLIENT2] if args.clients == 2 else []):
        staged = boot_dir / "NetCloneApp.efi"
        if not staged.is_file() or _sha256(staged) != staged_expected:
            raise RuntimeError(f"Guest UEFI staging mismatch: {staged}")
        # If BOOTX64.EFI is the native app (no Shell), require exact equality.
        fallback = boot_dir / "EFI" / "BOOT" / "BOOTX64.EFI"
        if not fallback.is_file():
            raise RuntimeError(f"Missing firmware bootstrap: {fallback}")
        if fallback.stat().st_size == Path("NetCloneApp.efi").stat().st_size and _sha256(fallback) != staged_expected:
            raise RuntimeError(f"Unexpected EFI bootstrap binary: {fallback}")
    print("[qemu] scenario boot staging SHA256 verified", flush=True)

    print("[qemu] server:")
    print(" ", " ".join(map(str, server_cmd)))
    print("[qemu] client1:")
    print(" ", " ".join(map(str, client_cmd)))
    if client2_cmd is not None:
        print("[qemu] client2:")
        print(" ", " ".join(map(str, client2_cmd)))

    server_qemu_stdout = LOGS_DIR / "server_qemu_stdout.txt"
    server_qemu_stderr = LOGS_DIR / "server_qemu_stderr.txt"
    client1_qemu_stdout = LOGS_DIR / "client_qemu_stdout.txt"
    client1_qemu_stderr = LOGS_DIR / "client_qemu_stderr.txt"
    client2_qemu_stdout = LOGS_DIR / "client2_qemu_stdout.txt"
    client2_qemu_stderr = LOGS_DIR / "client2_qemu_stderr.txt"

    server_out_f = server_qemu_stdout.open("wb")
    server_err_f = server_qemu_stderr.open("wb")
    client1_out_f = client1_qemu_stdout.open("wb")
    client1_err_f = client1_qemu_stderr.open("wb")
    client2_out_f = client2_qemu_stdout.open("wb")
    client2_err_f = client2_qemu_stderr.open("wb")

    if loss_bridge is not None:
        loss_bridge.start()
    server_p = subprocess.Popen(server_cmd, cwd=Path.cwd(), stdout=server_out_f, stderr=server_err_f)
    time.sleep(0.2)  # let server create listener
    client1_p = subprocess.Popen(client_cmd, cwd=Path.cwd(), stdout=client1_out_f, stderr=client1_err_f)
    client2_p = None
    if client2_cmd is not None:
        client2_p = subprocess.Popen(client2_cmd, cwd=Path.cwd(), stdout=client2_out_f, stderr=client2_err_f)

    stop_evt = threading.Event()
    server_stats: dict = {}
    client1_stats: dict = {}
    client2_stats: dict = {}

    server_sock: socket.socket | None = None
    client1_sock: socket.socket | None = None
    client2_sock: socket.socket | None = None

    start_ts = time.time()
    run_error: str | None = None

    try:
        try:
            server_sock = _connect_tcp_with_retry(args.serial_server_port, timeout_s=10)
            client1_sock = _connect_tcp_with_retry(args.serial_client_port, timeout_s=10)
            if args.clients == 2:
                client2_sock = _connect_tcp_with_retry(args.serial_client_port + 1, timeout_s=10)

            t1 = threading.Thread(target=_serial_reader, args=(server_sock, server_log, stop_evt, server_stats), daemon=True)
            t2 = threading.Thread(target=_serial_reader, args=(client1_sock, client1_log, stop_evt, client1_stats), daemon=True)
            t1.start()
            t2.start()
            if client2_sock is not None:
                t3 = threading.Thread(target=_serial_reader, args=(client2_sock, client2_log, stop_evt, client2_stats), daemon=True)
                t3.start()

            # Wait for NetClone UI to appear.
            _wait_tail(server_stats, "NetClone v", timeout_s=45)
            _wait_tail(client1_stats, "NetClone v", timeout_s=45)
            if args.clients == 2:
                _wait_tail(client2_stats, "NetClone v", timeout_s=45)

            _wait_tail(server_stats, "Choice (1-6):", timeout_s=45)
            _wait_tail(client1_stats, "Choice (1-6):", timeout_s=45)
            if args.gui_probe:
                # New PXE-safe boot: text first; GOP is never invoked before
                # the operator explicitly presses G. QEMU confirms both paths.
                _send_keys(client1_sock,"g")
                time.sleep(0.85)
                client_gui = LOGS_DIR / "client_gui_launcher.ppm"
                if client_gui.exists():
                    client_gui.unlink()
                with socket.create_connection(("127.0.0.1", args.gui_monitor_port+1), timeout=5) as mon:
                    mon.settimeout(5)
                    mon.sendall(f"screendump {client_gui.resolve()}\n".encode("utf-8"))
                    time.sleep(0.7)
                    try:
                        hmp=mon.recv(8192).decode("utf-8",errors="replace")
                        if "Error" in hmp or "error" in hmp:
                            raise RuntimeError("Client GUI screendump HMP failure: "+hmp[-200:])
                    except socket.timeout:
                        pass
                data = client_gui.read_bytes()
                if len(data)<100000 or not data.startswith(b"P6") or b"\xae\x91\xff" not in data:
                    raise RuntimeError("UEFI client graphical role launcher was not drawn in GOP")
                print("[qemu] UEFI CLIENT GUI LAUNCHER PASS: PXE G opt-in / violet GOP pixels",flush=True)
                # From this point the graphics must remain the sole owner of
                # the framebuffer across an actual *role -> verify* change.
                # Firmware Print() diagnostics are captured, not overlaid.
                _send_keys(client1_sock,"3")
                time.sleep(1.0)
                verification_shot=LOGS_DIR/"client_gui_verify_transition.ppm"
                if verification_shot.exists():
                    verification_shot.unlink()
                with socket.create_connection(("127.0.0.1",args.gui_monitor_port+1),timeout=5) as mon:
                    mon.settimeout(5)
                    mon.sendall(f"screendump {verification_shot.resolve()}\n".encode("utf-8"))
                    time.sleep(0.7)
                    try:
                        hmp=mon.recv(8192).decode("utf-8",errors="replace")
                        if "Error" in hmp or "error" in hmp:
                            raise RuntimeError("Client GUI transition screenshot failed: "+hmp[-200:])
                    except socket.timeout:
                        pass
                changed=verification_shot.read_bytes()
                if len(changed)!=len(data) or b"\xae\x91\xff" not in changed:
                    raise RuntimeError("Role -> verification lost graphical mode")
                pixels_different=sum(1 for x,y in zip(data,changed) if x!=y)
                if pixels_different<10000:
                    raise RuntimeError("Role -> verification produced no distinct graphical screen")
                print(f"[qemu] GUI CONTINUITY PASS: {pixels_different} changed framebuffer bytes, no CLI handoff",flush=True)
                client_next_g = _leave_gop(client1_sock, client1_stats, timeout_s=15)
                print("[qemu] PXE GOP -> CONSOLE PASS: G is explicit and consumed",flush=True)
            if args.clients == 2:
                _wait_tail(client2_stats, "Choice (1-6):", timeout_s=45)

            # Client(s): restore from network stream.
            if not args.gui_probe:
                _send_keys(client1_sock, "3")
            if client2_sock is not None:
                _send_keys(client2_sock, "3")
            _wait_tail(client1_stats, "Choose 1 or 2 (explicit", timeout_s=45)
            _send_keys(client1_sock, "2")  # VERIFY read-back on client 1.
            if client2_sock is not None:
                _wait_tail(client2_stats, "Choose 1 or 2 (explicit", timeout_s=45)
                _send_keys(client2_sock, "1")

            # V1 boot audit is an explicit separate, read-only post-copy
            # decision. In a two-client run, exercise it on client 2 (the
            # synthetic image has no Windows GPT, so it must report an audit
            # error WITHOUT changing the independent clone/Flush outcome).
            _wait_tail(client1_stats, "Post-restore boot audit:", timeout_s=45)
            _send_keys(client1_sock, "1")  # skip for verified client 1
            if client2_sock is not None:
                _wait_tail(client2_stats, "Post-restore boot audit:", timeout_s=45)
                _send_keys(client2_sock, "2")  # post-copy read-only audit
            _wait_tail(client1_stats, "Network receiver storage engine:", timeout_s=45)
            _send_keys(client1_sock, "2" if args.async_client1 else "1")
            if client2_sock is not None:
                _wait_tail(client2_stats, "Network receiver storage engine:", timeout_s=45)
                _send_keys(client2_sock, "1")

            # Each named PXE receiver explicitly enters identity BEFORE
            # authorizing any destructive target disk. No automatic hostname.
            _wait_tail(client1_stats, "Client hostname (for example LAB-01)", timeout_s=45)
            _send_keys(client1_sock, "LAB-01\r")
            _wait_tail(client1_stats, "CLIENT_NAME_SELECTED=LAB-01", timeout_s=45)
            if client2_sock is not None:
                _wait_tail(client2_stats, "Client hostname (for example LAB-01)", timeout_s=45)
                _send_keys(client2_sock, "LAB-02\r")
                _wait_tail(client2_stats, "CLIENT_NAME_SELECTED=LAB-02", timeout_s=45)

            # Client(s): choose target disk.
            _wait_tail(client1_stats, "Choice (press 0-", timeout_s=45)
            _send_keys(client1_sock, _match_unique_virtual_disk(client1_stats, dest1_img.stat().st_size))
            if client2_sock is not None:
                _wait_tail(client2_stats, "Choice (press 0-", timeout_s=45)
                _send_keys(client2_sock, _match_unique_virtual_disk(client2_stats, dest2_img.stat().st_size))

            # Destructive target confirmation is intentionally separate from
            # selecting the disk number; never bypass this in firmware.
            _wait_tail(client1_stats, "Press uppercase W to authorize", timeout_s=45)
            if args.gui_probe:
                # An unknown physical disk is RED and write-disabled in GOP.
                # G is required to expose the true UEFI device path first.
                _enter_gop_after_exit(client1_sock, client_next_g)
                time.sleep(0.7)
                erase_gui=LOGS_DIR/"client_gui_erase.ppm"
                if erase_gui.exists():
                    erase_gui.unlink()
                with socket.create_connection(("127.0.0.1", args.gui_monitor_port+1), timeout=5) as mon:
                    mon.settimeout(5)
                    mon.sendall(f"screendump {erase_gui.resolve()}\n".encode("utf-8"))
                    time.sleep(0.7)
                    try:
                        hmp=mon.recv(8192).decode("utf-8",errors="replace")
                        if "Error" in hmp or "error" in hmp:
                            raise RuntimeError("Client erase view HMP failure: "+hmp[-200:])
                    except socket.timeout:
                        pass
                data=erase_gui.read_bytes()
                if len(data)<100000 or not data.startswith(b"P6"):
                    raise RuntimeError("No UEFI graphical target-review screen")
                # Red indicates the W authorization is intentionally blocked
                # by missing model/serial; violet is normal verified identity.
                blocked=b"\xfa\x71\x7b" in data
                known=b"\xae\x91\xff" in data
                if not (blocked or known):
                    raise RuntimeError("Unsafe/unknown GUI confirmation palette")
                print("[qemu] TARGET GUI PASS: "+("UNKNOWN-DISK BLOCKED" if blocked else "IDENTIFIED-DISK W") ,flush=True)
                _leave_gop(client1_sock, client1_stats, timeout_s=15)
                if blocked:
                    _wait_tail(client1_stats,"DISK IDENTITY INCOMPLETE: hardware path",timeout_s=15)
            _send_keys(client1_sock, "W")
            if client2_sock is not None:
                _wait_tail(client2_stats, "Press uppercase W to authorize", timeout_s=45)
                _send_keys(client2_sock, "W")

            # If UDP4 is missing, clients will error out immediately.
            for stats in [client1_stats, client2_stats] if args.clients == 2 else [client1_stats]:
                if _tail_has(stats, "UDP4 init failed") or _tail_has(stats, "Hint: enable UEFI Network Stack"):
                    raise RuntimeError("Client reported UDP4 init failed (UEFI Network Stack likely disabled)")

            # Server: enter server mode.
            _send_keys(server_sock, "4")
            _wait_tail(server_stats, "Choose 1 or 2 (explicit", timeout_s=45)
            if args.gui_probe:
                # Server text-safe startup; inspect source wizard only after
                # an explicit G, then use G to resume visible CLI automation.
                _send_keys(server_sock,"g")
                time.sleep(0.75)
                server_wizard = LOGS_DIR / "server_gui_source_wizard.ppm"
                if server_wizard.exists():
                    server_wizard.unlink()
                with socket.create_connection(("127.0.0.1", args.gui_monitor_port), timeout=5) as mon:
                    mon.settimeout(5)
                    mon.sendall(f"screendump {server_wizard.resolve()}\n".encode("utf-8"))
                    time.sleep(0.7)
                    try:
                        hmp = mon.recv(8192).decode("utf-8", errors="replace")
                        if "Error" in hmp or "error" in hmp:
                            raise RuntimeError("UEFI server wizard screendump failed: " + hmp[-200:])
                    except socket.timeout:
                        pass
                frame = server_wizard.read_bytes()
                if len(frame) < 100000 or not frame.startswith(b"P6") or b"\x57\xe0\xd9" not in frame:
                    raise RuntimeError("Server preflight wizard is missing cyan role-specific GOP pixels")
                print("[qemu] UEFI SERVER SOURCE WIZARD PASS: cyan role-specific GOP", flush=True)
                server_next_g = _leave_gop(server_sock, server_stats, timeout_s=15)
            _send_keys(server_sock, "2")

            # Server: pick volume.
            _wait_tail(server_stats, "Choice (press 0-", timeout_s=45)
            _send_keys(server_sock, "0")

            # Server: select image file.
            _wait_tail(server_stats, "Select image file", timeout_s=45)
            _wait_tail(server_stats, "Choice (press 0-", timeout_s=45)
            _send_keys(server_sock, "0")

            # Server: start send.
            marker = _wait_tail_any(
                server_stats,
                ["Press 'S'", "No UDP4 service binding found", "NetClone failed"],
                timeout_s=45,
            )
            if marker != "Press 'S'":
                raise RuntimeError("Server could not start UDP4 (UEFI Network Stack likely disabled)")

            if args.gui_probe:
                # Opening a REAL EFI framebuffer dashboard must not kill DHCP,
                # TFTP, READY or the native CLI used for destructive approval.
                # UART output intentionally stops when graphics owns GOP.
                # Therefore UI_MODE=GRAPHIC_FIRST_G is NOT observable in
                # serial output when the transition succeeds. Only verify
                # actual firmware-rendered graphics, never a print marker.
                _wait_tail(server_stats, "Keys: G=graphics  N=cohort", timeout_s=15)
                _enter_gop_after_exit(server_sock, server_next_g)
                screenshot = LOGS_DIR / "server_gui.ppm"
                image = b""
                for attempt in range(32):
                    if screenshot.exists():
                        screenshot.unlink()
                    with socket.create_connection(("127.0.0.1", args.gui_monitor_port), timeout=5) as mon:
                        mon.settimeout(5)
                        mon.sendall(f"screendump {screenshot.resolve()}\n".encode("utf-8"))
                        time.sleep(0.24)
                        try:
                            reply=mon.recv(8192).decode("utf-8",errors="replace")
                            if "Error" in reply or "error" in reply:
                                raise RuntimeError(f"HMP screendump error: {reply[-250:]}")
                        except socket.timeout:
                            pass
                    if screenshot.exists() and screenshot.stat().st_size >= 100_000:
                        image = screenshot.read_bytes()
                        if image.startswith(b"P6") and b"\x57\xe0\xd9" in image:
                            break
                    time.sleep(0.36)
                else:
                    raise RuntimeError(
                        "UEFI server never rendered verified TITAN cyan GOP "
                        "pixels in 32 framebuffer snapshots; CLI cannot pass")
                print(f"[qemu] GOP UI PASS: firmware display screenshot {screenshot.stat().st_size} bytes",flush=True)
                # Inspect an actual non-default tab: the image library is
                # generated from EFI_FILE_INFO of the selected source volume.
                _send_keys(server_sock, "4")
                time.sleep(0.7)
                library_shot = LOGS_DIR / "server_gui_images.ppm"
                if library_shot.exists():
                    library_shot.unlink()
                with socket.create_connection(("127.0.0.1", args.gui_monitor_port), timeout=5) as mon:
                    mon.settimeout(5)
                    mon.sendall(f"screendump {library_shot.resolve()}\n".encode("utf-8"))
                    time.sleep(0.9)
                    try:
                        reply = mon.recv(8192).decode("utf-8", errors="replace")
                        if "Error" in reply or "error" in reply:
                            raise RuntimeError(f"Image catalog screenshot failed: {reply[-250:]}")
                    except socket.timeout:
                        pass
                if not library_shot.is_file() or library_shot.stat().st_size != screenshot.stat().st_size:
                    raise RuntimeError("No valid image catalog screenshot from GOP")
                images_frame = library_shot.read_bytes()
                different = sum(a != b for a, b in zip(images_frame, image))
                if different < 3000:
                    raise RuntimeError("Image-library tab did not repaint firmware GOP framebuffer")
                catalog = re.search(r"GUI_IMAGE_CATALOG count=(\d+)", server_log.read_text(encoding="utf-8",errors="ignore"))
                if catalog is None or int(catalog.group(1)) < 1:
                    raise RuntimeError("No real .img catalogue discovered from EFI filesystem")
                print(f"[qemu] GOP IMAGE LIBRARY PASS: {catalog.group(1)} source images, {different} changed screenshot bytes", flush=True)
                _leave_gop(server_sock, server_stats, timeout_s=10)

            # Negative safety proof on real UEFI firmware: even if both clients
            # are already READY, a quorum of nine can never be satisfied by the
            # two provisioned VMs. S MUST refuse to transmit.
            _send_keys(server_sock, "n")
            _wait_tail(server_stats, "Required ready client count (1-128), then Enter:", timeout_s=15)
            _send_keys(server_sock, "9\r")
            _wait_tail(server_stats, "REQUIRED_READY=9", timeout_s=15)
            _send_keys(server_sock, "s")
            _wait_tail(server_stats, "WAITING_FOR_READY active=", timeout_s=15)
            print("[qemu] PASS: firmware refused multicast below READY quorum", flush=True)

            # PXE/DHCP are active; now configure actual receiver quorum and
            # await both RX pumps and registered READY heartbeats.
            _send_keys(server_sock, "n")
            _wait_tail(server_stats, "Required ready client count (1-128), then Enter:", timeout_s=15)
            _send_keys(server_sock, str(args.clients) + "\r")
            _wait_tail(server_stats, f"REQUIRED_READY={args.clients}", timeout_s=15)

            ready_marker = "Waiting for stream (Calibration Mode or Real Stream)..."
            _wait_tail(client1_stats, ready_marker, timeout_s=75)
            if args.clients == 2:
                _wait_tail(client2_stats, ready_marker, timeout_s=75)

            ready_count_marker = f"READY_ACTIVE={args.clients} REQUIRED={args.clients}"
            deadline = time.monotonic() + 30
            while time.monotonic() < deadline:
                _send_keys(server_sock, "r")
                try:
                    _wait_tail(server_stats, ready_count_marker, timeout_s=1.0)
                    break
                except TimeoutError:
                    continue
            else:
                raise TimeoutError(f"Server never registered {args.clients} READY clients")

            print("[qemu] DHCP active and all UEFI READY clients registered; sending", flush=True)
            _send_keys(server_sock, "s")
            _wait_tail(server_stats, "PROVISION_NAME_REGISTERED", timeout_s=20)
            _wait_tail(server_stats, "READY_QUORUM_OK=", timeout_s=15)

            # Do not terminate the virtual machines at EOF. The firmware
            # still has to commit its final disk buffer, verify the declared
            # expanded byte count, FlushBlocks, and publish receiver progress.
            # Even when earlier disk writes happen, require final FlushBlocks
            # and receiver-confirmed exact bytes before accepting success.
            expected_audit_size = source_img.stat().st_size
            full_hash_key_sent = False
            while time.time() - start_ts < args.timeout:
                if (client2_sock is not None and not full_hash_key_sent
                        and _tail_has(client2_stats, "BOOT_FORENSIC_FULL_DISK_PROMPT:")):
                    _send_keys(client2_sock, "h")  # Read-only full 24 MiB hashing
                    full_hash_key_sent = True
                c1_done = (_tail_has(client1_stats, "CLONING COMPLETE.")
                           and _tail_has(client1_stats, "PROVISION_JOB_STAGED name=LAB-01")) and _tail_has(client1_stats, "NETWORK_READBACK_MATCH_RECEIVED_BYTES")
                c2_done = True if args.clients == 1 else (
                    _tail_has(client2_stats, "CLONING COMPLETE.")
                    and _tail_has(client2_stats, "PROVISION_JOB_STAGED name=LAB-02")
                    and _tail_has(client2_stats, "BOOT_AUDIT_POST_RESTORE=")
                    and bool(_full_audit_digest(client2_stats.get("tail", b""), expected_audit_size))
                )
                if c1_done and c2_done:
                    server_log_text = server_log.read_text(encoding="utf-8", errors="ignore")
                    enrolled = list(dict.fromkeys(re.findall(
                        r"READY_REGISTERED (\d+\.\d+\.\d+\.\d+)", server_log_text
                    )))
                    flushed = [
                        ip for ip in enrolled[: args.clients]
                        if _fleet_station_progress(server_log_text, ip)["flushed"]
                    ]
                    if len(flushed) == args.clients:
                        break

                p_done = server_p.poll() is not None and client1_p.poll() is not None
                if args.clients == 2 and client2_p is not None:
                    p_done = p_done and client2_p.poll() is not None
                if p_done:
                    break
                time.sleep(0.25)
        except Exception as e:
            run_error = f"{type(e).__name__}: {e}"

    finally:
        stop_evt.set()
        if loss_bridge is not None:
            loss_bridge.close()
        if server_sock is not None:
            try:
                server_sock.close()
            except Exception:
                pass
        for sock in [client1_sock, client2_sock]:
            if sock is not None:
                try:
                    sock.close()
                except Exception:
                    pass

        procs: list[subprocess.Popen] = [server_p, client1_p]
        if client2_p is not None:
            procs.append(client2_p)

        for p in procs:
            if p.poll() is None:
                p.terminate()
        for p in procs:
            try:
                p.wait(timeout=5)
            except Exception:
                p.kill()

        files = [server_out_f, server_err_f, client1_out_f, client1_err_f, client2_out_f, client2_err_f]
        for f in files:
            try:
                f.close()
            except Exception:
                pass

    duration_s = max(0.001, time.time() - start_ts)

    server_scan = _scan_patterns(server_log)
    client1_scan = _scan_patterns(client1_log)
    client2_scan = _scan_patterns(client2_log) if args.clients == 2 else {"errors": [], "success": []}

    src_hash = _sha256(source_img)
    dst1_hash = _sha256(dest1_img)
    dst2_hash = _sha256(dest2_img) if args.clients == 2 else ""

    integrity_ok = (src_hash == dst1_hash) and (True if args.clients == 1 else src_hash == dst2_hash)
    forensic_full_digest = ""
    if args.clients == 2:
        forensic_logs = client2_log.read_text(encoding="utf-8", errors="ignore")
        forensic_full_digest = _full_audit_digest(client2_log.read_bytes(), source_img.stat().st_size)
    forensic_full_ok = (args.clients == 1 or forensic_full_digest == src_hash)
    # The 24MiB QEMU fixture is synthetic RAW, not a GPT disk.  Its
    # post-restore GPT failure is expected; the deep ESP walker must fail
    # closed instead of dereferencing stale firmware partition handles.
    with source_img.open("rb") as image_fp:
        image_fp.seek(512)
        raw_fixture_without_gpt = image_fp.read(8) != b"EFI PART"
    forensic_preflight_safe = (
        args.clients == 1
        or not raw_fixture_without_gpt
        or "BOOT_FORENSIC_DEEP_SKIPPED_INVALID_GPT" in forensic_logs
    )
    # A firmware-owned UDP4 receive token must be canceled before the
    # application frees its event notification context, otherwise OVMF can
    # fault later in the provisioning or read-only audit path.
    rx_teardown_ok = all(
        "RX_TEARDOWN_OK" in p.read_text(encoding="utf-8", errors="ignore")
        for p in ([client1_log] + ([client2_log] if args.clients == 2 else []))
    )

    # The native UEFI client must not accept an unqualified EOF.
    # This test uses a raw image; its expanded byte count is its file length.
    expected_stream_marker = f"STREAM_EXPECTED_BYTES={source_img.stat().st_size}"
    contract_clients = [client1_log] + ([client2_log] if args.clients == 2 else [])
    stream_length_announced = all(
        expected_stream_marker in path.read_text(encoding="utf-8", errors="ignore")
        for path in contract_clients
    )
    logs_ok = not server_scan["errors"] and not client1_scan["errors"] and (True if args.clients == 1 else not client2_scan["errors"])
    firmware_client1 = client1_log.read_text(encoding="utf-8", errors="ignore")
    async_state = (
        "ACTIVE" if "BLOCKIO2_MODE=ACTIVE" in firmware_client1 else
        "FALLBACK" if "BLOCKIO2_MODE=UNAVAILABLE fallback SYNC" in firmware_client1 else
        "SYNC" if "BLOCKIO2_MODE=SYNC" in firmware_client1 else "UNKNOWN"
    )
    async_ok = (
        not args.async_client1 or (
            "STORAGE_REQUEST=ASYNC_OPT_IN" in firmware_client1 and
            async_state in ("ACTIVE", "FALLBACK") and
            (async_state != "ACTIVE" or
             ("ASYNC_WRITE_SUBMITTED" in firmware_client1 and
              "ASYNC_WRITE_COMMITTED" in firmware_client1))
        )
    )
    zero_marker_ok = not (args.sparse_image or args.indexed_image) or (
        "SERVER_ZERO_RUN_V2" in server_log.read_text(encoding="utf-8", errors="ignore")
        and all("RECEIVER_ZERO_RUN_V2" in path.read_text(encoding="utf-8", errors="ignore")
                for path in [client1_log] + ([client2_log] if args.clients == 2 else []))
    )
    # The old 8MiB test could complete without a meaningful extended
    # stream of disk writes. Require observed in-stream writes strictly
    # before the end of a >=16MiB image on EACH UEFI receiver.
    image_mib = source_img.stat().st_size // (1024 * 1024)
    midstream_writes: dict[str, list[int]] = {}
    for path in contract_clients:
        text = path.read_text(encoding="utf-8", errors="ignore")
        midstream_writes[path.stem] = [
            int(x) for x in re.findall(r"Written\s+(\d+)\s+MiB", text)
            if 0 < int(x) < image_mib
        ]
    midstream_disk_writes_ok = (
        image_mib < 16 or
        all(samples for samples in midstream_writes.values())
    )

    # Verify native UEFI visual evidence from the actual server serial log,
    # not from a synthetic HTML mock or the server's own TX byte counter.
    server_text = server_log.read_text(encoding="utf-8", errors="ignore")
    # The SHA-256 implementation running in actual UEFI firmware must agree
    # with independent Python hashlib on the RAW source image. This is source
    # preflight evidence, NOT a client-side disk verification or authentication.
    firmware_digests = re.findall(
        r"IMAGE_EXPANDED_SHA256=([0-9a-fA-F]{64})", server_text
    )
    firmware_source_digest_ok = (
        len(firmware_digests) == 1
        and firmware_digests[0].lower() == src_hash.lower()
    )
    ready_ips = list(dict.fromkeys(re.findall(
        r"READY_REGISTERED (\d+\.\d+\.\d+\.\d+)", server_text
    )))
    fleet_ui: dict[str, object] = {"clients": {}, "has_progress": False}
    for ip in ready_ips[: args.clients]:
        fleet_ui["clients"][ip] = _fleet_station_progress(server_text, ip)
    fleet_ui["has_progress"] = (
        "FLEET WRITE PROGRESS:" in server_text
        and len(fleet_ui["clients"]) == args.clients
        and all(station["samples"] > 0 and station["max_percent"] > 0
                and station["monotonic"] and len(station["registered_name"]) == 1
                for station in fleet_ui["clients"].values())
    )
    fleet_ui["has_flushed_receipts"] = (
        len(fleet_ui["clients"]) == args.clients
        and all(station["flushed"] for station in fleet_ui["clients"].values())
    )
    fault_evidence = loss_bridge.evidence() if loss_bridge is not None else {}
    fault_ok = True
    if args.isolated_repair_fault:
        fault_ok = (
            fault_evidence["distinct_multicast_lost"] == fault_evidence["expected_burst"]
            and fault_evidence["isolated_unicast"] is not None
            and not fault_evidence["error"]
            and all("CLONING COMPLETE." in path.read_text(encoding="utf-8", errors="ignore")
                    for path in contract_clients)
            and "NETWORK_READBACK_MATCH_RECEIVED_BYTES" in firmware_client1
            and "PROVISION_JOB_STAGED name=LAB-01" in firmware_client1
            and "PROVISION_JOB_STAGED name=LAB-02" in forensic_logs
        )
        print("ISOLATED_REPAIR_QEMU_FAULT", fault_evidence, "pass", fault_ok, flush=True)
    elif loss_bridge is not None:
        fault_ok = (
            fault_evidence["dropped"] >= 256 and fault_evidence["head_markers"] > 0
            and fault_evidence["eof_dropped"] == 2 and not fault_evidence["error"]
            and "REPLAY_WINDOW_HOLD" in server_text
            and "REPLAY_ACTIVE_RECOVERY" in server_text)
        print("SILENT_SUFFIX_QEMU_FAULT", fault_evidence, "pass", fault_ok, flush=True)
    success = (
        fault_ok and (run_error is None) and integrity_ok and forensic_full_ok
        and forensic_preflight_safe and rx_teardown_ok and logs_ok
        and stream_length_announced and firmware_source_digest_ok and zero_marker_ok
        and (not args.indexed_image or "INDEXED_IMAGE_OPEN" in server_text)
        and midstream_disk_writes_ok and async_ok
        and fleet_ui["has_progress"]
        and fleet_ui["has_flushed_receipts"]
    )

    report = {
        "success": success,
        "fault_injection": fault_evidence,
        "fault_recovery_ok": fault_ok,
        "error": run_error or "",
        "duration_s": duration_s,
        "qemu": {
            "server_cmd": [str(x) for x in server_cmd],
            "client_cmd": [str(x) for x in client_cmd],
            "client2_cmd": [str(x) for x in client2_cmd] if client2_cmd is not None else [],
            "mcast": args.mcast,
            "link_port": args.link_port,
        },
        "logs": {
            "server": str(server_log),
            "client1": str(client1_log),
            "client2": str(client2_log) if args.clients == 2 else "",
            "server_patterns": server_scan,
            "client1_patterns": client1_scan,
            "client2_patterns": client2_scan,
            "server_qemu_stdout": str(server_qemu_stdout),
            "server_qemu_stderr": str(server_qemu_stderr),
            "client1_qemu_stdout": str(client1_qemu_stdout),
            "client1_qemu_stderr": str(client1_qemu_stderr),
            "client2_qemu_stdout": str(client2_qemu_stdout) if args.clients == 2 else "",
            "client2_qemu_stderr": str(client2_qemu_stderr) if args.clients == 2 else "",
        },
        "fleet_ui": fleet_ui,
        "async_disk": {"requested": args.async_client1, "state": async_state,
                       "observed_submission_completion": async_ok},
        "midstream_disk_writes": {
            "observed_on_all_receivers": midstream_disk_writes_ok,
            "samples_mib": midstream_writes,
        },
        "stream_length_contract": {
            "expected_expanded_bytes": source_img.stat().st_size,
            "announced_to_all_clients": stream_length_announced,
        },
        "integrity": {
            "source_sha256": src_hash,
            "firmware_expanded_source_sha256": firmware_digests[0] if firmware_digests else "",
            "firmware_digest_matches_source": firmware_source_digest_ok,
            "client1_dest_sha256": dst1_hash,
            "client2_dest_sha256": dst2_hash,
            "match_all": integrity_ok,
            "client2_full_disk_audit_sha256": forensic_full_digest,
            "read_only_full_disk_sha_matches_source": forensic_full_ok,
            "read_only_non_gpt_preflight_failed_closed": forensic_preflight_safe,
            "all_receivers_udp_rx_quiesced": rx_teardown_ok,
        },
        "counters": {
            "server": {k: v for k, v in server_stats.items() if k != "tail"},
            "client1": {k: v for k, v in client1_stats.items() if k != "tail"},
            "client2": {k: v for k, v in client2_stats.items() if k != "tail"},
        },
        "notes": [
            "If error mentions UDP4/UEFI Network Stack: open OVMF settings and enable 'UEFI Network Stack', then re-run (VARS files are now preserved by setup_env.py).",
        ],
    }

    report_path.write_text(json.dumps(report, indent=2), encoding="utf-8")

    print(f"\nReport written: {report_path}")
    print(f"Server log: {server_log}")
    print(f"Client1 log: {client1_log}")
    if args.clients == 2:
        print(f"Client2 log: {client2_log}")
    print(f"Integrity match all: {integrity_ok}")
    print("QEMU_GATE_EVIDENCE", json.dumps({
        "logs_ok": logs_ok, "server_patterns": server_scan,
        "client1_patterns": client1_scan, "client2_patterns": client2_scan,
        "firmware_source_digest_ok": firmware_source_digest_ok,
        "forensic_full_ok": forensic_full_ok, "rx_teardown_ok": rx_teardown_ok,
        "stream_length_announced": stream_length_announced,
        "zero_marker_ok": zero_marker_ok, "midstream_disk_writes_ok": midstream_disk_writes_ok,
        "async_ok": async_ok, "fault_ok": fault_ok, "run_error": run_error,
    }), flush=True)
    if not success:
        for path in [server_log] + contract_clients:
            lines = path.read_text(encoding="utf-8", errors="ignore").splitlines()
            diagnostic = [line for line in lines if re.search(
                r"REPLAY_|TX_(?:PIPE|RETRY|FORWARD|SUBMIT)|NET_REPAIR_5S|BATCH_REPAIR_5S|NET_PERF_5S|CLIENT_PRESSURE_5S|CLIENT_REPAIR_TIMING_5S|STREAM_RECOVERY|STREAM_ABORT|DISK_FLUSHED|CLONING COMPLETE|\bERROR\b|\bFAIL\b", line, re.I)]
            print("QEMU_FAILURE_TAIL", path, flush=True)
            for line in diagnostic[-35:]:
                print(line, flush=True)
    print(f"UEFI per-client fleet progress: {fleet_ui}")

    return 0 if success else 1


if __name__ == "__main__":
    raise SystemExit(main())
