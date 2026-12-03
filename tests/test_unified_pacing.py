"""All three RAW/SPARSE loops must defer to one progress-aware governor."""
from pathlib import Path
import unittest
APP=(Path(__file__).resolve().parents[1]/"NetClonePkg"/"NetCloneApp.c").read_text(encoding="utf-8")
G=(Path(__file__).resolve().parents[1]/"NetClonePkg"/"NetCloneGovernor.h").read_text(encoding="utf-8")
class UnifiedPacing(unittest.TestCase):
    def test_no_duplicate_raw_nack_backoff(self):
        self.assertEqual(APP.count("EffDelayUs = (UINTN)NcGovTune(&Stats->Governor, NowMs);"),3)
        self.assertEqual(APP.count("EffBurst = (UINTN)NcGovTuneBurst(&Stats->Governor, NowMs"),3)
        section=APP[APP.index("STATIC EFI_STATUS NetCloneSendImageFileMulticast("):APP.index("// Before emitting EOF")]
        self.assertNotIn("NowNackRx = Stats->NackRx",section)
        self.assertNotIn("Dn > 8u",section)
    def test_progress_is_loss_denominator(self):
        self.assertIn("RecentForwardPackets",G)
        self.assertIn("WorstLossPermille",G)
        self.assertIn("WorstLossPermille > 20u",G)
if __name__=="__main__": unittest.main()
