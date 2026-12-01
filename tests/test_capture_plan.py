from pathlib import Path
import unittest
S=(Path(__file__).resolve().parents[1]/"NetClonePkg"/"NetCloneApp.c").read_text(encoding="utf-8")
class CaptureSafety(unittest.TestCase):
    def test_preflight_before_pending_and_writer(self):
        a=S.index("STATIC EFI_STATUS NetCloneCreateImageToFile(")
        b=S.index("STATIC EFI_STATUS NetClonePickImageFileFromRoot(",a)
        q=S[a:b]
        self.assertLess(q.index("NcCapturePass(BlockIo,&Buf,ActiveMap,NULL"),q.index("NcCaptureBegin(Root,Path,&Marker)"))
        self.assertLess(q.index("CAPTURE_CAPACITY_REFUSED"),q.index("NetCloneMpWriterInit(&Mp"))
        self.assertIn("Plan!=Stored",q)
        self.assertNotIn("NetCloneNtfsLoadClusterBitmap(",q)
        self.assertLess(q.index("BACKUP_VERIFICATION_FAILED"),q.index("Marker->Delete(Marker)"))
    def test_only_validated_gpt_allows_normalization(self):
        self.assertIn("NcCaptureValidatedGpt(BlockIo,&Buf,&Map)",S)
        self.assertIn("CompareMem(Table,B->Aligned,Bytes)!=0",S)
        self.assertIn("NcCaptureAddRange(Map,E.StartingLba,E.EndingLba)",S)
        self.assertIn("if(!CaptureVerification)",S)
        self.assertIn("Status=NcCapturePending(Root,BasePath)",S)
    def test_normalized_verification_not_raw(self):
        self.assertIn("if(Compact)NcSha256Final(&Hash,Expected)",S)
        self.assertIn("CompareMem(Digest,Expected,NC_SHA256_BYTES)!=0",S)
        self.assertIn("else Status=NetCloneVerifyDiskReadback(BlockIo,Total,Digest)",S)
