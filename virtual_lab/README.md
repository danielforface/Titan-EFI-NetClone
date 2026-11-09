# NetClone Virtual Lab (QEMU + OVMF)

This folder is generated/used by the automation scripts:
- `setup_env.py`
- `test_runner.py`

## Prerequisites

- QEMU (`qemu-system-x86_64`) installed and in `PATH`.
- OVMF firmware installed.
  - Preferred: split firmware (`OVMF_CODE.fd` + `OVMF_VARS.fd`).
  - Acceptable: single firmware file (`OVMF.fd`).
- (Recommended) EDK2 tree available so `setup_env.py` can locate `Shell.efi`:
  - `ShellBinPkg/UefiShell/X64/Shell.efi`

## Quick start

1) Build the EFI

- Windows: run `build.cmd` once (or let the runner build it).

2) Prepare the lab

- Windows example:
  - `py -3 setup_env.py --edk2 C:\edk2`

3) Run automated test

- `py -3 test_runner.py`

Outputs:
- `virtual_lab/logs/server_log.txt`
- `virtual_lab/logs/client_log.txt`
- `virtual_lab/report.json`

## QEMU networking (multicast socket bridge)

The scripts create a simple shared Ethernet segment (L2) between the two VMs.

- Linux/macOS: `-netdev socket,id=net0,mcast=239.0.0.1:1234`
- Windows (workaround for multicast bind failures):
  - server: `-netdev socket,id=net0,listen=127.0.0.1:1234`
  - client: `-netdev socket,id=net0,connect=127.0.0.1:1234`

Inside the guest, UDP multicast still works normally.

## Feeding logs back to the AI

Send these three files:
- `virtual_lab/logs/server_log.txt`
- `virtual_lab/logs/client_log.txt`
- `virtual_lab/report.json`

If a run fails before NetClone starts, also include the printed QEMU command lines from the console.
