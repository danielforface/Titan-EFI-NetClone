"""UEFI firmware TX ownership, completion-timeout and retry guard."""
import pathlib
import unittest
SRC = (pathlib.Path(__file__).resolve().parents[1] / "NetClonePkg" / "NetCloneApp.c").read_text(encoding="utf-8")
class TxWatchdogContract(unittest.TestCase):
    def test_bounded_tx_wait_and_sequence_preservation(self):
        section = SRC[SRC.index("#define NC_STREAM_TX_TIMEOUT_US"):SRC.index("// All parts of a raw image are counted")]
        self.assertIn("#define NC_STREAM_TX_TIMEOUT_US 3000000ull", section)
        self.assertIn("#define NC_STREAM_TX_ATTEMPTS 3u", section)
        self.assertIn("NetCloneGetTimeUs() - BeginUs >= NC_STREAM_TX_TIMEOUT_US", section)
        self.assertIn("NetCloneUdp4CancelAndDrain(Udp4, &Token)", section)
        self.assertIn("SERVER_TX_RETRIES_EXHAUSTED", section)
        self.assertIn("(*InOutSeq)++;", section)
        self.assertIn("FATAL_UDP_FIRMWARE", section)
    def test_control_event_lives_until_cancel_finishes(self):
        section = SRC[SRC.index("STATIC EFI_STATUS NetCloneUdp4SendBlockingFrom("):SRC.index("STATIC EFI_STATUS NetCloneOpenUdp4OnController(")]
        self.assertLess(section.index("NetCloneUdp4CancelAndDrain(Udp4, &Token)"),
                        section.index("gBS->CloseEvent(Event);\n      NC_LOG_ERR(NC_E_UDP_TX_TIMEOUT"))
if __name__ == "__main__":
    unittest.main()
