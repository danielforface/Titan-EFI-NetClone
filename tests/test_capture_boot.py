"""Boot isolation and OVMF failure recognition for the Capture capacity gate."""
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest.mock import Mock, patch

from virtual_lab import capture_capacity_probe as probe


class CaptureBootTests(unittest.TestCase):
    def test_per_case_fat_media_and_readback(self):
        with tempfile.TemporaryDirectory() as tmp, \
                patch.object(probe.t, "DISKS_DIR", Path(tmp)), \
                patch.object(subprocess, "run") as run:
            efi = Path(tmp) / "NetCloneApp.efi"
            efi.write_bytes(b"MZ\0sample\xff")
            run.return_value.stdout = efi.read_bytes()
            images = set()
            for kind in ("exact", "compact", "refuse"):
                run.reset_mock()
                image = probe.prepare_boot_disk(kind, efi)
                images.add(image)
                commands = [call.args[0] for call in run.call_args_list]
                self.assertEqual([cmd[0] for cmd in commands],
                                 ["mkfs.fat", "mmd", "mmd", "mcopy", "mcopy"])
                self.assertTrue(all(str(image) in cmd for cmd in commands))
                self.assertTrue(all(call.kwargs["check"] for call in run.call_args_list))
                self.assertEqual(commands[-2][-2:], [str(efi), "::/EFI/BOOT/BOOTX64.EFI"])
                self.assertEqual(commands[-1][-2:], ["::/EFI/BOOT/BOOTX64.EFI", "-"])
            self.assertEqual(len(images), 3)
            run.return_value.stdout = b"corrupt"
            with self.assertRaisesRegex(RuntimeError, "differs"):
                probe.prepare_boot_disk("compact", efi)

    def test_read_only_preferred_drive_leaves_source_intact(self):
        with patch.object(probe.t, "_which", return_value="qemu-system-x86_64"):
            cmd = probe.t.qemu_cmd(
                name="capture-compact", firmware=probe.t.Firmware("single", None, None, Path("OVMF.fd")),
                vars_fd=None, vmfs_dir=probe.t.VMFS_SERVER, disk_img=Path("source.raw"),
                serial_port=5032, mcast="239.0.0.1", link_port=1292, net_listen=True,
                mac="52:54:00:12:35:02", mem_mb=512)
        duplicate = cmd + cmd
        probe.attach_boot_disk(cmd, Path("boot.raw"))
        self.assertFalse(any("fat:rw:" in arg for arg in cmd))
        self.assertIn("if=virtio,format=raw,file=source.raw", cmd)
        self.assertIn("if=none,id=captureboot,format=raw,readonly=on,file=boot.raw", cmd)
        self.assertIn("virtio-blk-pci,drive=captureboot,bootindex=1", cmd)
        for invalid in (cmd, duplicate):
            with self.assertRaisesRegex(RuntimeError, "exactly one"):
                probe.attach_boot_disk(invalid, Path("boot.raw"))

    def test_ovmf_pxe_fallback_reports_pre_menu_load_error(self):
        stats = {"tail": b"BdsDxe: failed to load Boot0002: Load Error\r\n>>Start PXE over IPv4."}
        with self.assertRaisesRegex(RuntimeError, "compact: boot failed.*Load Error"):
            probe.wait_for_menu("compact", stats, Mock())

    def test_non_bootable_data_disk_is_permitted(self):
        stats = {"tail": b"BdsDxe: failed to load Boot0001: Not Found\r\nChoice (1-6):"}
        probe.wait_for_menu("exact", stats, Mock())

    def test_timeout_retains_boot_evidence(self):
        with patch.object(probe.t, "_wait_tail_any", side_effect=TimeoutError):
            with self.assertRaisesRegex(RuntimeError, "menu timeout.*Boot0002"):
                probe.wait_for_menu("refuse", {"tail": b"loading Boot0002"}, Mock())
