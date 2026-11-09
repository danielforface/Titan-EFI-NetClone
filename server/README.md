# NetClone server helpers

This folder contains a minimal image **multicast sender** that matches the on-wire format expected by `NetCloneApp.efi` (network mode).

It also includes a **minimal PXE server** (DHCP + TFTP) so a single “main machine” can boot other machines on the same switch **without an external DHCP/TFTP server**.

## What this does / does not do

- **Does:** multicast-send a `.img` file to clients running `NetCloneApp.efi` in **mode 3** (network restore).
- **Does:** run a minimal **DHCP + TFTP** PXE environment (UEFI x64) from the same machine.
- **Does not:** replace a full enterprise PXE stack (no menus, no HTTP boot, no proxy-DHCP integration).

## Multicast image send (Windows)

From repo root:

```powershell
./server/start_multicast_send.ps1 -Image C:\path\to\disk.img
```

## PXE boot server (Windows)

This starts a minimal DHCP server (UDP/67) and TFTP server (UDP/69) and serves `BOOTX64.EFI`.

Requirements:

- Run PowerShell **as Administrator** (binding to ports 67 and 69).
- The “server NIC” should be connected to the same switch/VLAN as the clients.
- Set the server NIC IPv4 to match `-IfaceIp` (static recommended).

From repo root:

```powershell
./server/start_pxe_server.ps1 -IfaceIp 192.168.10.1 -Netmask 255.255.255.0 -Router 192.168.10.1 -PoolStart 192.168.10.100 -PoolEnd 192.168.10.200
```

Optional: start PXE boot and multicast streaming in one command:

```powershell
./server/start_pxe_server.ps1 -IfaceIp 192.168.10.1 -Netmask 255.255.255.0 -Router 192.168.10.1 -PoolStart 192.168.10.100 -PoolEnd 192.168.10.200 -Image D:\images\disk.img
```

What it does:

- Copies `NetCloneApp.efi` into `server/tftp-root/EFI/BOOT/BOOTX64.EFI`
- Starts the Python PXE server: `server/pxe_netclone_server.py`

Client flow:

1) Set the client to boot from PXE (UEFI network boot)
2) It will download and start `BOOTX64.EFI` (NetClone)
3) In NetClone, pick `[3] Restore disk from network stream (multicast)`
4) On the server machine, run multicast send (or use NetClone mode `[4]` if you booted it locally)

Options:

- `-Group` default `239.0.0.1`
- `-Port` default `9000` (must match the EFI app)
- `-Iface` optional outgoing interface IPv4 (e.g. `192.168.1.10`)

## Notes

- The EFI receiver currently expects packets with max size 2048 bytes.
- Default payload chunk is 1536 bytes.
- The sender supports both raw sector images and NetClone sparse images (sparse images are expanded to a raw sector stream while sending).
