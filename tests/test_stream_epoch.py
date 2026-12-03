"""Enforce irreversible calibration -> real-transfer transition in UEFI.

A repeated Seq=0 or a delayed calibration retransmission after disk writes
must never roll back the receiver sequence, restore ledger, or buffer ownership.
Native C unit tests exercise the pure phase predicates; these assertions make
sure the actual UEFI packet decoder uses them before touching state.
"""
from pathlib import Path
import unittest

SRC = (Path(__file__).resolve().parents[1] / "NetClonePkg" / "NetCloneApp.c").read_text(encoding="utf-8")
RUN = SRC[SRC.index("STATIC EFI_STATUS NetCloneRun("):]


class StreamEpochRegression(unittest.TestCase):
    def test_late_calibration_is_consumed_before_reorder_mutations(self):
        begin = RUN.index("// --- Calibration Mode ---")
        end = RUN.index("if (NcStreamMayEnterRealFromCalibration(CalibrationSeen, RealStreamStarted))", begin)
        stage = RUN[begin:end]
        self.assertIn("if (!NcStreamAcceptCalibration(RealStreamStarted))", stage)
        self.assertIn("STALE_CALIBRATION_IGNORED", stage)
        self.assertLess(stage.index("if (!NcStreamAcceptCalibration(RealStreamStarted))"),
                        stage.index("CalibTotal++"))
        self.assertLess(stage.index("NetCloneTankConsumeCurrent(&Tank, &TankHdr);"),
                        stage.index("CalibTotal++"))

    def test_duplicate_seq_zero_cannot_reset_written_bytes(self):
        begin = RUN.index("if (NcStreamMayEnterRealFromCalibration(CalibrationSeen, RealStreamStarted))")
        end = RUN.index("// --- Reorder window (real stream) ---", begin)
        stage = RUN[begin:end]
        self.assertIn("NcStreamMayEnterRealFromCalibration(CalibrationSeen, RealStreamStarted)", stage)
        self.assertIn("CalibrationSeen = TRUE;", RUN)
        self.assertLess(RUN.index("if (DataSize > NETCLONE_MAX_PAYLOAD"),
                        RUN.index("NcStreamMayEnterRealFromCalibration(CalibrationSeen, RealStreamStarted)"))
        self.assertIn("REAL_EPOCH_RESET_REFUSED", stage)
        self.assertIn("AsyncDisk.InFlight || BytesScheduled != 0ull || BytesWritten != 0ull", stage)
        self.assertLess(stage.index("REAL_EPOCH_RESET_REFUSED"),
                        stage.index("ExpectedSeq = 0;"))
        self.assertIn("STALE_REAL_START_IGNORED", RUN)

    def test_grant_and_length_must_precede_any_real_write(self):
        # A client booting after another cohort began must WAIT, not
        # process foreign multicast or abort a locally authorized disk.
        self.assertIn("WAITING_FOR_TRANSFER_GRANT", RUN)
        self.assertLess(RUN.index("WAITING_FOR_TRANSFER_GRANT"),
                        RUN.index("NetCloneReceiveFlushBuffer("))
        self.assertIn("GrantedImageBytes == 0ull || ExpectedImageBytes == 0ull", RUN)
        self.assertIn("GrantedImageBytes != ExpectedImageBytes", RUN)
        self.assertIn("NetCloneTankConsumeCurrent(&Tank, &TankHdr);", RUN)


if __name__ == "__main__":
    unittest.main()
