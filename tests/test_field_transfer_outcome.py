"""Field postmortem: last stream error is not silent STANDBY/STALE."""
import pathlib, unittest
ROOT=pathlib.Path(__file__).resolve().parents[1]
APP=(ROOT/"NetClonePkg"/"NetCloneApp.c").read_text(encoding="utf-8")
GUI=(ROOT/"NetClonePkg"/"NetCloneServerGui.c").read_text(encoding="utf-8")
HDR=(ROOT/"NetClonePkg"/"NetCloneServerGui.h").read_text(encoding="utf-8")
class FieldFailure(unittest.TestCase):
    def test_bad_stream_is_visible_not_idle_success(self):
        for token in ["STREAM_ABORT_FORENSICS status=%r","logicalSent=%lu expected=%lu",
                      "STREAM_INCOMPLETE: no fleet success", "receiver disk writes UNCONFIRMED",
                      "V.TransferFailed=", "NC_GUI_STAGE_UNCONFIRMED"]:
            self.assertIn(token,APP)
        self.assertIn("#define NC_GUI_STAGE_UNCONFIRMED 4u",HDR)
        self.assertIn('P->Stage==NC_GUI_STAGE_UNCONFIRMED?"UNCONFIRMED"',GUI)
        self.assertIn('S->TransferFailed?"TX FAILED"',GUI)
    def test_local_end_is_not_server_receipt_or_os_boot(self):
        self.assertIn("LOCAL_FLUSH_ONLY: server receipt is one-way UDP",APP)
        self.assertIn("CLONING COMPLETE. Total written:",APP)
        self.assertIn("NetCloneCohortFullyFlushed(Stats)",APP)
        self.assertIn("LOCAL_COMPLETE_ONLY: server ACK unconfirmed",APP)
if __name__=="__main__": unittest.main()
