---

# TODO.md: NetClone (UEFI imaging + network restore)

**Project Goal:** Develop a standalone UEFI application (`.efi`) that supports three main features:

1. **Create image**: copy a whole physical disk to an image file (offline).
2. **Restore image**: write an image file back to a disk sector-by-sector (offline).
3. **Network restore**: boot via USB/PXE, receive a UDP multicast stream, and write sector-by-sector to disk.

4. **Server mode (EFI-only)**: boot the “main machine” into NetClone and run PXE services (DHCP+TFTP) and the multicast image sender from inside the same UEFI program (option `[4]`).

Server-side PXE services are implemented inside the EFI app (option `[4]`) so no Windows/Linux server is required. (The `server/` folder still contains optional OS helpers, but they are not required for the EFI-only flow.)
**Target Architecture:** x64 UEFI (EDK II Framework).
**Compatibility:** Must support major OEMs (ASUS, Dell, HP, Lenovo) by using standard UEFI protocols only.

---

## Phase 1: Project Setup & Environment (EDK II)

* [ ] **Initialize EDK II Package:**
* Create a new package directory (e.g., `NetClonePkg`).
* Create `NetClonePkg.dec` (Declaration) and `NetClonePkg.dsc` (Description) files.


* [ ] **Define INF File (`NetCloneApp.inf`):**
* Set `ENTRY_POINT = UefiMain`.
* Dependencies: `UefiLib`, `UefiBootServicesTableLib`, `UefiRuntimeServicesTableLib`, `NetLib`.
* Protocols needed: `gEfiBlockIoProtocolGuid`, `gEfiDiskIoProtocolGuid`, `gEfiSimpleNetworkProtocolGuid`, `gEfiUdp4ProtocolGuid`, `gEfiGraphicsOutputProtocolGuid`.



## Phase 2: Hardware Abstraction & Disk Detection (Universal Support)

*Objective: Reliably identify the correct target disk on any motherboard without hardcoding controller paths.*

* [ ] **Enumerate All Block IO Devices:**
* Use `gBS->LocateHandleBuffer` to get all handles supporting `EFI_BLOCK_IO_PROTOCOL`.


* [ ] **Filter Logic (Crucial for Safety):**
* Iterate through handles.
* **Discard** if `BlockIo->Media->RemovableMedia` is TRUE (Skip USBs).
* **Discard** if `BlockIo->Media->LogicalPartition` is TRUE (We want the raw physical disk).
* **Select** the disk with the largest `BlockIo->Media->LastBlock` (Assume largest drive is the target).


* [ ] **Device Path Resolution:**
* Use `DevicePathToText` to print the selected disk path to the console (for user verification).
* **Action:** Store the `EFI_BLOCK_IO_PROTOCOL` pointer of the target disk for writing.



## Phase 3: Network Stack Initialization (UDP Multicast)

*Objective: Setup the network card without relying on the OS stack.*

* [ ] **Initialize Network Drivers:**
* **Important:** Call `gBS->ConnectController` on the Network Interface Controller (NIC) handle to ensure the SNP (Simple Network Protocol) and MNP (Managed Network Protocol) drivers are loaded.


* [ ] **Create UDP4 Child Handle:**
* Use `gEfiServiceBindingProtocolGuid` to create a child of the UDP4 Service.


* [ ] **Configure UDP4 Instance:**
* Struct: `EFI_UDP4_CONFIG_DATA`.
* `AcceptBroadcast`: FALSE.
* `AcceptPromiscuous`: FALSE.
* `IPv4 Address`: If `EFI_NO_MAPPING` occurs, the app attempts DHCP4 to acquire a station IPv4 address before retrying UDP4.
* **Multicast Join:** Add the Multicast Group IP (e.g., `239.0.0.1`) to the group table.


* [ ] **Define Packet Structure:**
* Create a struct `STREAM_PACKET` containing:
* `UINT64 SequenceNumber`: To detect dropped packets.
* `UINT32 DataSize`: Size of payload.
* `UINT8 Data[1400]`: The raw payload (fit within MTU 1500).



