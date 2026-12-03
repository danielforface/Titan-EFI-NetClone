"""Regression for CI #212: named fleet dashboard rows are not unnamed rows."""
import unittest

from test_runner import _fleet_station_progress


class FleetProgressParserTests(unittest.TestCase):
    def test_two_named_receivers_with_final_flush(self):
        log = (
            "PROVISION_NAME_REGISTERED ip=192.168.10.100 name=LAB-01 readyNamed=2\n"
            "PROVISION_NAME_REGISTERED ip=192.168.10.101 name=LAB-02 readyNamed=2\n"
            "FLEET WRITE PROGRESS: 2 stations incl. WAITING\n"
            "192.168.10.100 LAB-01          [########]  50% WRITING 12 KiB/s\n"
            "192.168.10.101 LAB-02          [########]  50% WRITING 12 KiB/s\n"
            "192.168.10.100 LAB-01          [########] 100% FLUSHED* 12 KiB/s\n"
            "192.168.10.101 LAB-02          [########] 100% FLUSHED* 12 KiB/s\n"
        )
        for ip, name in (("192.168.10.100", "LAB-01"), ("192.168.10.101", "LAB-02")):
            result = _fleet_station_progress(log, ip)
            self.assertEqual(result["registered_name"], [name])
            self.assertEqual(result["samples"], 2)
            self.assertEqual(result["max_percent"], 100)
            self.assertTrue(result["monotonic"])
            self.assertTrue(result["flushed"])

    def test_100_percent_without_flushed_is_not_receipt(self):
        log = ("PROVISION_NAME_REGISTERED ip=192.168.10.100 name=LAB-01 readyNamed=1\n"
               "192.168.10.100 LAB-01 [########] 100% WRITING 0 KiB/s\n")
        self.assertFalse(_fleet_station_progress(log, "192.168.10.100")["flushed"])

    def test_name_mismatch_and_unregistered_name_are_rejected(self):
        log = ("PROVISION_NAME_REGISTERED ip=192.168.10.100 name=LAB-01 readyNamed=1\n"
               "192.168.10.100 LAB-02 [########] 100% FLUSHED* 0 KiB/s\n"
               "192.168.10.101 LAB-02 [########] 100% FLUSHED* 0 KiB/s\n")
        for ip in ("192.168.10.100", "192.168.10.101"):
            result = _fleet_station_progress(log, ip)
            self.assertEqual(result["samples"], 0)
            self.assertFalse(result["flushed"])

    def test_progress_regression_detected(self):
        log = ("PROVISION_NAME_REGISTERED ip=192.168.10.100 name=LAB-01 readyNamed=1\n"
               "192.168.10.100 LAB-01 [########]  90% WRITING 1 KiB/s\n"
               "192.168.10.100 LAB-01 [########]  10% WRITING 1 KiB/s\n")
        self.assertFalse(_fleet_station_progress(log, "192.168.10.100")["monotonic"])


if __name__ == "__main__":
    unittest.main()
