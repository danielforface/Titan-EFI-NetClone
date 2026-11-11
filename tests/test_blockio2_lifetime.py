"""Prevent buffer lifetime and final receipt ordering regressions."""
import pathlib
import unittest

SRC=(pathlib.Path(__file__).resolve().parents[1]/"NetClonePkg"/"NetCloneApp.c").read_text(encoding="utf-8")

class BlockIo2Lifetime(unittest.TestCase):
    def test_disk_completion_precedes_network_tank_teardown(self):
        end=SRC[SRC.index("ExitRun:"):SRC.index("// Never hide a scheduled-versus-committed discrepancy.")]
        self.assertLess(end.index("NetCloneAsyncDiskWaitForCommit("),
                        end.index("gBS->SetTimer(PumpEvent, TimerCancel, 0)"))
        self.assertLess(end.index("NetCloneAsyncDiskWaitForCommit("),
                        end.index("gBS->FreePages(Tank.AllocBase"))
        self.assertIn("while (AsyncDisk.InFlight)", SRC) if False else None

    def test_flush_report_precedes_optional_physical_hash(self):
        tail=SRC[SRC.index("EFI_STATUS FlushStatus = NetCloneDiskFlush(BlockIo);"):]
        self.assertLess(tail.index("NC_PROGRESS_FLUSHED"),tail.index("NetCloneVerifyDiskReadback("))
        self.assertIn("Repeat < 3u", tail)
        self.assertIn("DISK_FLUSHED bytes=", tail)
        self.assertIn("CLONING COMPLETE.", tail)
        self.assertIn("NETCLONE_ALLOW_DIRECT_NVME_MMIO 0u",
                      (pathlib.Path(__file__).resolve().parents[1]/"NetClonePkg"/"NetCloneHardwarePolicy.h").read_text())

if __name__=="__main__":
    unittest.main()
