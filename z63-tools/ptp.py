#!/usr/bin/env python3
"""PTP to the Nikon Z 6III machine over its USB/IP server (-machine usbip=).

    ptp.py <server> info                 GetDeviceInfo, storages
    ptp.py <server> ls                   every object: handle, size, name
    ptp.py <server> get <handle> <file>  GetObject
    ptp.py <server> get-latest <dir>     the newest image, by handle
    ptp.py <server> capture [<dir>]      release; the new image(s) to <dir>
    ptp.py <server> raw <opcode> [p...]  one operation, its response

<server> is what usbip= was given: a unix socket path, unix:<path>, or
host:port. USB enumeration and the first GetDeviceInfo or OpenSession
bulk OUT share a 180 s startup window. Other replies use 30 s. Setting
$PTP_TIMEOUT skips enumeration polling and sets the I/O timeout.
A cold boot needs a virtual NAND
provisioned with the matching Linux image even if USB already enumerates.
This client speaks the same USB/IP
protocol as Linux vhci-hcd. It handles descriptors, SET_CONFIGURATION and
PTP containers on the Still Image interface's bulk endpoints directly.
On Linux, `usbip attach -r <host> -b 1-1` (with
usbip=tcp:<addr>:3240) and gphoto2 should do the same; that is not tried.

`capture` is Nikon's InitiateCaptureRecInMedia (0x9207: no AF, to the
card), retried while the camera says busy, then DeviceReady (0x90C8) and
the object list until the new image is in it. On this machine a release only completes with Custom Settings
d6 Shutter type = Electronic shutter, which does not persist across boots.
"""
import os
import socket
import struct
import sys
import time

USBIP_VERSION = 0x0111
BUSID = b"1-1"

# PTP
PTP_CMD, PTP_DATA, PTP_RESP = 1, 2, 3
OP_GET_DEVICE_INFO = 0x1001
OP_OPEN_SESSION = 0x1002
OP_CLOSE_SESSION = 0x1003
OP_GET_STORAGE_IDS = 0x1004
OP_GET_STORAGE_INFO = 0x1005
OP_GET_OBJECT_HANDLES = 0x1007
OP_GET_OBJECT_INFO = 0x1008
OP_GET_OBJECT = 0x1009
OP_NIKON_DEVICE_READY = 0x90C8
OP_NIKON_CAPTURE_REC_IN_MEDIA = 0x9207
RC_OK = 0x2001
RC_DEVICE_BUSY = 0x2019
RC_SESSION_OPEN = 0x201E


