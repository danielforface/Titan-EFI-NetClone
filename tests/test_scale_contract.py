"""Scalability and NACK suppression invariants for UEFI source.

Source guards complement the native C governor tests, the 64/128 receiver
in-process loss tests and the real two-client OVMF disk restore gate.
"""
import pathlib
import unittest

C = (pathlib.Path(__file__).resolve().parents[1] / "NetClonePkg" / "NetCloneApp.c").read_text(encoding="utf-8")


class TestScaleContract(unittest.TestCase):
    def test_128_host_capacity_and_broad_dhcp_pool(self):
        self.assertIn("#define NETCLONE_MAX_CLIENTS 128u", C)
        self.assertIn("#define NETCLONE_MAX_CONCURRENT_TFTP 64u", C)
        self.assertIn("ReadyClients[NETCLONE_MAX_CLIENTS]", C)
        self.assertIn("Leases[NETCLONE_MAX_CLIENTS]", C)
        self.assertIn("Sessions[NETCLONE_MAX_CONCURRENT_TFTP]", C)
        self.assertIn("PoolStart.Addr[3] = 100;", C)
        self.assertIn("PoolEnd.Addr[3] = 240;", C)
        self.assertIn("ReadyCountEntry <= NETCLONE_MAX_CLIENTS", C)
        self.assertIn("RequiredReadyClients = ReadyCountEntry;", C)

    def test_cohort_is_frozen_before_unsafe_data_transfer(self):
        # The server takes an immutable IP snapshot at admission; hosts
        # joining later cannot inject rate feedback or NACK repairs mid-job.
        self.assertIn("STATIC VOID NetCloneFreezeCohort(", C)
        self.assertIn("NetCloneCohortContains(Stats, ClientIp)", C)
        self.assertIn("Stats->AuthorizedClientKeys[", C)
        self.assertIn("Stats->TransferCohortSize = Stats->AuthorizedCount;", C)
        self.assertIn("NcGovMax(Stats->TransferCohortSize, 1u)", C)
        self.assertEqual(C.count("NetCloneFreezeCohort(gServerStats, ReadyClients,"), 2)

    def test_gap_grace_and_only_missing_repair(self):
        self.assertNotIn("NetCloneClientSendNackBurst(", C)
        self.assertEqual(C.count("NetCloneClientSendSelectiveNacks(Udp4, ExpectedSeq,"), 5)
        self.assertIn("NcRepairFirstRequestAfterUs(gNetCloneNackStationKey,FirstMissing)", C)
        self.assertIn("NcRepairJitterUs(gNetCloneNackStationKey,FirstMissing)/4u", C)
        self.assertIn("#define NETCLONE_NACK_BURST_GAP_US 50000ull", C)
        self.assertIn("if (!ReorderValid[Slot] || ReorderSeq[Slot] != Want)", C)
        self.assertIn("Requests < NETCLONE_NACK_BURST_MAX", C)
        self.assertIn("#define NETCLONE_NACK_BURST_MAX 12u", C)
        self.assertIn("gNetCloneNackGapSeq = ~(UINT64)0;", C)

    def test_post_eof_repair_requires_all_receivers_flushed(self):
        self.assertIn("#define NETCLONE_EOF_REPAIR_GRACE_US 120000000ull", C)
        self.assertIn("NetCloneGetTimeUs()<HardDeadlineUs", C)
        self.assertIn("NcRecoveryDrive(&TxService,&FinalRecovery,Seq", C)
        self.assertIn("NetCloneCohortFullyFlushed(Stats)", C)
        self.assertIn("REPAIR_GRACE_EXPIRED: no fleet completion", C)
        self.assertIn("NcProgressIsFlushed(Peer->CommittedBytes", C)

    def test_disk_flush_failure_is_fatal_not_a_success(self):
        self.assertIn("EFI_STATUS FlushStatus = NetCloneDiskFlush(BlockIo);", C)
        self.assertIn("Status = FlushStatus;", C)
        self.assertIn("FINAL DISK FLUSH FAILED", C)
        self.assertNotIn("(VOID) NetCloneDiskFlush(BlockIo);", C)

    def test_feedback_is_from_receiver_not_static_bandwidth_guess(self):
        self.assertIn("NC_GOV_FEEDBACK_MAGIC", C)
        self.assertIn("NcGovReport(&Stats->Governor", C)
        self.assertIn("NcGovTune(&Stats->Governor", C)
        self.assertIn("NcGovTuneBurst(&Stats->Governor", C)
        self.assertIn("S->ReportingClients < S->ExpectedClients", (pathlib.Path(__file__).resolve().parents[1] / "NetClonePkg" / "NetCloneGovernor.h").read_text(encoding="utf-8"))
        self.assertIn("NetCloneClientSendFeedback(", C)


if __name__ == "__main__":
    unittest.main()
