"""One G key opens the requested surface and hardware paths are always shown."""
from pathlib import Path
import unittest
S=(Path(__file__).resolve().parents[1]/"NetClonePkg"/"NetCloneApp.c").read_text(encoding="utf-8")
class GModeAndDiskPaths(unittest.TestCase):
  def test_single_toggle_for_client_and_server(self):
    self.assertIn("STATIC VOID NcUiToggleGraphics(VOID)",S)
    self.assertEqual(S.count("NcUiToggleGraphics();"),3)
    self.assertIn("if(Stats!=NULL && Stats->McastSending)",S)
    self.assertIn("if(NetCloneTryReadKey(&K)",S)
    self.assertIn("NowUs-gNcUiLastGSwitchUs<350000ull",S)
    self.assertIn("UI_MODE=GRAPHIC_FIRST_G",S)
    self.assertIn("UI_MODE=CONSOLE",S)
    self.assertIn("if(!gNcUiPxeSafeBoot) NetCloneInitGop();",S)
  def test_path_always_available_in_console_and_disk_list(self):
    self.assertIn("Hardware path (firmware): %s",S)
    disk=S[S.index("STATIC EFI_STATUS NetCloneSelectTargetDisk("):S.index("STATIC EFI_STATUS NetCloneProbeVolumeWritable(")]
    self.assertIn("ConvertDevicePathToText(Dp,TRUE,TRUE)",disk)
    self.assertIn("NcIxSha(Dp,GetDevicePathSize(Dp),PathHashes[Index])",disk)
    self.assertIn('"CHECK CONSOLE"',disk)
    self.assertIn("NetClonePrintDiskMountedVolumes(Candidates[Chosen])",disk)
    self.assertIn("if(!NcIxEqual(H,PathHashes[Chosen],32))return EFI_MEDIA_CHANGED",disk)
    self.assertIn("D THEN NUMBER: FULL DETAILS",disk)
    self.assertIn("if(!Known && gNcGui.Enabled)",S)
if __name__=="__main__": unittest.main()
