"""Regression guards for QEMU orchestration and diagnostic truthfulness."""
import inspect
import pathlib
import tempfile
import unittest

import test_runner


class TestHarness(unittest.TestCase):
    def test_harmless_dashboard_zero_timeout_is_not_a_failure(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = pathlib.Path(tmp) / "server.log"
            p.write_text(
                "TFTP: rrq=0 timeout=0 err=0\n"
                "Multicast: lastStatus=Success\n", encoding="utf-8"
            )
            self.assertEqual(test_runner._scan_patterns(p)["errors"], [])

    def test_real_timeout_is_still_a_failure(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = pathlib.Path(tmp) / "server.log"
            p.write_text("Network receive timeout=2\n", encoding="utf-8")
            self.assertTrue(test_runner._scan_patterns(p)["errors"])
            p.write_text("Disk write failed: EFI_TIMEOUT\n", encoding="utf-8")
            self.assertTrue(test_runner._scan_patterns(p)["errors"])
            p.write_text("Timeout\n", encoding="utf-8")
            self.assertTrue(test_runner._scan_patterns(p)["errors"])

    def test_server_dhcp_must_start_before_clients_can_be_rx_ready(self):
        # Order is a safety invariant: DHCP must be available to clients, but
        # multicast must never start until both have joined and armed UDP4.
        source = inspect.getsource(test_runner.main)
        self.assertLess(
            source.index('_send_keys(server_sock, "4")'),
            source.index('ready_marker = "Waiting for stream (Calibration Mode or Real Stream)..."'),
        )
        self.assertLess(
            source.index("_wait_tail(client1_stats, ready_marker, timeout_s=75)"),
            source.rindex('_send_keys(server_sock, "s")'),
        )
        self.assertIn("_wait_tail(client2_stats, ready_marker, timeout_s=75)", source)
        self.assertIn('REQUIRED_READY=9', source)
        self.assertIn('WAITING_FOR_READY active=', source)
        self.assertLess(source.index('REQUIRED_READY=9'),
                        source.index('WAITING_FOR_READY active='))
        self.assertLess(source.index('WAITING_FOR_READY active='),
                        source.rindex('_send_keys(server_sock, "s")'))


if __name__ == "__main__":
    unittest.main()
