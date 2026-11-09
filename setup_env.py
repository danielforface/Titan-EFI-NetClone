#!/usr/bin/env python3
"""setup_env.py

Creates a reproducible local "virtual lab" for NetClone using QEMU + OVMF.

What it does:
- Locates QEMU, OVMF firmware files, and optionally a UEFI Shell binary.
- Creates a directory-based FAT drive (QEMU `fat:rw:`) for each VM containing:
  - `EFI/BOOT/BOOTX64.EFI` (UEFI Shell, if found)
  - `startup.nsh` (auto-launches NetCloneApp.efi)
  - `NetCloneApp.efi` (copied from workspace build output)
  - `source.img` (server only: the image that will be multicast)
- Creates `disks/source.img` (100MB patterned data) and `disks/dest.img` (100MB zeroed)
- Copies OVMF_VARS into per-VM VARS files.

This script does NOT require admin rights.

Note: For a truly hands-free run, the firmware must expose the console on serial.
Most OVMF builds do when running with `-display none` and a serial device.
"""

from __future__ import annotations

import argparse
import hashlib
import os
import shutil
import sys
from dataclasses import dataclass
from pathlib import Path


LAB_DIR = Path("virtual_lab")
VMFS_SERVER = LAB_DIR / "vmfs" / "server"
VMFS_CLIENT = LAB_DIR / "vmfs" / "client"
VMFS_CLIENT2 = LAB_DIR / "vmfs" / "client2"
DISKS_DIR = LAB_DIR / "disks"
OVMF_DIR = LAB_DIR / "ovmf"
LOGS_DIR = LAB_DIR / "logs"

DEFAULT_SOURCE_MB = 100
DEFAULT_DEST_MB = 100
DEFAULT_SEED = 0x4E6574436C6F6E65  # "NetClone" as a number


@dataclass(frozen=True)
class OvmfPaths:
    code: Path | None
    vars: Path | None
    single: Path | None


def _which(exe: str) -> str | None:
    return shutil.which(exe)


def _default_qemu_exe_path() -> Path | None:
    if not _is_windows():
        return None
    p = Path(os.environ.get("ProgramFiles", r"C:\Program Files")) / "qemu" / "qemu-system-x86_64.exe"
    return p if p.is_file() else None


def _is_windows() -> bool:
    return os.name == "nt"


def _common_ovmf_candidates() -> list[OvmfPaths]:
    cands: list[OvmfPaths] = []

    # Prefer a locally built OVMF from an EDK2 tree if present. This is often
    # required for a full UEFI Network Stack (UDP4 service binding).
    if _is_windows():
        for fv in [
            Path(r"C:\edk2\Build\OvmfX64\RELEASE_VS2019\FV"),
            Path(r"C:\edk2\Build\OvmfX64\DEBUG_VS2019\FV"),
        ]:
            cands.append(OvmfPaths(code=fv / "OVMF_CODE.fd", vars=fv / "OVMF_VARS.fd", single=None))

    # User override via env.
    env_code = os.environ.get("OVMF_CODE")
    env_vars = os.environ.get("OVMF_VARS")
    env_single = os.environ.get("OVMF_FD")
    if env_single:
        cands.append(OvmfPaths(code=None, vars=None, single=Path(env_single)))
    if env_code and env_vars:
        cands.append(OvmfPaths(code=Path(env_code), vars=Path(env_vars), single=None))

    # Linux distro locations.
    cands += [
        OvmfPaths(code=Path("/usr/share/OVMF/OVMF_CODE.fd"), vars=Path("/usr/share/OVMF/OVMF_VARS.fd"), single=None),
        OvmfPaths(code=Path("/usr/share/edk2/ovmf/OVMF_CODE.fd"), vars=Path("/usr/share/edk2/ovmf/OVMF_VARS.fd"), single=None),
        OvmfPaths(code=None, vars=None, single=Path("/usr/share/qemu/OVMF.fd")),
    ]

    # Windows QEMU installs often ship OVMF.
    if _is_windows():
        pf = os.environ.get("ProgramFiles", r"C:\Program Files")
        pf86 = os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")
        base_dirs = [
            Path(pf) / "qemu" / "share" / "qemu",
            Path(pf86) / "qemu" / "share" / "qemu",
            Path(pf) / "qemu" / "share",
            Path(pf86) / "qemu" / "share",
        ]
        for base in base_dirs:
            cands.append(OvmfPaths(code=base / "OVMF_CODE.fd", vars=base / "OVMF_VARS.fd", single=None))
            cands.append(OvmfPaths(code=None, vars=None, single=base / "OVMF.fd"))

            # Winget QEMU package (weilnetz) uses edk2-* naming.
            # QEMU's own firmware descriptor maps x86_64 CODE with i386 VARS template.
            cands.append(OvmfPaths(code=base / "edk2-x86_64-code.fd", vars=base / "edk2-i386-vars.fd", single=None))
            cands.append(OvmfPaths(code=base / "edk2-x86_64-secure-code.fd", vars=base / "edk2-i386-vars.fd", single=None))

    return cands


