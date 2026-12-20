"""Keep the GOP test within the same keyboard contract as operators."""
import unittest
from unittest.mock import Mock, patch

import test_runner as runner


class ProbeSync(unittest.TestCase):
    exit_text = b"TITAN / CONSOLE (explicit G fallback)\r\nChoose an option from the last prompt.\r\nGUI_EXIT_CONSOLE\r\n"

    def test_previous_prompt_cannot_acknowledge_another_exit(self):
        for fragment in (b"", b"GUI_EXIT_CONSOLE", self.exit_text.splitlines()[0],
                         self.exit_text.splitlines()[0] + b"GUI_EXIT_CONSOLE\n" + self.exit_text.splitlines()[1],
                         b"GUI_EXIT_CONSOLE\nTITAN / CONSOLE (explicit G fallback)"):
            with self.subTest(fragment=fragment):
                stats = {"tail": self.exit_text}
                sock = Mock()
                sock.sendall.side_effect = lambda _: stats.update(tail=self.exit_text + fragment)
                with patch.object(runner.time, "monotonic", side_effect=[0, 0.1, 2]), \
                     patch.object(runner.time, "sleep"), self.assertRaises(TimeoutError):
                    runner._leave_gop(sock, stats, 1)
                sock.sendall.assert_called_once_with(b"g")

    def test_single_press_after_guest_acknowledges_exit_and_debounce(self):
        stats = {"tail": self.exit_text}
        sock = Mock()
        sock.sendall.side_effect = lambda _: stats.update(tail=stats["tail"] + self.exit_text)
        with patch.object(runner.time, "monotonic", side_effect=[0, 0.6, 0.6, 0.7]), \
             patch.object(runner.time, "sleep") as delay:
            earliest = runner._leave_gop(sock, stats, 1)
            runner._enter_gop_after_exit(sock, earliest)
            self.assertEqual(delay.call_count, 1)
            self.assertGreaterEqual(delay.call_args.args[0] + 0.7 - 0.6, 0.35)
        self.assertEqual(sock.sendall.call_count, 2)

    def test_no_extra_wait_after_slow_wizard(self):
        sock = Mock()
        with patch.object(runner.time, "monotonic", return_value=1), \
             patch.object(runner.time, "sleep") as delay:
            runner._enter_gop_after_exit(sock, 0.5)
            delay.assert_not_called()
        sock.sendall.assert_called_once_with(b"g")
