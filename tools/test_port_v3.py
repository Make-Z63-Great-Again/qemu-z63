"""Host-only regression cases for the asynchronous Port probe."""
import struct
import unittest
from unittest.mock import Mock

from port_v3 import (CTRL, MENU_MAGIC, WORKER_MAGIC, PortProbe, check_bootrec,
                     check_off, check_ready, layout, workers)


class PortTests(unittest.TestCase):
    def setUp(self):
        image = struct.pack("<4sII", b"FNP1", 3, 144)
        image += struct.pack("<14I", MENU_MAGIC, 4, 21216, 64, 96, 92, 100, 21096, 20992,
                             21000, 21056, 21088, 21032, 2976)
        image += struct.pack("<10I", 0x46585336, 3, 21152, 208, 212, 216, 200, 204, 220, 20)
        boot = struct.pack("<4sIII", b"FNB3", 72496, 72744, 72800)
        self.probe = PortProbe.__new__(PortProbe)
        self.probe.offsets = layout(image, boot)
        self.probe.cycles = 0
        self.probe.early = False
        self.probe.expected = 1
        self.image, self.boot = image, boot

    def test_unknown_layout(self):
        for image, boot in [(self.image * 2, self.boot), (self.image, self.boot[:-1]),
                            (self.image.replace(b"FNP1", b"xxxx"), self.boot)]:
            with self.assertRaises(ValueError):
                layout(image, boot)

    def test_physical_state_uses_both_pointer_words(self):
        q = Mock()
        mem = {CTRL: [4, 0x222a, 0x10000, 10, 0, 8, 0, 3] + [0] * 10,
               0x10040: [MENU_MAGIC, 1, 1, 0, 0, 0, 0, 1, 2, 0],
               0x10000 + 21096: [1] + [0] * 7 + [1, 0],
               0x10000 + 21152: [0x20000, 10],
               0x20000 + 72496 + 200: [0, 0, 4, 1, 0, 0],
               0x10000 + 20992: [0x40000, 10], 0x40000: [0x50000, 10],
               0x50000: [WORKER_MAGIC, 2, 0]}

        def read(addr, n, physical=False):
            self.assertEqual(physical, addr != CTRL)
            return mem[addr - 0xa00000000 if physical else addr][:n]

        q.mem.side_effect = read
        self.assertTrue(self.probe(q, 1, 0)["pass"])
        mem[CTRL][1] &= ~0x2000
        self.assertFalse(self.probe(q, 1, 0)["pass"])
        mem[CTRL][1] |= 0x2000
        mem[0x50000][1] = 5
        self.assertFalse(self.probe(q, 1, 0)["pass"])

    def test_worker_table_rejects_aliases_and_unbounded_counts(self):
        q = Mock()
        q.mem.side_effect = [[4096, 10] * 2, [WORKER_MAGIC, 2, 0], [WORKER_MAGIC, 2, 0]]
        with self.assertRaises(ValueError):
            workers(q, 0xa00002000, 2)
        with self.assertRaises(ValueError):
            workers(q, 0xa00002000, 0xffffffff)

    def test_short_control_read_is_retried_without_reusing_old_words(self):
        q = Mock()
        q.mem.side_effect = [[4], [], [3, 8]]
        self.assertEqual(self.probe.control(q, 2), [3, 8])

    def test_deferred_attach_is_only_valid_after_deliberate_shutdown(self):
        q = Mock()
        ctrl = [4, 0x2222, 0x10000, 10, 0, 9, 13, 3] + [0] * 10
        q.mem.return_value = ctrl
        with self.assertRaisesRegex(RuntimeError, "unexpected loader"):
            self.probe.sample(q, interrupted=True)
        self.probe.early = True
        with self.assertRaisesRegex(RuntimeError, "unexpected loader"):
            self.probe.sample(q)
        ctrl[6] = 7
        with self.assertRaisesRegex(RuntimeError, "unexpected loader"):
            self.probe.sample(q, interrupted=True)

    def test_ready_does_not_hide_budget_failure_or_missing_menu(self):
        state = dict(loader_phase=4, gate=0x222a, epoch=8, startup_phase=4, startup_error=0,
                     activation=1, phase=2, error=0, menu_attached=1, boot_settled=1,
                     modules=31, workers=[[2, 0]] * 31)
        check_ready(state, 31)
        for change in (dict(workers=[[2, 0]] * 29 + [None, None]), dict(menu_attached=0),
                       dict(gate=0x222e), dict(startup_phase=2), dict(epoch=5)):
            with self.assertRaises(RuntimeError):
                check_ready(dict(state, **change), 31)

    def test_shutdown_needs_current_epoch_and_parked_workers(self):
        before = dict(warm_count=1, state=123, base=456, modules=1, epoch=8)
        off = dict(before, startup_phase=5, startup_error=0, epoch=13, done=12,
                   armed=1, exited=1, menu_attached=0, workers=[[4, 0]])
        check_off(before, off)
        for change in (dict(done=4), dict(startup_error=7), dict(workers=[[2, 0]]),
                       dict(armed=0), dict(state=987), dict(warm_count=2)):
            with self.assertRaises(RuntimeError):
                check_off(before, dict(off, **change))

    def test_stale_truncated_and_rejected_menu_records(self):
        text = ("v1 warm cycle=2 source=BOOTPKG.BIN\ncount=1 worker=2:active\n"
                "#1 example load=0/ok worker=2 rc=0/ok rows=2 menu=0/ok\n")
        self.assertEqual(check_bootrec(text, 2, 1), [])
        self.assertTrue(check_bootrec(text, 1, 1))
        self.assertTrue(check_bootrec(text.split("#")[0], 2, 1))
        self.assertTrue(check_bootrec(text.replace("menu=0/ok", "menu=4/full"), 2, 1))
