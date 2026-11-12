"""Readiness protocol regressions for the EDK II / QEMU integration contract.

The definitive runtime proof is the two-client OVMF restore and SHA-256 gate.
These tests prevent accidental removal of the explicit READY-before-send safety
barrier and document the exact versioned wire frame for other implementations.
"""
import inspect
import pathlib
import re
import struct
import unittest

import test_runner

SRC = (pathlib.Path(__file__).resolve().parents[1] / "NetClonePkg" / "NetCloneApp.c").read_text(encoding="utf-8")
READY_MAGIC = 0x4E435244  # ASCII NCRD
READY_VERSION = 2


class ReadyContract(unittest.TestCase):
    def test_ready_frame_is_versioned_and_exactly_eight_bytes(self):
        frame = struct.pack(">II", READY_MAGIC, READY_VERSION)
        self.assertEqual(frame, b"NCRD\x00\x00\x00\x02")
        self.assertEqual(len(frame), 8)
        self.assertIn("#define NETCLONE_READY_MAGIC 0x4E435244u", SRC)
        self.assertIn("#define NETCLONE_READY_VERSION 2u", SRC)
        self.assertIn("Rx->DataLength == 8u", SRC)

    def test_ready_is_persistent_and_uses_correct_port(self):
        self.assertIn("#define NETCLONE_READY_PORT 9002u", SRC)
        self.assertIn("NetCloneReadyTouch(Ctx->ReadyClients", SRC)
        self.assertIn("NetCloneReadyActiveCount(", SRC)
        self.assertIn("NETCLONE_READY_TTL_MS 15000u", SRC)
        self.assertIn("NetCloneUdpArmReceive(&ReadyListen)", SRC)
        self.assertIn("if (ActiveReady < RequiredReadyClients)", SRC)
        self.assertIn("WAITING_FOR_READY", SRC)
        self.assertIn("READY_QUORUM_OK", SRC)
        self.assertIn("REQUIRED_READY=", SRC)

    def test_only_ready_v2_clients_join_frozen_transfer_cohort(self):
        # DHCP leases, Windows boots and TFTP requests are not READY.
        self.assertIn("NetCloneReadyActiveCount(", SRC)
        self.assertIn("NetCloneFreezeCohort(", SRC)
        self.assertIn("NetCloneCohortContains(Stats, ClientIp)", SRC)
        self.assertIn("C->ReadySeen = TRUE;", SRC)
        self.assertIn("C->ReadyLastSeenMs = NowMs;", SRC)

    def test_client_announces_after_rx_pump_and_buffers(self):
        # READY messages may only be issued from the active network loop:
        # not immediately on entering restore mode or before allocating RAM.
        run_start = SRC.rindex("STATIC EFI_STATUS NetCloneRun(")
        run = SRC[run_start:]
        self.assertLess(run.index("NetCloneInitPump("), run.index("NetCloneClientSendReady(Udp4)"))
        self.assertLess(run.index("NetCloneAllocAlignedPages("), run.index("NetCloneClientSendReady(Udp4)"))
        self.assertIn("if (!RealStreamStarted &&", run)

    def test_qemu_requires_all_registered_clients_not_just_igmp(self):
        code = inspect.getsource(test_runner.main)
        self.assertLess(code.index('_send_keys(server_sock, "4")'),
                        code.index('_send_keys(server_sock, "n")'))
        self.assertLess(code.index('_send_keys(server_sock, "n")'),
                        code.index('_send_keys(server_sock, "s")'))
        self.assertIn("READY_ACTIVE={args.clients} REQUIRED={args.clients}", code)
        self.assertIn('_wait_tail(server_stats, "READY_QUORUM_OK=", timeout_s=15)', code)
        self.assertIn("raise TimeoutError", code)

    def test_udp_port_filtering_not_promiscuous(self):
        # Dedicated DHCP/ProxyDHCP/TFTP/READY listeners must not contend for
        # every inbound packet; this caused the original broadcast amplification.
        self.assertNotIn("Cfg.AcceptAnyPort = TRUE;", SRC)
        self.assertIn("Cfg.AcceptAnyPort = FALSE;", SRC)
        self.assertIn("Cfg.StationPort = StationPort;", SRC)


if __name__ == "__main__":
    unittest.main()
