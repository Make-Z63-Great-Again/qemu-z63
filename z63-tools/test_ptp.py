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
        self.usb.s.gettimeout.return_value = 30.0
        self.usb.seq = 0
        self.usb.bulk_in = lambda *_: struct.pack('<IHHI', 12, 3, ptp.RC_OK, self.camera.tid)
        self.usb.s.recv.side_effect = lambda _: struct.pack('>II40x', 3, self.usb.seq)

    @patch('ptp.time.monotonic')
    def test_empty_urbs_do_not_restart_the_timeout(self, clock):
        clock.return_value = 0

        def empty(*args, **kwargs):
            clock.return_value += 10
            self.assertLessEqual(clock.return_value, 30)
            return 0, b''

        self.usb.submit = Mock(side_effect=empty)
        with self.assertRaises(TimeoutError):
            ptp.UsbIp.bulk_in(self.usb, 1, 512)

    @patch('ptp.time.monotonic', side_effect=[0, 1, 30])
    def test_fragmented_header_has_one_deadline(self, clock):
        self.usb.s.recv.side_effect = [b'a', b'b']
        with self.assertRaises(TimeoutError):
            self.usb.recvn(2)
        self.usb.s.recv.assert_called_once_with(2)
        self.usb.s.settimeout.assert_called_with(30.0)

    def test_split_and_coalesced_ptp_packets(self):
        packet = (struct.pack('<IHHI', 15, 2, 0x1004, 1) + b'abc' +
                  struct.pack('<IHHI', 12, 3, ptp.RC_OK, 1))
        self.usb.bulk_in = Mock(side_effect=[packet[:5], packet[5:]])
        self.assertEqual(self.camera.transaction(0x1004), (ptp.RC_OK, (), b'abc'))

    def test_wrong_transaction_id_stops_session(self):
        self.usb.bulk_in = Mock(return_value=struct.pack('<IHHI', 12, 3, ptp.RC_OK, 9))
        with self.assertRaises(ValueError):
            self.camera.transaction(0x1004)
        self.camera.close()
        self.usb.s.sendall.assert_called_once()
        self.usb.s.close.assert_called_once()

    def test_reply_cannot_exceed_requested_length(self):
        self.usb.s.recv.side_effect = [struct.pack('>II16xI20x', 3, 1, 513)]
        with self.assertRaises(OSError):
            self.usb.submit(1, 1, 512)
        self.usb.s.recv.assert_called_once_with(48)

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
