import importlib.util
import tempfile
from unittest.mock import Mock, patch
import unittest
from pathlib import Path

from replay_incidents import qc


class ParityTests(unittest.TestCase):
    def test_budget(self):
        row = "NVME_IO seq=1 op=R lba=23 bytes=4096 seek=1 wait_us=1 service_us=200"
        font = "font_opens=1 reads=9 open_ms=3 seek_ms=4"
        self.assertTrue(qc.io_report(row, None, [1, 4096])["pass"])
        self.assertEqual(qc.io_report(row, font, None)["guest_font_open_seek_ms"], 7)
        for limits in ([0, 4096], [1, 4095], [1, 4096, 1000]):
            self.assertFalse(qc.io_report(row, font, limits)["pass"])
        self.assertFalse(qc.io_report(row, None, [1, 4096, 0])["pass"])
        for log in ("", row + "\n" + row, row + "\nNVME_IO seq=2"):
            self.assertFalse(qc.io_report(log, font, None)["pass"])

    def test_dcim(self):
        with tempfile.TemporaryDirectory() as tmp:
            card = Path(tmp) / "card.raw"
            flow = qc.load_flow()
            flow.build_mbr_exfat({"TEST": b"ok"}, card, populated=True)
            files = flow.exfat_files(card)
            self.assertEqual(len(files), 3073)
            self.assertEqual(files["DCIM/107NZ63/DSC_0383.JPG"], b"dcim")
            self.assertEqual(files["TEST"], b"ok")

    def test_gated(self):
        from port_v3 import check_gated
        text = ("v1 cold cycle=0 source=BOOTPKG.BIN\ncount=2 worker=2:active\n"
                "#1 a load=0/ok worker=2 rc=0/ok rows=2 menu=0/ok\n"
                "#2 b load=12/empty worker=0 rows=0 menu=0/ok\n")
        live = {"workers": [[2, 0]]}
        self.assertEqual(check_gated(text, live, 1), [])
        self.assertTrue(check_gated(text, {"workers": [None, [2, 0]]}, 1))
        self.assertTrue(check_gated(text.replace("12/empty", "7/timeout"), live, 1))
        self.assertTrue(check_gated(None, live, 1))

    def test_stale_reset(self):
        from port_v3 import PortProbe
        p = PortProbe.__new__(PortProbe)
        p.reset_cycles = 1
        q = Mock()
        q.cmd.return_value = {"running": False, "status": "shutdown"}
        q.mem.return_value = [4, 0, 0, 0, 0, 8, 0]
        rows = []
        with patch("port_v3.time.monotonic", side_effect=[0, 0, 0, 0, 2]), \
                patch("port_v3.time.sleep"), self.assertRaisesRegex(RuntimeError, "fresh phase"):
            p.system_cycles(q, 1, 0, 1, rows)
        self.assertFalse(rows[0]["pass"])

    @staticmethod
    def sapp():
        spec = importlib.util.spec_from_file_location("sapp_probe", qc.ROOT / "z63-tools/sapp_probe.py")
        probe = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(probe)
        return probe

    def test_sapp_requires_real_read(self):
        probe = self.sapp()
        ready = [{"mount": 2, "boot_mount": 2, "card": 4}]
        read = "Z63_SAPP_IO q=1 op=2 lba=0 nlb=1 status=0"
        with patch("builtins.print"):
            self.assertEqual(probe.check_media(ready, [read], True), 0)
            self.assertEqual(probe.check_media(ready, [], True), 1)
            self.assertEqual(probe.check_media([], [read], True), 1)
            self.assertEqual(probe.check_media([dict(ready[0], card=2)], [read], True), 1)
            self.assertEqual(probe.check_media(ready, [read, read[:-1] + "2"], True), 1)

    def test_exec_order(self):
        from audit_exec import audit
        write = '0, 0x100, 0x0, "str w1, [x0]", store, 0x2000, ram, x0 -> 0x8000'
        execute = '0, 0x8000, 0x0, "nop"'
        flush = [f'0, 0x100, 0x0, "{s}"' for s in
                 ("dc cvau, x0", "dsb ish", "ic ivau, x0", "dsb ish", "isb")]
        def check(lines):
            return audit(lines, 0x8000, 0x2000, 64)["pass"]
        self.assertTrue(check([write, *flush, execute]))
        for i in range(5):
            self.assertFalse(check([write, *flush[:i], *flush[i+1:], execute]))
        self.assertFalse(check([write, *flush, write, execute]))
        self.assertFalse(check([write, *flush]))
        with self.assertRaises(ValueError):
            check([write, "1" + execute[1:]])

    def test_stack_guard(self):
        from port_v3 import check_guards, workers, WORKER_MAGIC
        q = Mock()
        def sample(line):
            guards = {}
            q.mem.side_effect = [[4096, 10], [WORKER_MAGIC, 2, 0], [32768, 10, 0, 32768], line]
            workers(q, 0xa00002000, 1, guards)
            return guards
        stable = sample([0] * 32)
        check_guards(stable, sample([0] * 32))
        for offset, message in ((15, "guard"), (16, "bottom")):
            line = [0] * 32
            line[offset] = 1
            with self.assertRaisesRegex(RuntimeError, message):
                check_guards(stable, sample(line))

    def test_watchdog(self):
        import json
        flow = qc.load_flow()
        q = Mock()
        q.cmd.side_effect = [{}, [{"cpu-index": 0}], "PC=1010 X29=0000000a00004000", {}, {}]
        q.mem.return_value = [0x4000, 10, 0x45, 1]
        with tempfile.TemporaryDirectory() as tmp:
            flow.watchdog_snapshot(q, Path(tmp))
            report = json.loads((Path(tmp) / "watchdog.json").read_text())
        self.assertEqual(report[0]["frames"], ["0x100000045"])
        self.assertEqual(q.cmd.call_args_list[-2].args, ("system_reset",))

    def test_bad_options(self):
        import argparse
        ap = argparse.ArgumentParser()
        qc.add_io_options(ap)
        ap.set_defaults(timeout=2, icount=0, fs="fat32")
        for args in (["--mttcg"], ["--watchdog", "2"], ["--io-budget", "1,-2"], ["--populated"]):
            with self.assertRaises(SystemExit), patch("sys.stderr"):
                qc.parse_io(ap, ap.parse_args(args))

    def test_sap_reply(self):
        import struct
        import zlib
        probe = self.sapp()
        nonce = b"01234567"
        payload = bytes(4) + nonce + bytes(12)
        head = struct.pack("<BBBBHHI", 1, 241, 128, 0, 1, len(payload), zlib.crc32(payload))
        frame = head + struct.pack("<I", zlib.crc32(head)) + payload
        usb = Mock()
        usb.bulk_in.side_effect = [frame[:10], frame[10:18], frame[18:]]
        self.assertEqual(probe.sap_reply(usb, 1, 1, nonce), (0, payload))
        for broken in (bytes(16), frame[:-1] + bytes([1]), frame[1:]):
            usb.bulk_in.side_effect = [broken]
            with self.assertRaises(ValueError):
                probe.sap_reply(usb, 1, 1, nonce)
        usb.bulk_in.side_effect = [frame]
        with self.assertRaises(ValueError):
            probe.sap_reply(usb, 1, 1, bytes(8))

    def test_sapp_identity_and_revert(self):
        probe = self.sapp()
        probe.ensure_identity([{"fw": "Ver.02.01.i0"}])
        for wbs in ([], [{"fw": "Ver.02.02.i0"}], [{}, {}]):
            with self.assertRaises(ValueError):
                probe.ensure_identity(wbs)
        with tempfile.TemporaryDirectory() as tmp, patch("builtins.print"):
            d = Path(tmp)
            for name, value in (("private.rom", b"a"), ("after.rom", b"b"), ("base", b"b"),
                                ("nand.img", b"SAPHIST2"), ("before", b"")):
                (d / name).write_bytes(value)
            self.assertEqual(probe.check_changes(d, d / "before", None), 0)
            self.assertEqual(probe.check_changes(d, d / "before", d / "base"), 0)
            self.assertEqual(probe.check_changes(d, d / "before", d / "private.rom"), 1)
            self.assertEqual(probe.check_changes(d, d / "nand.img", None), 1)
