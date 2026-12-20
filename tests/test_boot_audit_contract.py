"""Strictly read-only UEFI boot diagnostics: both standalone and opt-in stage."""
from pathlib import Path
import unittest
ROOT=Path(__file__).resolve().parents[1]
APP=(ROOT/"NetClonePkg"/"NetCloneApp.c").read_text(encoding="utf-8")
AUD=(ROOT/"NetClonePkg"/"NetCloneBootAudit.c").read_text(encoding="utf-8")
class BootAudit(unittest.TestCase):
    def test_read_only_module(self):
        for dangerous in ("->WriteBlocks(","->SetVariable(","EFI_FILE_MODE_WRITE","bcdboot","bootrec", "SetBootOrder("):
            self.assertNotIn(dangerous,AUD)
        self.assertIn("EFI_FILE_MODE_READ",AUD)
        self.assertIn("NcBootAuditCrc32",AUD)
        self.assertIn("gEfiPartitionInfoProtocolGuid",AUD)
        self.assertIn("gEfiGlobalVariableGuid",AUD)
        self.assertIn("CompareGuid(&H.DiskGuid,Guid)",AUD)
    def test_ui_links_to_real_disk_scan(self):
        self.assertIn("NcBootAuditDiskReadOnly(",APP)
        self.assertIn("BOOT_AUDIT_STANDALONE",APP)
        self.assertIn("BOOT_AUDIT_POST_RESTORE",APP)
        self.assertIn("POST_RESTORE_AUDIT=%s",APP)
        self.assertIn('L"READ_ONLY":L"SKIP"',APP)
    def test_repair_not_masquerading_as_clone_success(self):
        self.assertIn("BOOT_AUDIT_IS_NOT_CLONE_VERIFICATION",APP)
        self.assertIn("BOOT_REPAIR_DISABLED",APP)
if __name__=="__main__": unittest.main()