class UsbIp:
    def __init__(self, where):
        if where.startswith("unix:"):
            where = where[5:]
        if where.startswith("tcp:"):
            where = where[4:]
        if "/" in where or not ":" in where:
            self.s = socket.socket(socket.AF_UNIX)
            self.s.connect(where)
        else:
            host, port = where.rsplit(":", 1)
            self.s = socket.create_connection((host, int(port)))
        try:
            self.s.settimeout(float(os.environ.get("PTP_TIMEOUT", "30")))
            self.seq = 0
            self.import_device()
        except BaseException:
            self.s.close()
            raise

    def recvn(self, n, deadline=None):
        timeout = self.s.gettimeout()
        if deadline is None:
            deadline = time.monotonic() + timeout
        buf = bytearray()
        try:
            while len(buf) < n:
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    raise TimeoutError("USB/IP reply timed out")
                self.s.settimeout(remaining)
                chunk = self.s.recv(n - len(buf))
                if not chunk:
                    raise IOError("USB/IP server closed the connection")
                buf.extend(chunk)
        finally:
            self.s.settimeout(timeout)
        return bytes(buf)

    def import_device(self):
        self.boot_deadline = None
        end = None
        if "PTP_TIMEOUT" not in os.environ:
            self.boot_deadline = time.monotonic() + 180
            # A QEMU listener can be up before the camera has enumerated.
            while True:
                now = time.monotonic()
                if now >= self.boot_deadline:
                    raise TimeoutError("no camera enumerated on USB/IP")
                end = min(self.boot_deadline, now + self.s.gettimeout())
                self.s.sendall(struct.pack(">HHI", USBIP_VERSION, 0x8005, 0))
                ver, op, status, count = struct.unpack(">HHII", self.recvn(12, end))
                if (ver, op, status) != (USBIP_VERSION, 5, 0) or count > 1:
                    raise IOError("invalid QEMU USB/IP device list")
                if count:
                    dev = self.recvn(312, end)
                    if dev[256:288].rstrip(b"\0") != BUSID:
                        raise IOError("unexpected USB/IP bus id")
                    self.recvn(4 * dev[311], end)
                    break
                time.sleep(min(0.25, max(0, self.boot_deadline - time.monotonic())))
        self.s.sendall(struct.pack(">HHI", USBIP_VERSION, 0x8003, 0) +
                       BUSID.ljust(32, b"\0"))
        ver, code, status = struct.unpack(">HHI", self.recvn(8, end))
        if (ver, code, status) != (USBIP_VERSION, 3, 0):
            raise IOError("import refused -- is the camera on the bus?")
        dev = self.recvn(312, end)
        self.vid, self.pid = struct.unpack(">HH", dev[300:304])

    def submit(self, ep, direction, length=0, setup=b"\0" * 8, data=b"", *, boot=False, deadline=None):
        """ep: endpoint number; direction 1 = IN. Returns (status, data)."""
        self.seq += 1
        hdr = struct.pack(">IIIII", 1, self.seq, 0x00010002, direction, ep)
        amount = length if direction else len(data)
        hdr += struct.pack(">IiiiI", 0, amount, 0, 0, 0) + setup
        if self.boot_deadline is not None and (boot or ep == 0):
            now = time.monotonic()
            deadline = self.boot_deadline if boot else min(self.boot_deadline, now + self.s.gettimeout())
            if now >= deadline:
                raise TimeoutError("USB/IP startup deadline expired before the first command")
        if ep:
            self.boot_deadline = None
        self.s.sendall(hdr + (data if not direction else b""))
        try:
            r = self.recvn(48, deadline)
        except TimeoutError as exc:
            if boot:
                raise TimeoutError("PTP startup timed out waiting for bulk OUT. Check the guest Linux image.") from exc
            raise
        cmd, seq = struct.unpack_from(">II", r)
        status, actual = struct.unpack_from(">ii", r, 20)
        if cmd != 3 or seq != self.seq or not 0 <= actual <= amount:
            raise IOError("USB/IP reply identity or length differs")
        return status, self.recvn(actual, deadline) if direction and actual else b""

    def control(self, bmRequestType, bRequest, wValue, wIndex, data_or_len):
        setup_in = bmRequestType & 0x80
        length = data_or_len if setup_in else len(data_or_len)
        setup = struct.pack("<BBHHH", bmRequestType, bRequest, wValue,
                            wIndex, length)
        st, d = self.submit(0, 1 if setup_in else 0, length, setup,
                            b"" if setup_in else data_or_len)
        if st:
            raise IOError("control request %02x/%02x failed: %d" %
                          (bmRequestType, bRequest, st))
        return d

    def bulk_out(self, ep, data, *, boot=False):
        st, _ = self.submit(ep, 0, data=data, boot=boot)
        if st:
            raise IOError("bulk OUT ep %d failed: %d" % (ep, st))

    def bulk_in(self, ep, length):
        deadline = time.monotonic() + self.s.gettimeout()
        while time.monotonic() < deadline:
            st, data = self.submit(ep, 1, length, deadline=deadline)
            if st:
                raise IOError("bulk IN ep %d failed: %d" % (ep, st))
            if data:
                return data
        raise TimeoutError("PTP bulk IN timed out waiting for data")


