import unittest

from replay_incidents import boot_timeouts


class TimeoutTests(unittest.TestCase):
    def test_timeout_hidden_by_zero_summary(self):
        row = "demo.wlm stage=2 rc=7 ph=4 ms=10551"
        report = boot_timeouts("failed=1 timed_out=0\r\n" + row)
        self.assertEqual(report, {"timeout_rows": [row], "pass": False})

    def test_missing_totals_and_unrelated_failures(self):
        self.assertIsNone(boot_timeouts(None)["pass"])
        self.assertFalse(boot_timeouts("timed_out=1")["pass"])
        self.assertTrue(boot_timeouts("timed_out=0\nother.wlm stage=2 rc=4")["pass"])
