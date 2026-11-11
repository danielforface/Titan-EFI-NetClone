"""Guard isolation and fallback properties of the UEFI GOP cockpit."""
from pathlib import Path
import unittest
ROOT=Path(__file__).resolve().parents[1]
APP=(ROOT/"NetClonePkg"/"NetCloneApp.c").read_text(encoding="utf-8")
GUI=(ROOT/"NetClonePkg"/"NetCloneServerGui.c").read_text(encoding="utf-8")
INF=(ROOT/"NetClonePkg"/"NetCloneApp.inf").read_text(encoding="utf-8")
class GuiContract(unittest.TestCase):
    def test_gui_is_opt_in_and_fallback_preserved(self):
        self.assertIn("K.UnicodeChar==L'g'",APP)
        self.assertIn("NcServerGuiOpen(&gNcGui)",APP)
        self.assertIn("GOP_RENDER_FAILED",APP)
        self.assertIn("NcServerGuiClose(&gNcGui)",APP)
        self.assertIn("NetCloneServerDashboardRender(",APP)
        self.assertIn("NC_GUI_ACTION Action=NcServerGuiPollInput(",APP)
    def test_gui_has_no_disk_or_network_authority(self):
        for token in ("WriteBlocks(", "WriteBlocksEx(", "ResetSystem(", "Udp4->Transmit(", "NetCloneSendImageFileMulticast("):
            self.assertNotIn(token,GUI)
        self.assertIn("EfiBltBufferToVideo",GUI)
        self.assertIn("NcGuiValidSurface",GUI)
    def test_real_catalog_is_read_only_and_bounded(self):
        self.assertIn("NcGuiScanImageCatalog(Root,&Stats,ImgPath)",APP)
        self.assertIn("Root->Read(Root,&Length,Info)",APP)
        self.assertIn("Root->SetPosition(Root,0ull)",APP)
        self.assertIn("NC_GUI_IMAGE_MAX",APP)
        self.assertIn("GuiImageTruncated",APP)
        self.assertIn("NetCloneProbeLogicalImage(Root,Path,&Expanded)",APP)
        self.assertIn("metadata only; no SHA",APP)
        self.assertIn("NcGuiCatalog(",GUI)
    def test_server_source_wizard_has_distinct_role_palette(self):
        self.assertIn("Screen.IsServer=(BOOLEAN)(Scope!=NcGuiScopeLauncher && !gNcGuiClientRole)",APP)
        self.assertIn('S->IsServer?"TITAN / SERVER":"TITAN / CLIENT"',GUI)
        self.assertIn("NC_CYAN : NC_COLOR(174,145,255)",GUI)
    def test_role_aware_keyboard_gui_is_not_destructive(self):
        self.assertIn("NcGuiPresentOperator(NcGuiScopeLauncher",APP)
        self.assertIn("NcGuiPresentOperator(NcGuiScopeStorage",APP)
        self.assertIn("NcGuiClientProgress(",APP)
        self.assertIn("NcGuiCommandBar(",GUI)
        self.assertIn("NcGuiRenderOperator(",GUI)
        self.assertIn("NcGuiContextCommands(",GUI)
        self.assertIn("NcGuiScopeServerSending",GUI)
    def test_client_has_real_identity_and_source_selection(self):
        self.assertIn("NcGuiDiskIdentify(",APP)
        self.assertIn("NcGuiScopeDisk",APP)
        self.assertIn("NcGuiScopeAuthorize",APP)
        self.assertIn("NcGuiScopeVolume",APP)
        self.assertIn("NcGuiScopeImage",APP)
        self.assertIn("SERIAL UNAVAILABLE",APP)
        self.assertIn("GUI DISK ID UNAVAILABLE",APP)
        self.assertIn("NetCloneImageVolumeIsSeparateDisk(",APP)
    def test_server_cohort_editor_does_not_replace_ready_gate(self):
        self.assertIn("Stats.GuiEditingCount=SelectingReadyCount;",APP)
        self.assertIn("NcGuiScopeServerCount",GUI)
        self.assertIn("ESC CANCELS WITHOUT CHANGING COHORT",GUI)
        self.assertIn("if (ActiveReady < RequiredReadyClients)",APP)
    def test_firmware_fleet_and_client_graphics_have_real_disk_progress(self):
        self.assertIn('NcGuiClientProgress("CAPTURE DISK IMAGE"',APP)
        self.assertIn('NcGuiClientProgress("LOCAL RAW RESTORE"',APP)
        self.assertIn('NcGuiClientProgress("LOCAL SPARSE RESTORE"',APP)
        self.assertIn('NcGuiClientProgress("PXE DISK RESTORE"',APP)
        self.assertIn('NcGuiScopeClientCopy',GUI)
        self.assertIn('S->EditingCount?NcGuiScopeServerCount',GUI)
        self.assertIn('GUI DISK ID UNAVAILABLE',APP)
    def test_missing_identity_reprints_physical_disk_before_w(self):
        self.assertIn("DISK IDENTITY INCOMPLETE: hardware path shown below",APP)
        self.assertIn("NetClonePrintDiskInfo(Candidates[Chosen],CandidateBios[Chosen])",APP)
        self.assertIn("GUI DISK ID UNAVAILABLE",APP)
        self.assertIn("SERIAL UNAVAILABLE",APP)
        self.assertIn("USB/SCSI INQUIRY vendor is not a physical serial number",APP)
    def test_keybar_is_complete_and_context_sensitive(self):
        self.assertIn("NcGuiCommandBar(",GUI)
        self.assertIn("NcGuiScopeServerCount",GUI)
        self.assertIn("NcGuiScopeServerSending",GUI)
        self.assertIn("NcGuiChoiceDisplayKey(",GUI)
    def test_existing_ready_safeguards_unchanged(self):
        self.assertIn("if (ActiveReady < RequiredReadyClients)",APP)
        self.assertIn("NetCloneFreezeCohort(",APP)
        self.assertIn("GOP_GUI_ACTIVE",APP)
        self.assertIn("NetCloneServerGui.c",INF)
        self.assertIn("gEfiSimplePointerProtocolGuid",INF)
        self.assertIn("gEfiAbsolutePointerProtocolGuid",INF)
if __name__=="__main__": unittest.main()
