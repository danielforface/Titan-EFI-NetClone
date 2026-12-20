"""TITAN named-client provisioning invariant tests; no live Windows mutation."""
from pathlib import Path
import unittest
R=Path(__file__).resolve().parents[1]
APP=(R/"NetClonePkg"/"NetCloneApp.c").read_text(encoding="utf-8")
P=(R/"NetClonePkg"/"NetCloneProvision.h").read_text(encoding="utf-8")
PS=(R/"windows/provisioning"/"Apply-TitanIdentity.ps1").read_text(encoding="utf-8")
INSTALL=(R/"windows/provisioning"/"Install-TitanProvisioning.ps1").read_text(encoding="utf-8")
GUI=(R/"NetClonePkg"/"NetCloneServerGui.c").read_text(encoding="utf-8")
class FleetIdentityContracts(unittest.TestCase):
    def test_ready_v3_legacy_unchanged(self):
        self.assertIn("#define NETCLONE_READY_VERSION 3u",APP)
        self.assertIn("#define NETCLONE_READY_MAGIC 0x4E435244u",APP)
        self.assertIn("UINT8 Msg[8];",APP)
        self.assertIn("NcProvParseFrame(Frame",APP)
        self.assertIn("Rx->DataLength==NC_PROV_FRAME_SIZE",APP)
    def test_strict_message_and_name_schema(self):
        self.assertIn("#define NC_PROV_FRAME_SIZE 24u",P)
        self.assertIn("#define NC_PROV_JOB_SIZE 28u",P)
        self.assertIn("NC_PROV_NAME_SIZE 16u",P)
        self.assertIn("NcProvCrc32",P)
        self.assertIn("NC_PROV_MAGIC 0x4E434E4Du",P)
        self.assertIn("NcProvValidName",P)
    def test_server_admission_and_duplicates(self):
        self.assertIn("PROVISION_NAME_REGISTERED",APP)
        self.assertIn("PROVISION_NAME_CONFLICT",APP)
        self.assertIn("NcProvValidName(Clients[i].Hostname)",APP)
        self.assertIn("NcProvValidName(Clients[Index].Hostname)",APP)
        self.assertIn("CopyMem(Ctx->ReadyClients[Slot].Hostname,Name",APP)
        self.assertIn("NcProvValidName(C->Hostname)",APP)
        self.assertIn('P->Name[0]?P->Name:"UNNAMED"',GUI)
    def test_provision_only_after_cloning(self):
        start=APP.index("  else if (Key.UnicodeChar == L'3')")
        end=APP.index("  else\n  {\n    // Server mode",start)
        body=APP[start:end]
        self.assertLess(body.index("NcProvisionClearOldJob()"),
                        body.index("NetCloneSelectTargetDisk(TRUE"))
        self.assertLess(body.index("Status = NetCloneRun(DiskHandle, BlockIo, Udp4)"),
                        body.index("NcProvisionStageJob()"))
        self.assertIn("if(!EFI_ERROR(Status))",body)
        self.assertIn("PROVISION_JOB_STAGED",APP)
    def test_windows_agent_no_network_scripts(self):
        self.assertIn("Rename-Computer -NewName $name",PS)
        self.assertIn("GetFirmwareEnvironmentVariableExW",PS)
        self.assertIn("SeSystemEnvironmentPrivilege",PS)
        self.assertIn("[TitanFirmwareV1]::Crc32($job,24)",PS)
        self.assertIn("DOMAIN_JOINED",PS)
        self.assertIn("Restart-Computer -Force",PS)
        self.assertIn("New-ScheduledTaskTrigger -AtStartup",INSTALL)
        self.assertIn("-UserId 'SYSTEM'",INSTALL)
        for unsafe in ("Invoke-Expression","Invoke-WebRequest","DownloadString",
                       "Invoke-RestMethod","bcdboot","diskpart"):
            self.assertNotIn(unsafe,PS)
if __name__=="__main__":
    unittest.main()