## Server Mode (EFI-only) Design Notes (Option `[4]`)

UEFI is effectively single-threaded (no OS, no background worker threads). The server therefore runs all networking in one **central polling loop** (“super loop”) that:

1. Polls UDP sockets and processes any completed receives (DHCP/TFTP).
2. Optionally transmits multicast image data when the operator presses `S`.
3. Yields CPU with a small `gBS->Stall(...)` each iteration.

### Static network configuration

The server uses a fixed address on an isolated switch/VLAN (no prompts):

- Server IP: `192.168.10.1/24`
- DHCP pool: `192.168.10.100-200`

The implementation uses `EFI_UDP4_CONFIG_DATA` with:

- `UseDefaultAddress = FALSE`
- `StationAddress = 192.168.10.1`
- `SubnetMask = 255.255.255.0`

### UDP sockets

Open three UDP4 instances (or equivalent RX sockets):

- **DHCP server**: UDP port `67` (broadcast receive enabled)
- **TFTP server**: UDP port `69`
- **Multicast sender**: separate UDP4 instance used to send the image stream (group `239.0.0.1`, port `9000`)

### DHCP server behavior (UDP/67)

- Parse incoming BOOTP/DHCP packets (RFC2131-style header + options).
- Detect message type (Option 53):
	- **DISCOVER** → reply with **OFFER**
	- **REQUEST** → reply with **ACK**
- Supply:
	- Option 54 (Server Identifier) = `192.168.10.1`
	- Option 66 (TFTP Server Name) and Option 67 (Bootfile) = `EFI\BOOT\BOOTX64.EFI`
	- Subnet/router/DNS as needed for the isolated network

### “Self-replicating” TFTP (UDP/69)

- Serve `EFI\BOOT\BOOTX64.EFI` as the currently running NetClone image.
- Practical implementation note: the code reads bytes from `EFI_LOADED_IMAGE_PROTOCOL` (`ImageBase`/`ImageSize`) so it always serves the exact running binary, without requiring filesystem access.
- TFTP data is sent in blocks; client ACKs are required to advance.

### Multicast sender

- Triggered manually in server mode via `S`.
- Reads disk or image file, packetizes, and transmits to multicast group `239.0.0.1:9000`.
- Clients run option `[3]` to join multicast and write to disk.

### Polling loop guidance (UEFI)

- Avoid blocking waits inside the loop; use event completion flags + `Udp4->Poll()`.
- Use `gBS->Stall(...)` to keep the firmware responsive.
- Use `AllocatePool`/`FreePool` and keep buffers aligned for Block I/O.





## Phase 4: The Double-Buffering Logic (Performance Core)

*Objective: Prevent network stalling while writing to disk.*

* [ ] **Memory Allocation:**
* Allocate two large buffers (e.g., 16MB each) in RAM: `BufferA` and `BufferB`.
* Identify them as `NetworkBuffer` and `DiskBuffer`.


* [ ] **State Machine Implementation:**
* **State 1 (Receiving):** `Udp4->Receive` fills `NetworkBuffer`.
* **State 2 (Switch):** When `NetworkBuffer` is full -> Swap pointers (`NetworkBuffer` becomes `DiskBuffer` and vice versa).
* **State 3 (Writing):** Call `BlockIo->WriteBlocks` using `DiskBuffer` data to the physical disk.
* **Concurrency Note:** Since UEFI is single-threaded, use `gBS->CheckEvent` inside the network loop to trigger disk writes in chunks, or use `BlockIo2` (Async) if available. *Fallback for simplicity: Synchronous Blocking (Receive Chunk -> Write Chunk).*



## Phase 5: User Interface (GOP - Graphics Output Protocol)

*Objective: Simple, non-blocking visual feedback.*

* [ ] **Initialize GOP:**
* Locate `gEfiGraphicsOutputProtocolGuid`.
* Set resolution (try to find native, or fallback to 800x600).


* [ ] **Draw Static UI:**
* Draw a frame/border.
* Text: "NetClone Client v1.0", "Target: [Disk Model]", "Status: Waiting for Stream...".


