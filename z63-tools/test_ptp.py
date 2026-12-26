import os
import struct
import time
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
        self.usb.boot_deadline = time.monotonic() + 180
        self.usb.s.gettimeout.return_value = 30.0
        self.usb.seq = 0
        self.usb.bulk_in = lambda *_: struct.pack('<IHHI', 12, 3, ptp.RC_OK, self.camera.tid)
        self.usb.s.recv.side_effect = lambda _: struct.pack('>II40x', 3, self.usb.seq)

    @patch.dict(os.environ, {}, clear=True)
    @patch('ptp.time.sleep')
    @patch('ptp.time.monotonic', return_value=10.0)
    def test_wait_before_import_without_ptp_replay(self, clock, sleep):
        dev = bytearray(312)
        dev[256:259] = b'1-1'
        dev[311] = 1
        self.usb.s.recv.side_effect = [
            struct.pack('>HHII', 0x111, 5, 0, 0),
            struct.pack('>HHII', 0x111, 5, 0, 1), dev, bytes(4),
            struct.pack('>HHI', 0x111, 3, 0), dev]
        self.usb.import_device()
        ops = [struct.unpack_from('>H', call.args[0], 2)[0]
               for call in self.usb.s.sendall.call_args_list]
        self.assertEqual(ops, [0x8005, 0x8005, 0x8003])
        self.assertEqual(self.usb.boot_deadline, 190.0)
        sleep.assert_called_once()

    @patch.dict(os.environ, {}, clear=True)
    def test_device_list_error_never_imports(self):
        self.usb.s.recv.side_effect = [struct.pack('>HHII', 0x111, 5, 1, 0)]
        with self.assertRaises(OSError):
            self.usb.import_device()
        self.usb.s.sendall.assert_called_once()

    @patch.dict(os.environ, {}, clear=True)
    @patch('ptp.time.sleep')
    @patch('ptp.time.monotonic', return_value=0.0)
    def test_missing_device_closes_without_import(self, clock, sleep):
        self.usb.s.recv.side_effect = [struct.pack('>HHII', 0x111, 5, 0, 0)]
        sleep.side_effect = lambda _: setattr(clock, 'return_value', 180.0)
        with patch('ptp.socket.create_connection', return_value=self.usb.s), self.assertRaises(TimeoutError):
            ptp.UsbIp('fixture:1')
        self.usb.s.sendall.assert_called_once()
        self.usb.s.close.assert_called_once()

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
    @patch('ptp.time.monotonic', return_value=30.0)
    def test_only_first_handshake_waits(self, clock):
        self.usb.boot_deadline = 190.0
        for op in (ptp.OP_GET_DEVICE_INFO, ptp.OP_GET_DEVICE_INFO, ptp.OP_OPEN_SESSION):
            self.camera.transaction(op)
        waits = [c.args[0] for c in self.usb.s.settimeout.call_args_list]
        self.assertEqual(waits, [160, 30, 30, 30, 30, 30])
        self.assertEqual(self.usb.s.sendall.call_count, 3)

    @patch.dict(os.environ, {'PTP_TIMEOUT': '5'})
    @patch('ptp.time.monotonic', return_value=30.0)
    def test_explicit_timeout_wins(self, clock):
        self.usb.s.gettimeout.return_value = 5
        self.usb.s.recv.side_effect = [struct.pack('>HHI', 0x111, 3, 0), bytes(312),
                                       struct.pack('>II40x', 3, 1)]
        self.usb.import_device()
        self.assertEqual(self.usb.s.sendall.call_args.args[0][2:4], b'\x80\x03')
        self.usb.s.settimeout.reset_mock()
        self.camera.open()
        self.assertEqual([c.args[0] for c in self.usb.s.settimeout.call_args_list], [5, 5])

    @patch('ptp.time.monotonic', return_value=179.0)
    def test_no_command_after_late_configuration(self, clock):
        self.usb.boot_deadline = 180.0
        self.usb.control(0, 9, 1, 0, b'')
        self.assertEqual(self.usb.s.settimeout.call_args_list[0].args, (1.0,))
        clock.return_value = 180.0
        with self.assertRaises(TimeoutError):
            self.camera.open()
        self.usb.s.sendall.assert_called_once()
        self.usb.s.close.assert_called_once()

    @patch.dict(os.environ, {}, clear=True)
    def test_timeout_closes_without_replay(self):
        self.usb.s.recv.side_effect = TimeoutError
        with self.assertRaises(TimeoutError):
            self.camera.open()
        self.usb.s.sendall.assert_called_once()
        self.usb.s.close.assert_called_once()