class Ptp:
    tainted = False

    def __init__(self, where):
        self.u = UsbIp(where)
        dev = self.u.control(0x80, 6, 0x0100, 0, 18)
        cfg = self.u.control(0x80, 6, 0x0200, 0, 9)
        total = struct.unpack("<H", cfg[2:4])[0]
        cfg = self.u.control(0x80, 6, 0x0200, 0, total)
        self.ep_in = self.ep_out = self.ep_int = None
        self.config = cfg[5]
        i, still = 0, False
        while i + 2 <= len(cfg) and cfg[i]:
            ln, ty = cfg[i], cfg[i + 1]
            if ty == 4:                       # interface
                still = cfg[i + 5] == 6 or (cfg[i + 5] == 0xff and
                                             self.ep_in is None)
                self.iface = cfg[i + 2]
            elif ty == 5 and still:           # endpoint
                addr, attr = cfg[i + 2], cfg[i + 3] & 3
                if attr == 2 and addr & 0x80:
                    self.ep_in = addr & 0x0f
                elif attr == 2:
                    self.ep_out = addr & 0x0f
                elif attr == 3:
                    self.ep_int = addr & 0x0f
            i += ln
        if self.ep_in is None or self.ep_out is None:
            raise IOError("no Still Image interface with two bulk endpoints")
        self.u.control(0x00, 9, self.config, 0, b"")
        self.tid = 0
        self.vid, self.pid = struct.unpack("<HH", dev[8:12])

    def transaction(self, op, params=(), data=None, want_data=True):
        if self.tainted:
            raise RuntimeError("PTP transport closed or uncertain")
        try:
            return self._exchange(op, params, data)
        except BaseException:
            self.tainted = True
            self.u.s.close()
            raise

    def _exchange(self, op, params, data):
        self.tid += 1
        cmd = struct.pack("<IHHI", 12 + 4 * len(params), PTP_CMD, op,
                          self.tid) + b"".join(struct.pack("<I", p)
                                               for p in params)
        boot = (self.tid == 1 and op in (OP_GET_DEVICE_INFO, OP_OPEN_SESSION)
                and data is None and self.u.boot_deadline is not None)
        self.u.bulk_out(self.ep_out, cmd, boot=boot)
        if data is not None:
            self.u.bulk_out(self.ep_out, struct.pack(
                "<IHHI", 12 + len(data), PTP_DATA, op, self.tid) + data)
        payload = None
        buf = bytearray()
        while True:
            while len(buf) < 12:
                buf.extend(self.u.bulk_in(self.ep_in, 512 * 1024))
            ln, ty, code, tid = struct.unpack_from("<IHHI", buf)
            if tid != self.tid or ln < 12:
                raise ValueError("PTP response identity or length differs")
            if ty == PTP_DATA:
                if code != op or payload is not None or data is not None:
                    raise ValueError("unexpected PTP data container")
            elif ty != PTP_RESP or ln > 32 or (ln - 12) % 4:
                raise ValueError("invalid PTP response")
            while len(buf) < ln:
                buf.extend(self.u.bulk_in(self.ep_in, min(ln - len(buf), 4 << 20)))
            if ty == PTP_DATA:
                payload = bytes(memoryview(buf)[12:ln])
                del buf[:ln]
                continue
            if len(buf) != ln:
                raise ValueError("unsolicited PTP data after response")
            rparams = struct.unpack_from("<%dI" % ((ln - 12) // 4), buf, 12)
            return code, rparams, payload or b""

    def open(self):
        code, _, _ = self.transaction(OP_OPEN_SESSION, (1,))
        if code not in (RC_OK, RC_SESSION_OPEN):
            raise IOError("OpenSession: 0x%04x" % code)

    def close(self):
        if not self.tainted:
            self.transaction(OP_CLOSE_SESSION)


def ptp_string(b, o):
    n = b[o]
    s = b[o + 1:o + 1 + 2 * n].decode("utf-16-le", "replace").rstrip("\0")
    return s, o + 1 + 2 * n


def ptp_array(b, o, fmt="I"):
    n = struct.unpack_from("<I", b, o)[0]
    w = struct.calcsize(fmt)
    return list(struct.unpack_from("<%d%s" % (n, fmt), b, o + 4)), \
        o + 4 + n * w


def device_info(b):
    o = 8
    o += 0  # standard version, vendor extension id/version
    std, vext, vver = struct.unpack_from("<HIH", b, 0)
    o = 8
    ext, o = ptp_string(b, o)
    o += 2                                     # functional mode
    ops, o = ptp_array(b, o, "H")
    events, o = ptp_array(b, o, "H")
    props, o = ptp_array(b, o, "H")
    capf, o = ptp_array(b, o, "H")
    imgf, o = ptp_array(b, o, "H")
    manuf, o = ptp_string(b, o)
    model, o = ptp_string(b, o)
    version, o = ptp_string(b, o)
    serial, o = ptp_string(b, o)
    return dict(manufacturer=manuf, model=model, version=version,
                serial=serial, extension=ext, operations=ops)


def object_info(b):
    storage, fmt, prot, size = struct.unpack_from("<IHHI", b, 0)
    name, o = ptp_string(b, 52)
    return dict(storage=storage, format=fmt, size=size, name=name)


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    where, verb = sys.argv[1], sys.argv[2]
    p = Ptp(where)
    print("camera %04x:%04x, Still Image interface %d, bulk in %d out %d" %
          (p.vid, p.pid, p.iface, p.ep_in, p.ep_out))
    if verb == "raw":
        op = int(sys.argv[3], 0)
        params = [int(a, 0) for a in sys.argv[4:]]
        if op != OP_GET_DEVICE_INFO:
            p.open()
        code, rp, data = p.transaction(op, params)
        print("response 0x%04x params %s, %d data bytes" %
              (code, [hex(x) for x in rp], len(data)))
        sys.stdout.write(data[:256].hex(" ") + "\n")
        return
    code, _, data = p.transaction(OP_GET_DEVICE_INFO)
    info = device_info(data)
    if verb == "info":
        print("%s %s, firmware %s, serial %s" % (info["manufacturer"],
              info["model"], info["version"], info["serial"]))
        print("%d operations: %s" % (len(info["operations"]),
              " ".join("%04x" % x for x in info["operations"])))
    p.open()
    try:
        code, _, data = p.transaction(OP_GET_STORAGE_IDS)
        storages, _ = ptp_array(data, 0)
        if verb == "info":
            print("storages:", " ".join("%08x" % s for s in storages))
            return
        code, _, data = p.transaction(OP_GET_OBJECT_HANDLES,
                                      (0xffffffff, 0, 0))
        handles, _ = ptp_array(data, 0)
        if verb == "ls":
            for h in handles:
                _, _, d = p.transaction(OP_GET_OBJECT_INFO, (h,))
                oi = object_info(d)
                print("%08x %10d %04x %s" % (h, oi["size"], oi["format"],
                                             oi["name"]))
        elif verb == "capture":
            for _ in range(10):
                code, _, _ = p.transaction(OP_NIKON_CAPTURE_REC_IN_MEDIA,
                                           (0xffffffff, 0))
                if code != RC_DEVICE_BUSY:
                    break
                time.sleep(2)
            if code != RC_OK:
                sys.exit("InitiateCaptureRecInMedia: 0x%04x" % code)
            new = []
            for _ in range(60):             # until the image is listed
                time.sleep(1)
                code, _, _ = p.transaction(OP_NIKON_DEVICE_READY)
                if code != RC_OK:
                    continue
                _, _, data = p.transaction(OP_GET_OBJECT_HANDLES,
                                           (0xffffffff, 0, 0))
                after, _ = ptp_array(data, 0)
                new = [(h, object_info(p.transaction(OP_GET_OBJECT_INFO,
                                                     (h,))[2]))
                       for h in after if h not in handles]
                new = [(h, oi) for h, oi in new if oi["format"] != 0x3001]
                if new:
                    break
            else:
                sys.exit("no new image after 60 s (DeviceReady 0x%04x)" %
                         code)
            for h, oi in new:
                print("%08x %10d %s" % (h, oi["size"], oi["name"]))
                if len(sys.argv) > 3:
                    _, _, d = p.transaction(OP_GET_OBJECT, (h,))
                    out = os.path.join(sys.argv[3], oi["name"])
                    with open(out, "wb") as f:
                        f.write(d)
                    print("  -> %s (%d bytes)" % (out, len(d)))
        elif verb in ("get", "get-latest"):
            if verb == "get":
                h, out = int(sys.argv[3], 16), sys.argv[4]
            else:
                images = [h for h in handles
                          if object_info(p.transaction(
                              OP_GET_OBJECT_INFO, (h,))[2])["format"]
                          not in (0x3001,)]
                if not images:
                    sys.exit("no images")
                h = images[-1]
                _, _, d = p.transaction(OP_GET_OBJECT_INFO, (h,))
                out = os.path.join(sys.argv[3], object_info(d)["name"])
            code, _, data = p.transaction(OP_GET_OBJECT, (h,))
            if code != RC_OK:
                sys.exit("GetObject: 0x%04x" % code)
            with open(out, "wb") as f:
                f.write(data)
            print("%08x -> %s (%d bytes)" % (h, out, len(data)))
    finally:
        p.close()


if __name__ == "__main__":
    main()