* [ ] **Implement Progress Bar:**
* Function `UpdateProgressBar(UINT64 BytesWritten, UINT64 TotalSize)`.
* Draw a filled rectangle changing color (e.g., Blue) based on percentage.
* **Optimization:** Only redraw if percentage changes to avoid flickering.



## Phase 6: Safety & Error Handling

* [ ] **Packet Loss Handling:**
* If `CurrentSequence != LastSequence + 1`: Display "PACKET LOSS DETECTED" (In a real scenario, request retransmit or fail. For MVP: Log error and continue, but mark image as potentially corrupt).


* [ ] **End of Stream:**
* Define a "Magic Packet" or a specific size limit that tells the client to stop listening and flush buffers.


* [ ] **Verify Write:**
* Flush disk cache (if supported) at the end.
* Print "CLONING COMPLETE. REBOOTING IN 5 SECONDS."



## Phase 7: Build & Deployment Instructions

* [ ] **Build Command (Windows + VS toolchain):**
	* From the EDK II root (e.g. `C:\edk2`):
		* `call edksetup.bat`
		* `py -3 BaseTools\Source\Python\build\build.py -p NetClonePkg\NetClonePkg.dsc -a X64 -t VS2019`
	* Output: `Build\NetClonePkg\DEBUG_VS2019\X64\NetCloneApp.efi`
* [ ] **PXE Setup:** Rename `NetCloneApp.efi` to `bootx64.efi` and place in TFTP root.

---

# Current behavior (UEFI app)

On boot, the app shows:

- `[1] Create image file from disk (offline)`
	- Select the target disk.
	- Select the destination FAT volume.
	- Writes the image to `\\netclone.img` on that volume.
	- Image format: **sparse** (stores non-zero ranges + compact zero-runs).
	- Prompts for imaging mode:
		- **Exact sector-by-sector** (default): does not interpret filesystems.
		- **NTFS $Bitmap shrink**: treats free clusters as zero (Windows-focused, not bit-identical for free space).
	- If the destination filesystem is **FAT32**, large images are automatically split into parts:
		- `\\netclone.img` (part 0)
		- `\\netclone.img.p001`, `\\netclone.img.p002`, ...

- `[2] Restore disk from image file (offline)`
	- Select the target disk.
	- Select the FAT volume.
	- Pick a `.img` file from the volume root.
	- Writes sector-by-sector to the disk.
	- Auto-detects sparse vs raw images.
	- Automatically reads multipart images (`.p001`, `.p002`, ...) if present.

- `[3] Restore disk from network stream (multicast)`
	- Select the target disk.
	- Brings up NIC, attempts DHCP4 if needed.
	- Joins multicast group `239.0.0.1` and listens on UDP port `9000`.
	- Writes sector-by-sector as packets arrive.

- `[4] Server mode: PXE (DHCP+TFTP) + multicast image send`
	- Select a filesystem volume.
	- Pick a `.img` file from the volume root.
	- Network settings are automatic (no prompts): server uses `192.168.10.1/24`, pool `192.168.10.100-200`.
	- Runs a minimal PXE environment:
		- DHCPv4 server (UDP/67) offers addresses from the pool.
		- TFTP server (UDP/69) serves `EFI\BOOT\BOOTX64.EFI` as the *currently running NetClone EFI image*.
	- Once clients have PXE-booted into NetClone and selected mode `[3]`, press `S` on the server machine to multicast-send the chosen image.
	- Press `Q` to stop server mode.

## FAT32 note (4GiB limit)

If you save images to a FAT32 USB, a single file cannot exceed **4GiB-1**.

NetClone works around this by automatically splitting the image into multiple part files as described above. Restore and sender modes understand these parts.

## Saving/reading images on NTFS volumes

UEFI can only read/write files on filesystems that have an EFI filesystem driver installed.

- FAT32 is typically supported by firmware.
- NTFS is usually **not** supported by firmware by default.

To enable NTFS volumes in NetClone, you can place an NTFS filesystem driver at:

- `\EFI\NETCLONE\NTFS.EFI`

