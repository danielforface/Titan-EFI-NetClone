"""Captured images are named by operator and never overwritten."""
from pathlib import Path
import re
import unittest

S=(Path(__file__).resolve().parents[1]/"NetClonePkg"/"NetCloneApp.c").read_text(encoding="utf-8")

class CaptureNaming(unittest.TestCase):
    def test_name_prompt_required_in_capture_mode(self):
        self.assertIn("NetCloneChooseCapturePath(Root,&CapturePath)",S)
        self.assertIn("while(Status==EFI_ALREADY_STARTED)",S)
        self.assertIn("CAPTURE_FILENAME_INPUT=CONSOLE",S)
        self.assertIn("gNcReadingCaptureName=TRUE",S)
        self.assertIn("!gNcReadingHostname && !gNcReadingCaptureName",S)
        self.assertIn("gNcReadingCaptureName=FALSE",S)
        self.assertIn("NetCloneCreateImageToFile(BlockIo,Root,CapturePath)",S)
        self.assertNotIn("NetCloneCreateImageToFile(BlockIo, Root, NETCLONE_DEFAULT_IMG_PATH)",S)

    def test_verify_same_named_image(self):
        a=S.index("STATIC EFI_STATUS NetCloneCreateImageToFile(")
        b=S.index("STATIC EFI_STATUS NetClonePickImageFileFromRoot(",a)
        capture=S[a:b]
        self.assertIn("NetCloneMpReaderInitInternal(&Reader,Root,Path,TRUE)",capture)
        self.assertLess(capture.index("NetCloneMpReaderInitInternal(&Reader,Root,Path,TRUE)"),
                        capture.index("Marker->Delete(Marker)"))
        self.assertIn("NetCloneCreateImageToFile(BlockIo,Root,CapturePath)",S)
        self.assertIn("if(CapturePath!=NULL)FreePool(CapturePath)",S)

    def test_existing_multipart_part_never_truncated(self):
        a=S.index("STATIC EFI_STATUS NetCloneMpWriterOpenPart")
        b=S.index("STATIC EFI_STATUS NetCloneFileClearReadOnlyAndTruncate",a)
        writer=S[a:b]
        self.assertLess(writer.index("Existing=NULL"),writer.index("EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE"))
        self.assertIn("return EFI_ALREADY_STARTED",writer)
        self.assertIn("NetCloneMpBuildPartPath",writer)

    def test_name_cancel_before_image_open(self):
        a=S.index("STATIC EFI_STATUS NetCloneChooseCapturePath")
        b=S.index("STATIC EFI_STATUS NetCloneCreateImageToFile",a)
        prompt=S[a:b]
        self.assertIn("SCAN_ESC",prompt)
        self.assertIn("NcCaptureNameValid",prompt)
        self.assertIn("EFI_FILE_MODE_READ,0",prompt)
        self.assertNotIn("EFI_FILE_MODE_CREATE",prompt)

if __name__=="__main__":
    unittest.main()
