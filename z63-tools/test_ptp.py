import os
import struct
import unittest
from unittest.mock import Mock, patch

import ptp


class ColdBootTest(unittest.TestCase):
    def setUp(self):
        self.camera = ptp.Ptp.__new__(ptp.Ptp)
        self.camera.tid = 0
        self.camera.ep_out = 2
        self.camera.ep_in = 1
        self.usb = self.camera.u = ptp.UsbIp.__new__(ptp.UsbIp)
        self.usb.s = Mock()
        self.usb.seq = 0
        self.usb.bulk_in = lambda *_: struct.pack('<IHHI', 12, 3, ptp.RC_OK, self.camera.tid)
        self.usb.s.recv.side_effect = lambda _: struct.pack('>II40x', 3, self.usb.seq)

    @patch.dict(os.environ, {}, clear=True)
    @patch('ptp.select.select')
    def test_only_first_handshake_waits(self, wait):
        wait.return_value = ([self.usb.s], [], [])
        for op in (ptp.OP_GET_DEVICE_INFO, ptp.OP_GET_DEVICE_INFO, ptp.OP_OPEN_SESSION):
            self.camera.transaction(op)
        wait.assert_called_once_with([self.usb.s], [], [], 180)
        self.assertEqual(self.usb.s.sendall.call_count, 3)

    @patch.dict(os.environ, {'PTP_TIMEOUT': '5'})
    @patch('ptp.select.select')
    def test_explicit_timeout_wins(self, wait):
        self.camera.open()
        wait.assert_not_called()

    @patch.dict(os.environ, {}, clear=True)
    @patch('ptp.select.select', return_value=([], [], []))
    def test_timeout_closes_without_replay(self, wait):
        with self.assertRaises(TimeoutError):
            self.camera.open()
        self.usb.s.sendall.assert_called_once()
        self.usb.s.close.assert_called_once()