def find_ovmf() -> OvmfPaths | None:
    for cand in _common_ovmf_candidates():
        if cand.single and cand.single.is_file():
            return cand
        if cand.code and cand.vars and cand.code.is_file() and cand.vars.is_file():
            return cand
    return None


def find_shell_efi(edk2_dir: Path | None) -> Path | None:
    # Best: ShellBinPkg ships a prebuilt shell in many EDK2 trees.
    if edk2_dir:
        p = edk2_dir / "ShellBinPkg" / "UefiShell" / "X64" / "Shell.efi"
        if p.is_file():
            return p

    # Common Linux locations.
    for p in [
        Path("/usr/share/edk2-shell/x64/Shell.efi"),
        Path("/usr/share/edk2-shell/Shell.efi"),
        Path("/usr/share/edk2/ovmf/Shell.efi"),
    ]:
        if p.is_file():
            return p

    return None


def locate_netclone_efi(explicit: Path | None) -> Path:
    if explicit:
        if not explicit.is_file():
            raise FileNotFoundError(f"NetCloneApp.efi not found: {explicit}")
        return explicit

    # Default in this repo after running build.cmd
    repo_out = Path("NetCloneApp.efi")
    if repo_out.is_file():
        return repo_out

    raise FileNotFoundError(
        "NetCloneApp.efi not found. Build first (run build.cmd) or pass --netclone-efi."
    )


def _write_text(p: Path, text: str) -> None:
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text(text, encoding="utf-8", newline="\n")


def _copy_file(src: Path, dst: Path) -> None:
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copy2(src, dst)


def _make_pattern_chunk(seed: int, counter: int, size: int) -> bytes:
    # Deterministic pseudo-random chunk using SHA-256.
    h = hashlib.sha256()
    h.update(seed.to_bytes(8, "little", signed=False))
    h.update(counter.to_bytes(8, "little", signed=False))
    digest = h.digest()
    out = bytearray()
    while len(out) < size:
        out.extend(digest)
        h = hashlib.sha256(digest)
        digest = h.digest()
    return bytes(out[:size])


def create_source_image(path: Path, size_mb: int, seed: int) -> None:
    total = size_mb * 1024 * 1024
    chunk = 1024 * 1024
    path.parent.mkdir(parents=True, exist_ok=True)

    if path.is_file() and path.stat().st_size == total:
        return

    with path.open("wb") as f:
        written = 0
        counter = 0
        while written < total:
            n = min(chunk, total - written)
            f.write(_make_pattern_chunk(seed, counter, n))
            written += n
            counter += 1


def create_blank_image(path: Path, size_mb: int) -> None:
    total = size_mb * 1024 * 1024
    path.parent.mkdir(parents=True, exist_ok=True)

    if path.is_file() and path.stat().st_size == total:
        return

    # Sparse-friendly creation.
    with path.open("wb") as f:
        if total == 0:
            return
        f.seek(total - 1)
        f.write(b"\x00")


def prepare_vmfs(vmfs_dir: Path, shell_efi: Path | None, netclone_efi: Path, startup_nsh: str) -> None:
    vmfs_dir.mkdir(parents=True, exist_ok=True)

    # Copy app.
    _copy_file(netclone_efi, vmfs_dir / "NetCloneApp.efi")

    # Ensure the VM has something to boot.
    # - Preferred: UEFI Shell as BOOTX64.EFI, then startup.nsh launches NetClone.
    # - Fallback: boot NetClone directly as BOOTX64.EFI.
    if shell_efi:
        _copy_file(shell_efi, vmfs_dir / "EFI" / "BOOT" / "BOOTX64.EFI")
    else:
        _copy_file(netclone_efi, vmfs_dir / "EFI" / "BOOT" / "BOOTX64.EFI")

    _write_text(vmfs_dir / "startup.nsh", startup_nsh)


