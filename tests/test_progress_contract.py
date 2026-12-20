"""UEFI fleet dashboard contract: only receiver-reported disk writes earn 1%."""
import pathlib
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
C = (ROOT / "NetClonePkg/NetCloneApp.c").read_text(encoding="utf-8")
GOV = (ROOT / "NetClonePkg/NetCloneGovernor.h").read_text(encoding="utf-8")
PROGRESS = (ROOT / "NetClonePkg/NetCloneProgress.h").read_text(encoding="utf-8")


class TestFleetProgress(unittest.TestCase):
    def test_receiver_v2_reports_actual_committed_bytes(self):
        self.assertIn("NC_PROGRESS_V2_BYTES", C)
        self.assertIn("NC_PROGRESS_V2_VERSION", C)
        self.assertIn("NetCloneStoreU64Be(Msg + 24, CommittedBytes)", C)
        self.assertIn("NetCloneStoreU32Be(Msg + 32, ProgressFlags)", C)
        self.assertIn("gNetCloneClientNackRequests, BytesWritten, 0u", C)
        self.assertIn("BytesWritten, NC_PROGRESS_FLUSHED", C)

    def test_final_frontier_does_not_earn_flush_or_scheduled_bytes(self):
        eof=C[C.index("if (!NcStreamEofHasExactLength("):C.index("End of stream received.")]
        self.assertLess(eof.index("STREAM_LENGTH_MISMATCH"),eof.index("EFI_STATUS Frontier="))
        self.assertIn("gNetCloneClientNackRequests,BytesWritten,0u", eof)
        self.assertNotIn("NC_PROGRESS_FLUSHED", eof)
        self.assertIn("V.RetxPackets=S->JobDataRepairs", C)
        self.assertIn("JOB_FLUSH_RESULT", C)

    def test_server_validates_and_keeps_v1_compatibility(self):
        self.assertIn("CopyLen == NC_GOV_FEEDBACK_BYTES || CopyLen == NC_PROGRESS_V2_BYTES", C)
        self.assertIn("SwapBytes32(VerBe) == NC_GOV_FEEDBACK_VERSION", C)
        self.assertIn("SwapBytes32(VerBe) == NC_PROGRESS_V2_VERSION", C)
        self.assertIn("Written <= Stats->FleetImageBytes", C)
        self.assertIn("NcGovWriteProgress(&Stats->Governor", C)
        self.assertIn("NcGovReport(&Stats->Governor", C)

    def test_128_station_console_has_actual_receiver_progress(self):
        self.assertIn("VisibleKeys[NETCLONE_MAX_CLIENTS]", C)
        self.assertIn("NcProgressPage((UINT32)Count, TickMs)", C)
        self.assertIn("NcProgressPercent(Peer->CommittedBytes, S->FleetImageBytes)", C)
        # Keep progress revision-driven (new UI QoS syntax has no spaces).
        self.assertIn("Stats->ProgressRevision!=Stats->LastProgressDrawRevision", C)
        self.assertIn("Stats->LastProgressDrawRevision = Stats->ProgressRevision", C)
        self.assertIn("FLEET WRITE PROGRESS:", C)
        self.assertIn("FLUSHED*", C)
        self.assertIn("NOT SHA-verified", C)
        self.assertNotIn("NcProgressPercent(S->McastBytesSent", C)
        self.assertIn("#define NC_PROGRESS_PAGE_SIZE 8u", PROGRESS)

    def test_fail_closed_sizes_and_reordered_feedback(self):
        self.assertIn("NetCloneRawImageSize(", C)
        self.assertIn("ExpandedImageBytes = Hdr.DiskBytes;", C)
        self.assertIn("NC_STREAM_LENGTH_MARKER", C)
        self.assertIn("NcStreamEofHasExactLength(", C)
        self.assertIn("NcStreamDiskHasExactLength(", C)
        self.assertIn("EFI_COMPROMISED_DATA;", C)
        self.assertIn("Bytes < P->CommittedBytes", GOV)
        self.assertIn("NC_PROGRESS_FLUSHED", C)
        self.assertIn("FINAL DISK FLUSH FAILED", C)
        self.assertNotIn("ResetSystem(EfiResetCold", C)


if __name__ == "__main__":
    unittest.main()