On boot, the app will try to load and start that driver and then reconnect Block I/O so the driver can bind and expose `EFI_SIMPLE_FILE_SYSTEM_PROTOCOL` for NTFS partitions.

## Image size optimization ("shrink" images)

The EFI app attempts a Windows-focused shrink mode:

- For **NTFS partitions**, it reads the NTFS `$Bitmap` and treats **free clusters as zero** in the image.
	- This shrinks images based on *actual filesystem free space*, even if the free space contains old non-zero bytes.
	- On restore, those free clusters are written back as zeros (the filesystem metadata and boot layout remain intact; the contents of “free space” are not preserved).

If NTFS parsing fails (unsupported layout, unexpected metadata, allocation failure), the app falls back to a simpler method: treating **all-zero disk ranges as free**.

If you want the fallback zero-scan method to shrink well, you should first **zero-fill free space in the OS** (example: Windows Sysinternals `sdelete -z C:`).

The OS multicast sender [server/multicast_send.py](server/multicast_send.py) auto-detects sparse images and expands them while streaming.

### Destination space requirement

With sparse images, the destination FAT volume needs space for the **image file size**, not the physical disk size.

Example: if the disk is ~244 GB but NTFS has ~50 GB used, the image file should be close to ~50 GB (plus small overhead), and you should not need ~244 GB free on the destination.

The EFI app prints an **Estimated image size** when NTFS `$Bitmap` shrink is active.

# Multicast sender (OS-side)

See [server/README.md](server/README.md). The sender script is:

- [server/multicast_send.py](server/multicast_send.py)

Example:

```powershell
./server/start_multicast_send.ps1 -Image C:\path\to\netclone.img
```

# PXE boot from the same “main machine” (no external DHCP server)

If you want one main machine to boot other machines on the same switch **without any other DHCP/TFTP server**, the preferred path is NetClone option `[4]` (EFI-only PXE).

An optional OS-side helper PXE server is still included for debugging/experiments:

- DHCP server (UDP/67) + TFTP server (UDP/69)
- Serves `EFI/BOOT/BOOTX64.EFI` which is `NetCloneApp.efi`

Start it (PowerShell as Administrator):

```powershell
./server/start_pxe_server.ps1 -IfaceIp 192.168.10.1 -Netmask 255.255.255.0 -Router 192.168.10.1 -PoolStart 192.168.10.100 -PoolEnd 192.168.10.200
```

Client workflow:

1) Client PXE boots and downloads `BOOTX64.EFI`
2) NetClone runs on the client
3) Client chooses `[3] Restore disk from network stream (multicast)`
4) Server sends the image via multicast using either:
	- OS sender: `./server/start_multicast_send.ps1 -Image <path>`
	- Or boot the server machine into NetClone and run option `[4]` (EFI-only PXE + multicast sender)

* [ ] **Boot from USB (quick test, no PXE):**
	* Format a USB drive as **FAT32**.
	* Create the path: `\EFI\BOOT\`
	* Copy the built EFI to: `\EFI\BOOT\BOOTX64.EFI`
		* Source (after build): `Build\NetClonePkg\DEBUG_VS2019\X64\NetCloneApp.efi`
	* Boot the machine and select the USB drive in the UEFI boot menu.

* [ ] **Boot from PXE (UEFI HTTP/TFTP):**
	* Put the file at (TFTP root): `\EFI\BOOT\BOOTX64.EFI`
	* DHCP typically needs:
		* Option 66 = TFTP server
		* Option 67 = `EFI\BOOT\BOOTX64.EFI`

---

### Technical Constraints for AI Generation:

1. **Do NOT use C standard library functions** like `printf` or `malloc`. Use `Print` (from UefiLib) and `AllocatePool` (BootServices).
2. **Strictly use `UINTN`, `UINT32`, `UINT64**` types defined in UEFI spec.
3. **Endianness:** Ensure network data (Big Endian) is converted to Host (Little Endian) for headers/sizes using `NTOHL` macros if parsing headers.
4. **Buffer Alignment:** Ensure buffers passed to `BlockIo` are aligned to `BlockIo->Media->IoAlign` (usually page aligned is safe).