def main() -> int:
    ap = argparse.ArgumentParser(description="Prepare NetClone QEMU/OVMF virtual test lab")
    ap.add_argument("--edk2", default=os.environ.get("EDK2_DIR", ""), help="Optional path to EDK2 tree (used to locate Shell.efi)")
    ap.add_argument("--netclone-efi", default="", help="Path to NetCloneApp.efi (default: ./NetCloneApp.efi)")
    ap.add_argument("--source-mb", type=int, default=DEFAULT_SOURCE_MB)
    ap.add_argument("--dest-mb", type=int, default=DEFAULT_DEST_MB)
    ap.add_argument("--seed", type=lambda x: int(x, 0), default=DEFAULT_SEED)

    args = ap.parse_args()

    if _which("qemu-system-x86_64") is None and _default_qemu_exe_path() is None:
        print("ERROR: qemu-system-x86_64 not found on PATH.")
        if _is_windows():
            print("Install QEMU (Windows) with one of:")
            print("  winget install -e --id QEMU.QEMU")
            print("  choco install qemu")
            print("Then restart your terminal so PATH updates.")
        else:
            print("Install QEMU (Linux) e.g.: sudo apt install qemu-system-x86")
        return 2

    edk2_dir = Path(args.edk2).resolve() if args.edk2 else None
    netclone_efi = locate_netclone_efi(Path(args.netclone_efi).resolve() if args.netclone_efi else None)

    ovmf = find_ovmf()
    if ovmf is None:
        print("ERROR: Could not find OVMF firmware.")
        print("Set env vars OVMF_CODE + OVMF_VARS (preferred) or OVMF_FD (single-file),")
        print("or install OVMF (Linux: apt install ovmf; Windows: install a QEMU package that includes OVMF).")
        if _is_windows():
            print("After installing QEMU, common OVMF paths are under:")
            print(r"  C:\Program Files\qemu\share\qemu\OVMF_CODE.fd")
            print(r"  C:\Program Files\qemu\share\qemu\OVMF_VARS.fd")
        return 2

    shell_efi = find_shell_efi(edk2_dir)
    if shell_efi is None:
        print("WARNING: UEFI Shell (Shell.efi) not found.")
        print("- If your OVMF build includes a built-in shell, this is OK.")
        print("- Otherwise install/provide Shell.efi (EDK2 ShellBinPkg) and re-run setup_env.py with --edk2.")

    LAB_DIR.mkdir(parents=True, exist_ok=True)
    DISKS_DIR.mkdir(parents=True, exist_ok=True)
    LOGS_DIR.mkdir(parents=True, exist_ok=True)
    OVMF_DIR.mkdir(parents=True, exist_ok=True)

    # Create disk images.
    create_source_image(DISKS_DIR / "source.img", args.source_mb, args.seed)
    create_blank_image(DISKS_DIR / "dest.img", args.dest_mb)
    create_blank_image(DISKS_DIR / "dest2.img", args.dest_mb)

    # Put the source image on server VMFS (so server mode can pick it from filesystem).
    _copy_file(DISKS_DIR / "source.img", VMFS_SERVER / "source.img")

    # Create per-VM OVMF_VARS copies when using split firmware.
    if ovmf.code and ovmf.vars:
        server_vars = OVMF_DIR / "OVMF_SERVER_VARS.fd"
        client_vars = OVMF_DIR / "OVMF_CLIENT_VARS.fd"
        client2_vars = OVMF_DIR / "OVMF_CLIENT2_VARS.fd"
        # Do not overwrite existing VARS: users may have enabled UEFI Network Stack
        # or other firmware settings that must persist across runs.
        if not server_vars.is_file():
            shutil.copy2(ovmf.vars, server_vars)
        if not client_vars.is_file():
            shutil.copy2(ovmf.vars, client_vars)
        if not client2_vars.is_file():
            shutil.copy2(ovmf.vars, client2_vars)

    # startup.nsh files: just launch the app from fs0 (the FAT drive).
    # Menu automation is done by test_runner.py over the serial channel.
    startup = "\n".join(
        [
            "echo -off",
            "map -r",
            "fs0:",
            "NetCloneApp.efi",
        ]
    ) + "\n"

    prepare_vmfs(VMFS_SERVER, shell_efi, netclone_efi, startup)
    prepare_vmfs(VMFS_CLIENT, shell_efi, netclone_efi, startup)
    prepare_vmfs(VMFS_CLIENT2, shell_efi, netclone_efi, startup)

    # Print resolved firmware paths for test_runner.
    print("Virtual lab prepared:")
    print(f"  lab_dir:      {LAB_DIR.resolve()}")
    print(f"  netclone_efi:  {netclone_efi}")
    if ovmf.single:
        print(f"  ovmf_fd:      {ovmf.single}")
    else:
        print(f"  ovmf_code:    {ovmf.code}")
        print(f"  ovmf_vars:    {ovmf.vars}")
        print(
            f"  vm_vars:      {OVMF_DIR / 'OVMF_SERVER_VARS.fd'} , {OVMF_DIR / 'OVMF_CLIENT_VARS.fd'} , {OVMF_DIR / 'OVMF_CLIENT2_VARS.fd'}"
        )
    if shell_efi:
        print(f"  shell_efi:    {shell_efi}")
    else:
        print("  shell_efi:    (not found)")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
