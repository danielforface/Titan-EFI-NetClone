"""Deep read-only firmware diagnostics must not be confused with repair."""
from pathlib import Path
import unittest
ROOT=Path(__file__).resolve().parents[1]
APP=(ROOT/"NetClonePkg"/"NetCloneApp.c").read_text(encoding="utf-8")
CODE=(ROOT/"NetClonePkg"/"NetCloneBootForensics.c").read_text(encoding="utf-8")
class BootForensics(unittest.TestCase):
    def test_no_mutating_efi_calls(self):
        for forbidden in ("->WriteBlocks(", "->SetVariable(", "EFI_FILE_MODE_WRITE",
                          "bcdboot", "bootrec", "PARTITION_GUID_REWRITE"):
            self.assertNotIn(forbidden,CODE)
        self.assertIn("EFI_FILE_MODE_READ",CODE)
        self.assertIn("gRT->GetVariable(",CODE)
        self.assertIn("NcSha256Final(",CODE)
        self.assertIn("NcBootForensicsFullDiskHashReadOnly(",CODE)
        self.assertIn("NC_FORENSIC_RANGE_BYTES",CODE)
        self.assertNotIn("->WriteBlocks(",CODE)
    def test_never_confuse_sample_hash_with_full_disk_proof(self):
        self.assertIn("BOOT_AUDIT_IS_NOT_CLONE_VERIFICATION",APP)
        self.assertIn("BOOT_FORENSIC_V2_AUDIT_STATUS=",APP)
        self.assertIn("NcBootForensicsReadOnly(Handle,Disk,&F)",APP)
        # A non-GPT physical image must never send stale firmware handles
        # to the ESP forensic walker. Preserve a diagnostic, not a crash.
        self.assertIn("BOOT_FORENSIC_DEEP_SKIPPED_INVALID_GPT",APP)
        self.assertIn("if(!EFI_ERROR(A))",APP)
        self.assertIn("Items,EFI_ERROR(A)?4u:10u",APP)
        self.assertIn("BOOT_FORENSIC_FILE_%a_SHA256=",APP)
        self.assertIn("BOOT_FORENSIC_RAW_FIRST_1M_SHA256=",APP)
        self.assertIn("BOOT_FORENSIC_RAW_LAST_1M_SHA256=",APP)
        self.assertIn("BOOT_FORENSIC_PART[%u]_FIRST_1M_SHA256=",APP)
        self.assertIn("BOOT_FORENSIC_PART[%u]_LAST_1M_SHA256=",APP)
    def test_post_restore_and_standalone_unchanged(self):
        self.assertIn("BOOT_AUDIT_STANDALONE",APP)
        self.assertIn("BOOT_AUDIT_POST_RESTORE",APP)
        self.assertIn("BOOT_FORENSIC_FULL_DISK_PROMPT",APP)
        self.assertIn("BOOT_FORENSIC_FULL_DISK_SHA256=",APP)
        self.assertIn("BOOT_FORENSIC_IMAGE_EXPANDED_SHA256=",APP)
        self.assertIn("NcForensicsImageHashOnly(",APP)
        self.assertIn("BOOT_REPAIR_DISABLED",APP)
        self.assertIn("POST_RESTORE_AUDIT=",APP)
if __name__ == "__main__":
    unittest.main()
