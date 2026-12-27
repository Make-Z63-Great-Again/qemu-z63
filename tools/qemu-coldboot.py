#!/usr/bin/env python3
"""One QEMU cold boot of a Fenestra card package directory (virtual card only).

Reuses z63-tools/fenestra_flow.py for install/card helpers and the QMP probe.
Prints one JSON summary; exit 0 only when phase==4, result==0 and the guest
serial log has no exception.

The default virtual card is exFAT (the format real CFexpress cards use). The
stock directory-next code only returns long names from exFAT entries; on a
FAT32 card it skips 0x0F LFN entries and reports 8.3 short names, so Port's
catalog only accepts the three short-named .wlm files. Use --fs fat32 to build
the old FAT32 card for comparison.

--inject-app-ready: after READY (phase==4), wait for CPU0 to reach its idle WFI
loop, then write {event=0x14 APP_READY} into the control page alias and call
the stock Sysc system_dispatch(msg, sync=1) from that idle context through
QEMU's gdbstub. Port.c only runs its APP_READY branch when the stock RTOS
dispatches that event; the QEMU model does not do that by itself. The call
uses CPU0's own idle stack and a return breakpoint, restores registers and
detaches with "D;1", then lets the guest run so card writes land. For the
d7f5a02 baseline this exposes the #29 fault as a serial Data abort
(FAR=0x70001008, X24=0x401701c8); fixed packages complete without exceptions.
--master N: additionally call fx_z63_fenestra_gate_set_master(state, N), the
exact call the Fenestra menu master row makes (N=0 must rewrite GATE.CFG).
"""
import argparse
import importlib.util
import json
import os
import re
import shutil
import socket
import struct
import subprocess
import sys
import time
import warnings
from pathlib import Path

warnings.filterwarnings("ignore")

ROOT = Path(__file__).resolve().parents[1]
FLOW = Path(os.environ.get("FENESTRA_FLOW", ROOT / "z63-tools" / "fenestra_flow.py"))
FIXTURES = Path(os.environ["FENESTRA_FIXTURES"]) if os.environ.get("FENESTRA_FIXTURES") else None
QEMU = Path(os.environ["FENESTRA_QEMU"]) if os.environ.get("FENESTRA_QEMU") else None
CTRL = 0x401ff000            # boot control page (phase, gate, port_state ptr, alias_va)
STOCK_DISPATCH = 0x40d66ef0  # Sysc system_dispatch(message, sync); hooked by the loader
IDLE_PC = 0x40190bd8         # CPU0 idle task WFI (x30=0x40190b80)
APP_READY_EVENT = 0x14       # stock Sysc APP_READY event id
MSG_OFFSET = 0x900           # message scratch area above the ctrl page alias
PART_LBA = 63


def load_flow():
    if not FLOW.is_file():
        raise SystemExit("missing FENESTRA_FLOW or repository flow: %s" % FLOW)
    spec = importlib.util.spec_from_file_location("fenestra_flow", FLOW)
    flow = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(flow)
    return flow


def fat32_files(image_path, part_lba=PART_LBA):
    """{dir/name: bytes} of everything on a FAT virtual card, via pyfatfs."""
    from pyfatfs.PyFatFS import PyFatFS
    fs = PyFatFS(str(image_path), offset=part_lba * 512, read_only=True)
    out = {}
    try:
        for root, _dirs, files in fs.walk():
            base = root.rstrip("/")
            for info in files:
                out[(base + "/" + info.name).lstrip("/")] = fs.readbytes(base + "/" + info.name)
    finally:
        fs.close()
    return out


def card_files(image_path, part_lba=PART_LBA, flow=None):
    """Read back a virtual card, picking the reader from the boot sector."""
    with open(image_path, "rb") as f:
        f.seek(part_lba * 512)
        boot = f.read(512)
    if boot[3:11] == b"EXFAT   ":
        return (flow or load_flow()).exfat_files(image_path, part_lba)
    return fat32_files(image_path, part_lba)


def build_mbr_fat32(flow, tree, out_path, part_lba=PART_LBA, part_secs=262144):
    """flow.build_mbr_fat32 with two fixes: a child directory's bytes no longer count
    against its parent, and the root directory gets as many clusters as it needs
    (a package root with ~60 files + LFN entries exceeds one 512-byte sector)."""
    SEC, SPF, RES, NFATS = 512, 2033, 32, 2
    DATA_SEC = RES + NFATS * SPF
    NCLUS = part_secs - DATA_SEC
    part_off = part_lba * SEC
    img = bytearray((part_lba + part_secs) * SEC)
    mbr = bytearray(512)
    pe = mbr[446:462]
    pe[4] = 0x0C
    struct.pack_into("<II", pe, 8, part_lba, part_secs)
    mbr[446:462] = pe
    mbr[510:512] = b"\x55\xaa"
    img[0:512] = mbr
    bs = bytearray(512)
    bs[0:3] = b"\xeb\x58\x90"
    bs[3:11] = b"MSWIN4.1"
    struct.pack_into("<H", bs, 11, SEC)
    bs[13] = 1
    struct.pack_into("<H", bs, 14, RES)
    bs[16] = NFATS
    bs[21] = 0xF8
    struct.pack_into("<I", bs, 32, part_secs)
    struct.pack_into("<I", bs, 36, SPF)
    struct.pack_into("<I", bs, 44, 2)
    struct.pack_into("<H", bs, 48, 1)
    struct.pack_into("<H", bs, 50, 6)
    bs[64] = 0x80
    bs[66] = 0x29
    struct.pack_into("<I", bs, 67, 0x12345678)
    bs[71:82] = b"FENESTRA   "
    bs[82:90] = b"FAT32   "
    bs[510:512] = b"\x55\xaa"
    img[part_off:part_off + 512] = bs
    img[part_off + 6 * SEC:part_off + 7 * SEC] = bs
    fsi = bytearray(512)
    struct.pack_into("<I", fsi, 0, 0x41615252)
    struct.pack_into("<I", fsi, 484, 0x61417272)
    struct.pack_into("<I", fsi, 488, 0xFFFFFFFF)
    struct.pack_into("<I", fsi, 492, 0xFFFFFFFF)
    struct.pack_into("<I", fsi, 508, 0xAA550000)
    img[part_off + SEC:part_off + 2 * SEC] = fsi

    fat = [0] * (NCLUS + 2)
    fat[0], fat[1] = 0x0FFFFFF8, 0x0FFFFFFF
    next_c = [2]

    def alloc(need):
        need = max(1, need)
        first = next_c[0]
        for k in range(need):
            c = next_c[0]
            next_c[0] += 1
            if c >= NCLUS + 2:
                raise ValueError("card full")
            fat[c] = (c + 1) if k < need - 1 else 0x0FFFFFFF
        return first

    def write(first, data):
        off = part_off + DATA_SEC * SEC + (first - 2) * SEC
        img[off:off + len(data)] = data

    def measure(node):
        total = 64  # '.' and '..'
        for name, val in node.items():
            n = 1
            if not (len(name) <= 12 and name.upper() == name and
                    all(c in "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-." for c in name)):
                chars = len(name.encode("utf-16le"))
                n = 1 + (chars + 25) // 26 + (1 if chars % 26 == 0 else 0)
            total += 32 * n
        return total

    def entry(name, attr, cluster, size, used):
        short, _ = flow.make_short_name(name, used)
        need_lfn = not (len(name) <= 12 and name.upper() == name and
                        all(c in "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-." for c in name))
        out = flow.lfn_entries(name, short) if need_lfn else b""
        return out + flow.dirent_83(short, attr, cluster, size)

    def emit(node, key, self_first, parent_cluster):
        entries = []
        used = set()  # short names only have to be unique inside one directory
        if key:
            entries.append(flow.dirent_83(b".          ", 0x10, self_first, 0))
            entries.append(flow.dirent_83(b"..         ", 0x10, parent_cluster, 0))
        dirs = []
        for name, val in node.items():
            if isinstance(val, dict):
                first = alloc((measure(val) + SEC - 1) // SEC)
                entries.append(entry(name, 0x10, first, 0, used))
                dirs.append((name, val, first))
            else:
                first = alloc((len(val) + SEC - 1) // SEC)
                write(first, val)
                entries.append(entry(name, 0x20, first, len(val), used))
        blob = b"".join(entries)
        write(self_first, blob)
        for name, val, first in dirs:
            emit(val, key + (name,), first, self_first)

    root_first = alloc((measure(tree) + SEC - 1) // SEC)
    emit(tree, (), root_first, 0)
    fat_bytes = b"".join(struct.pack("<I", v) for v in fat)
    for f in range(NFATS):
        off = part_off + (RES + f * SPF) * SEC
        img[off:off + len(fat_bytes)] = fat_bytes
    Path(out_path).parent.mkdir(parents=True, exist_ok=True)
    Path(out_path).write_bytes(img)


def ensure_installed(work, loader=None):
    if FIXTURES is None:
        raise SystemExit("FENESTRA_FIXTURES is required")
    stock = os.environ.get("FENESTRA_Z63_ORIGINAL")
    if not stock:
        candidates = [p for p in FIXTURES.glob("*.bi") if b"Ver.02.01.i0" in p.read_bytes()]
        if len(candidates) != 1:
            raise SystemExit("set FENESTRA_Z63_ORIGINAL to the matching private image")
        stock = str(candidates[0])
    # A retained work directory can be reused with a different loader.
    eg, store = work / "eg.installed.bin", work / "plugin-store.bin"
    saved, sys.stdout = sys.stdout, None  # cmd_install prints its own JSON
    try:
        load_flow().cmd_install(argparse.Namespace(
            zplugin=str(loader or FIXTURES / "loader.zplugin"), eg=stock,
            out_eg=str(eg), store=str(store), model="Z6III", fw_identity="0x00020001"))
    finally:
        sys.stdout = saved
    return eg, store


def package_tree(package, extra=None):
    """{FENESTRA: {name: bytes | {sub: ...}}} from <pkg>\\FENESTRA plus the fixture's
    startup journal / gyro flag (same card layout as the earlier w1-v3h/v3g3 runs)."""
    fen = {}
    for p in sorted((package / "FENESTRA").rglob("*")):
        if p.is_file():
            cur = fen
            parts = p.relative_to(package / "FENESTRA").parts
            for d in parts[:-1]:
                cur = cur.setdefault(d, {})
            cur[parts[-1]] = p.read_bytes()
    for name in ("S_236BBD.0", "GYRO.ON"):
        fen.setdefault(name, (FIXTURES / name).read_bytes())
    for k, v in (extra or {}).items():
        fen[k] = v
    return {"FENESTRA": fen}


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


class Rsp:
    """Minimal GDB remote-serial-protocol client for QEMU's gdbstub."""

    def __init__(self, port, timeout=30):
        self.s = socket.create_connection(("127.0.0.1", port), timeout)
        self.s.settimeout(timeout)
        self.buf = b""

    def _send(self, payload):
        csum = sum(payload.encode()) & 0xff
        self.s.sendall(b"$" + payload.encode() + b"#" + ("%02x" % csum).encode())

    def _recv_pkt(self, timeout=None):
        old = self.s.gettimeout()
        if timeout is not None:
            self.s.settimeout(timeout)
        try:
            while True:
                # Skip acks ('+'/ '-'); only '$...#xx' is a reply.
                while self.buf[:1] in (b"+", b"-"):
                    self.buf = self.buf[1:]
                i = self.buf.find(b"$")
                if i >= 0:
                    j = self.buf.find(b"#", i)
                    if j >= 0 and len(self.buf) >= j + 3:
                        pkt = self.buf[i + 1:j]
                        self.buf = self.buf[j + 3:]
                        self.s.sendall(b"+")
                        return pkt.decode()
                chunk = self.s.recv(65536)
                if not chunk:
                    raise ConnectionError("gdbstub closed")
                self.buf += chunk
        finally:
            if timeout is not None:
                try:
                    self.s.settimeout(old)
                except OSError:
                    pass

    def cmd(self, payload):
        self._send(payload)
        return self._recv_pkt()

    def continue_interrupt(self, dwell=0.03, stop_timeout=3.0):
        """Resume all CPUs, let them run dwell seconds, then interrupt and wait
        for the async stop reply. Returns None if no stop reply arrived."""
        self._send("c")
        time.sleep(dwell)
        try:
            self.s.sendall(b"\x03")
        except OSError:
            return None
        deadline = time.time() + stop_timeout
        while time.time() < deadline:
            try:
                p = self._recv_pkt(timeout=max(0.05, deadline - time.time()))
            except socket.timeout:
                return None
            if p[:1] in "TSC":
                return p
        return None

    def wait_stop(self, timeout=30.0):
        """Continue and wait for the async stop reply."""
        self._send("c")
        deadline = time.time() + timeout
        while time.time() < deadline:
            try:
                p = self._recv_pkt(timeout=max(0.05, deadline - time.time()))
            except socket.timeout:
                return None
            if p[:1] in "TSC":
                return p
        return None

    def close(self, detach=True):
        try:
            if detach and self.s is not None:
                self.s.settimeout(3)
                ok = False
                try:
                    ok = self.cmd("D;1").startswith("OK")
                except (OSError, ConnectionError, socket.timeout):
                    pass
                if not ok:
                    # Without multiprocess a bare D is the only form. It may
                    # return E22 under multiprocess+, hence D;1 first.
                    try:
                        self.cmd("D")
                    except (OSError, ConnectionError, socket.timeout):
                        pass
        finally:
            try:
                self.s.close()
            except OSError:
                pass
            self.s = None


class GuestCall:
    """Calls one guest function from CPU0's idle context via QEMU's gdbstub.

    Saves the full register file, parks the return on a hardware execute
    breakpoint at the ctrl page and restores everything afterwards. Registers
    go through the 'g'/'G' packets (x0..x30, sp, pc as 8-byte LE words, then a
    4-byte pstate). The ctrl page is RX, so the message goes to its writable
    alias (CTRL+40), above the control block. The scratch stack is CPU0's own
    idle task stack: subtracting from SP overlaps the adjacent CPU idle stack
    and corrupts heavy APP_READY handlers.
    """

    RET = CTRL

    def __init__(self, gdb_port, timeout=30, max_attempts=400, dwell=0.03, task_delay=None):
        self.r = Rsp(gdb_port, timeout)
        try:
            self._attach(task_delay, max_attempts, dwell)
        except Exception:
            self.close()
            raise

    def _attach(self, task_delay, max_attempts, dwell):
        r = self.r
        r.cmd("qSupported:multiprocess+")
        stop = r.cmd("?")
        if stop[:1] not in "TSC":
            raise RuntimeError("gdb '?' returned %r" % stop)
        if task_delay:
            # A task may call the RTOS allocator and scheduler. Idle cannot.
            bp = "1,%x,4" % task_delay
            if r.cmd("Z" + bp) != "OK":
                raise RuntimeError("cannot break at RTOS delay")
            try:
                stop = r.wait_stop(timeout=10)
                match = re.search(r"thread:([^;]+);", stop or "")
                if not match or r.cmd("Hg" + match[1]) != "OK":
                    raise RuntimeError("no RTOS task at delay")
                self.thread = match[1]
                self.saved = r.cmd("g")
                self.sp = self._field(self.saved, 31)
                if (self._field(self.saved, 32) != task_delay or self.sp % 16
                        or not 0xa00000000 < self.sp < 0xa40000000):
                    raise RuntimeError("invalid RTOS context")
            finally:
                if r.cmd("z" + bp) != "OK":
                    raise RuntimeError("cannot remove RTOS breakpoint")
        else:
            self._idle(max_attempts, dwell)
        alias = struct.unpack("<Q", self.read(CTRL + 40, 8))[0]
        self.MSG = ((alias if alias and alias != CTRL else CTRL) + MSG_OFFSET) & ~0x7
        if not r.cmd("Z1,%x,4" % self.RET).startswith("OK"):
            raise RuntimeError("can't insert return breakpoint")

    def _idle(self, max_attempts, dwell):
        r = self.r
        # QEMU gdb thread N is CPU N-1. CPU0 (thread "1") is sampled until it
        # sits at its idle WFI loop, so the injected call runs from a quiescent
        # task context instead of an arbitrary thread holding RTOS locks.
        hg = r.cmd("Hg1")
        if not hg.startswith("OK"):
            raise RuntimeError("gdb Hg1 failed: %r" % hg)
        self.thread = "1"
        self.saved = None
        self.idle_attempts = 0
        self.idle_pc = self.idle_sp = None
        last = None
        for attempt in range(1, max_attempts + 1):
            try:
                stop = r.continue_interrupt(dwell)
                if stop is None:
                    continue
                g = r.cmd("g")
            except (OSError, ConnectionError, socket.timeout):
                continue
            if len(g) < 33 * 16:
                continue
            pc, sp = self._field(g, 32), self._field(g, 31)
            last = {"pc": hex(pc), "sp": hex(sp), "attempt": attempt}
            if pc == IDLE_PC and sp:
                self.saved = g
                self.idle_attempts = attempt
                self.idle_pc, self.idle_sp = pc, sp
                break
        if self.saved is None:
            raise RuntimeError("CPU0 did not reach idle PC %#x (last=%r)" % (IDLE_PC, last))
        self.sp = self.idle_sp & ~0xf

    @staticmethod
    def _field(g, n):
        return struct.unpack("<Q", bytes.fromhex(g[n * 16:n * 16 + 16]))[0]

    @staticmethod
    def _set(g, n, v):
        return g[:n * 16] + struct.pack("<Q", v).hex() + g[n * 16 + 16:]

    def write(self, addr, body):
        if not self.r.cmd("M%x,%x:%s" % (addr, len(body), body.hex())).startswith("OK"):
            raise RuntimeError("write %#x failed" % addr)
        if self.read(addr, len(body)) != body:
            raise RuntimeError("write %#x did not stick (readback differs)" % addr)

    def read(self, addr, n):
        v = self.r.cmd("m%x,%x" % (addr, n))
        if v.startswith("E") or len(v) != 2 * n:
            raise RuntimeError("read %#x+%d failed: %r" % (addr, n, v))
        return bytes.fromhex(v)

    def u32(self, addr):
        return struct.unpack("<I", self.read(addr, 4))[0]

    def call(self, fn, *args, timeout=20.0):
        if len(args) > 8:
            raise ValueError("max 8 args")
        g = self.saved
        for n in range(8):
            g = self._set(g, n, args[n] if n < len(args) else 0)
        for n, v in ((30, self.RET), (31, self.sp), (32, fn)):
            g = self._set(g, n, v)
        if not self.r.cmd("G" + g).startswith("OK"):
            raise RuntimeError("write registers failed")
        stop = self.r.wait_stop(timeout=timeout)
        if stop is None:
            # Interrupt the guest so registers can still be inspected/restored.
            try:
                self.r.s.settimeout(2)
                self.r.s.sendall(b"\x03")
                self.r._recv_pkt(timeout=2)
            except (OSError, ConnectionError, socket.timeout):
                pass
        try:
            after = self.r.cmd("g")
            x0, pc = self._field(after, 0), self._field(after, 32)
        except (OSError, ConnectionError, socket.timeout) as e:
            return {"stop": stop, "x0": None, "pc": None, "ok": False,
                    "error": str(e)}
        return {"stop": stop, "x0": hex(x0), "pc": hex(pc),
                "ok": bool(stop) and pc == self.RET}

    def restore(self):
        errors = []
        try:
            if not self.r.cmd("G" + self.saved).startswith("OK"):
                errors.append("G restore failed")
        except (OSError, ConnectionError, socket.timeout) as e:
            errors.append("G restore: %s" % e)
        try:
            self.r.cmd("z1,%x,4" % self.RET)
        except (OSError, ConnectionError, socket.timeout) as e:
            errors.append("z1: %s" % e)
        if errors:
            raise RuntimeError("; ".join(errors))

    def close(self):
        self.r.close(detach=True)


def qmp_state(qmp):
    v = qmp.mem(CTRL, 40)
    st = {"ctrl": [hex(x) for x in v]}
    if len(v) >= 40:
        st.update(phase=v[0], gate=hex(v[1]), drive=hex(v[4]), stage=v[5],
                  result=v[6])
        if v[2]:
            addr = (v[3] << 32) | v[2]
            st["port_state_addr"] = hex(addr)
            pv = qmp.mem(addr, 64)
            if len(pv) >= 36:
                st["port_state"] = {
                    "startup_phase": pv[0], "startup_desired": pv[1],
                    "startup_abnormal": pv[6], "startup_error": pv[8],
                    "journal_status": pv[30], "settings": pv[31],
                    "menu": hex((pv[33] << 32) | pv[32]),
                    "catalog_lock": pv[34], "worker_count": pv[35],
                    "cleanup_claimed": pv[36], "nvm_guard_latched": pv[37],
                    "app_ready": pv[38] if len(pv) > 38 else None,
                    "app_ready_claimed": pv[39] if len(pv) > 39 else None,
                    "workers": hex((pv[41] << 32) | pv[40]) if len(pv) > 41 else None,
                }
    return st


def _state_nonzero(st):
    ps = st.get("port_state") or {}
    menu = ps.get("menu")
    try:
        menu = int(menu, 16) if isinstance(menu, str) else int(menu or 0)
    except (TypeError, ValueError):
        menu = 0
    return bool(menu or ps.get("worker_count") or ps.get("app_ready")
                or ps.get("app_ready_claimed") or ps.get("maintenance_ticks"))


def qmp_state_settled(qmp, settle=0.0, attempts=10, interval=0.5):
    if settle:
        time.sleep(settle)
    st = qmp_state(qmp)
    for _ in range(attempts - 1):
        if st.get("phase") == 4 and _state_nonzero(st):
            break
        time.sleep(interval)
        st = qmp_state(qmp)
    return st


def do_inject(qmp, gdb_port, master=None, settle=3.0, wait_ready=20.0):
    """Wait for phase 4, inject APP_READY from CPU0's idle context, optionally
    flip the master switch, detach cleanly and let the guest run `settle`
    seconds so card writes land, then read state via QMP."""
    out = {"step": "wait_ready"}
    st = None
    deadline = time.time() + wait_ready
    while time.time() < deadline:
        try:
            st = qmp_state(qmp)
        except Exception as e:
            out["state_error"] = "%s: %s" % (type(e).__name__, e)
            time.sleep(0.5)
            continue
        if st.get("phase") == 4:
            break
        if st.get("phase") == 2 and st.get("result"):
            break
        time.sleep(0.5)
    if st is None or st.get("phase") != 4:
        out["error"] = ("guest did not reach phase=4 before APP_READY dispatch: "
                        "phase=%r stage=%r result=%r" % (
                            None if st is None else st.get("phase"),
                            None if st is None else st.get("stage"),
                            None if st is None else st.get("result")))
        out["after"] = st
        return out
    out["phase_before"] = st.get("phase")
    gc = None
    try:
        out["step"] = "connect"
        gc = GuestCall(gdb_port)
        out["idle_attempts"] = gc.idle_attempts
        out["stopped_at"] = {
            "thread": gc.thread, "pc": hex(gc.idle_pc), "sp": hex(gc.idle_sp),
            "scratch_sp": hex(gc.sp)}
        msg = bytearray(0x50)
        struct.pack_into("<i", msg, 0x20, APP_READY_EVENT)
        out["msg_addr"] = hex(gc.MSG)
        gc.write(gc.MSG, bytes(msg))
        out["step"] = "app_ready"
        out["app_ready"] = gc.call(STOCK_DISPATCH, gc.MSG, 1, timeout=8.0)
        if master is not None and out["app_ready"]["ok"]:
            out["step"] = "set_master"
            try:
                # PIE offsets from the package's port.elf (diagnostic path).
                off_set_master, off_save_diag = 0x342b8, 0xb7ea0
                off_master_on = 0x1a4a8
                port_base = struct.unpack("<Q", gc.read(0x401a0010, 8))[0] - 0x1000
                st_addr = struct.unpack("<Q", gc.read(CTRL + 8, 8))[0]
                out["port_base"] = hex(port_base)
                out["port_state_addr"] = hex(st_addr)
                out["master_on_before"] = gc.u32(st_addr + off_master_on)
                gc.write(port_base + off_save_diag, b"\xff" * 12)
                out["set_master"] = gc.call(port_base + off_set_master,
                                            st_addr, master)
                diag = struct.unpack("<III", gc.read(port_base + off_save_diag, 12))
                out["save_diag"] = {
                    "step": diag[0], "rc": hex(diag[1]), "bytes": diag[2]}
                out["master_on_after"] = gc.u32(st_addr + off_master_on)
            except Exception as e:
                out["master_error"] = "%s: %s" % (type(e).__name__, e)
        if not out["app_ready"]["ok"]:
            out["error"] = "APP_READY dispatch did not return (stop=%r pc=%s)" % (
                out["app_ready"].get("stop"), out["app_ready"].get("pc"))
        out["step"] = "restore"
        gc.restore()
        gc.close()
        gc = None
        out["detached"] = True
        out["step"] = "settle"
        time.sleep(settle)
        out["step"] = "read_state"
        out["after"] = qmp_state_settled(qmp)
        out["step"] = "done"
    except Exception as e:  # report every failure; a swallowed one is a silent no-op
        out["error"] = "%s: %s" % (type(e).__name__, e)
    finally:
        if gc is not None:
            try:
                gc.restore()
            except Exception as e:
                out["restore_error"] = str(e)
            try:
                gc.close()
            except Exception as e:
                out["close_error"] = str(e)
    if "after" not in out:
        try:
            out["after"] = qmp_state(qmp)
        except Exception as e:
            out["after_error"] = "%s: %s" % (type(e).__name__, e)
    return out


def install_app_ready_hook(flow, work, master=None, settle=3.0):
    """Make cmd_run start QEMU with a gdbstub and inject APP_READY just
    before it quits, then re-read ctrl/port_state so the effect is captured."""
    gdb_port = free_port()
    state = {"gdb_port": gdb_port, "inject": None}
    orig_popen = flow.subprocess.Popen

    def popen(cmd, *a, **k):
        if isinstance(cmd, list) and any(str(x).startswith("nikon-z63") for x in cmd):
            cmd = list(cmd) + ["-gdb", "tcp:127.0.0.1:%d" % gdb_port]
        return orig_popen(cmd, *a, **k)

    flow.subprocess.Popen = popen
    orig_cmd = flow.Qmp.cmd

    def cmd(self, execute, **args):
        if execute == "quit" and state["inject"] is None:
            try:
                state["inject"] = do_inject(self, gdb_port, master, settle)
            except Exception as e:
                state["inject"] = {"step": "hook", "error": "%s: %s" % (
                    type(e).__name__, e)}
        return orig_cmd(self, execute, **args)

    flow.Qmp.cmd = cmd
    return state


def parse_serial_faults(text):
    """Extract guest exception reports from the RTOS serial log."""
    clean = re.sub(r"\x1b\[[0-9;]*m", "", text or "")
    marks = [m.start() for m in re.finditer(r"!!\s*exception\s*!!", clean)]
    items = []
    for i, pos in enumerate(marks):
        blk = clean[pos:marks[i + 1] if i + 1 < len(marks) else len(clean)]
        def grab(pat):
            m = re.search(pat, blk)
            return m.group(1) if m else None
        ex = {
            "ec": grab(r"EC\s*=\s*([0-9A-Fa-f]+)"),
            "esr": grab(r"ESR\s*=\s*([0-9A-Fa-f]+)"),
            "far": grab(r"FAR\s*=\s*([0-9A-Fa-f]+)"),
            "pc": grab(r"PC\s*:\s*(0x[0-9A-Fa-f]+)"),
            "task": grab(r"task\s*:\s*\[([^\]]*)\]"),
            "cpu": grab(r"cpu no\s*:\s*(\d+)"),
            "x24": None,
        }
        m = re.search(r"X\[24\][^=]*=\s*([0-9A-Fa-f]+)", blk)
        if m:
            ex["x24"] = m.group(1)
        far_ok = bool(ex["far"] and int(ex["far"], 16) == 0x70001008)
        x24_ok = bool(ex["x24"] and int(ex["x24"], 16) == 0x401701c8)
        ex["fault29_signature"] = far_ok or x24_ok
        items.append(ex)
    return {"count": len(items), "items": items,
            "fault29": any(x["fault29_signature"] for x in items)}


def scenario_extra(name):
    """Card files a scenario pre-seeds before the cold boot (None if unknown)."""
    import zlib
    if name in ("all-off-cold", "all-on-cold"):
        rec = b"FXGT2\0\0" + struct.pack("<II", 0 if name == "all-off-cold" else 1,
                                        0 if name == "all-off-cold" else 0xffffffff)
        return {"GATE.CFG": rec + struct.pack("<I", zlib.crc32(rec) & 0xffffffff)}
    if name == "module-fault-recovery":
        # Previous boot never reached clean shutdown: its running flag is still on the card.
        return {"B_236BBD.FLG": (FIXTURES / "B_236BBD.FLG").read_bytes()}
    return None


def add_io_options(ap):
    ap.add_argument("--mttcg", action="store_true")
    ap.add_argument("--watchdog", type=float, help="boot progress timeout in host seconds")
    ap.add_argument("--reset-cycles", type=int, choices=range(11), default=0)
    ap.add_argument("--populated", action="store_true", help="fragmented exFAT DCIM layout")
    ap.add_argument("--io-profile", choices=("trace", "delay"))
    ap.add_argument("--io-budget", help="max read commands,read bytes[,estimated font open+seek ms]")


def parse_io(ap, a):
    if a.mttcg and a.icount is not None:
        ap.error("--mttcg conflicts with --icount")
    if a.watchdog is not None and not 0 < a.watchdog < a.timeout:
        ap.error("--watchdog must be positive and below --timeout")
    if a.populated and a.fs != "exfat":
        ap.error("--populated requires exFAT")
    if a.io_budget:
        if not re.fullmatch(r"[0-9]+,[0-9]+(?:,[0-9]+)?", a.io_budget):
            ap.error("--io-budget requires two or three nonnegative integers")
        a.io_budget = list(map(int, a.io_budget.split(',')))
        a.io_profile = a.io_profile or "trace"


def io_report(log, loadtime, budget):
    rows = re.findall(r"^NVME_IO seq=(\d+) op=([RW]) lba=\d+ bytes=(\d+) "
                      r"seek=([01]) wait_us=(\d+) service_us=(\d+)\s*$", log, re.M)
    reads = [int(row[2]) for row in rows if row[1] == "R"]
    font = re.search(r"\bfont_opens=(\d+).*?\bopen_ms=(\d+) seek_ms=(\d+)", loadtime or "")
    # FILESRV timing comes from camera reports, never infer opens from LBAs.
    opens, observed = (int(font[1]), int(font[2]) + int(font[3])) if font else (None, None)
    estimate = opens * 1124 if opens is not None else None
    errors = []
    if not reads or len(rows) != log.count("NVME_IO ") or any(
            int(row[0]) != i for i, row in enumerate(rows, 1)):
        errors.append("missing or incomplete NVMe trace")
    if budget:
        for field, value, limit in zip(("reads", "bytes", "font_open_seek_ms"),
                                       (len(reads), sum(reads), estimate), budget):
            if value is None or value > limit:
                errors.append(f"{field}={value} limit={limit}")
    return {"read_commands": len(reads), "read_bytes": sum(reads),
            "write_commands": len(rows) - len(reads), "seeks": sum(int(x[3]) for x in rows),
            "queue_us": sum(int(x[4]) for x in rows), "service_us": sum(int(x[5]) for x in rows),
            "font_opens": opens, "estimated_font_open_seek_ms": estimate,
            "guest_font_open_seek_ms": observed, "budget": budget, "errors": errors, "pass": not errors}


def run(flow, package, work, settle=2.0, timeout=90, extra=None, keys="",
        style="default", machine_extra="", inject=False, master=None, fs="exfat",
        icount=None, expect_workers=None, card_throttle=None, loader=None, probe=None,
        populated=False, io_profile=None, io_budget=None, mttcg=False, watchdog=None, sapp_media=None):
    if QEMU is None:
        raise SystemExit("FENESTRA_QEMU is required")
    if sapp_media:
        eg, store = sapp_media / "after.rom", None
        if not eg.is_file() or not (sapp_media / "nand.img").is_file():
            raise ValueError("incomplete SAPP media")
    else:
        eg, store = ensure_installed(work, loader)
    card = work / "card.raw"
    tree = package_tree(package, extra)
    if fs == "exfat":
        if not hasattr(flow, "build_mbr_exfat"):
            raise SystemExit("FENESTRA_FLOW lacks build_mbr_exfat; use the repository flow")
        flow.build_mbr_exfat(tree, card, **({"populated": True} if populated else {}))
    else:
        build_mbr_fat32(flow, tree, card)
    run_dir = work / "run"
    if run_dir.exists():
        shutil.rmtree(run_dir)
    run_dir.mkdir(parents=True)
    for name in ("snor.bin", "nand.img"):
        source = sapp_media if sapp_media and (sapp_media / name).is_file() else FIXTURES
        shutil.copyfile(source / name, run_dir / name)
    hook = install_app_ready_hook(flow, work, master, settle) if inject else None
    # Record every guest-memory read so a missing port_state can be explained.
    reads = []
    orig_mem = flow.Qmp.mem

    def logged_mem(self, addr, n, **kwargs):
        if kwargs.get("physical"):
            return orig_mem(self, addr, n, **kwargs)
        words = orig_mem(self, addr, n)
        reads.append([hex(addr), n, len(words), [hex(x) for x in words]])
        return words

    flow.Qmp.mem = logged_mem
    saved_stdout, sys.stdout = sys.stdout, None
    try:
        flow.cmd_run(argparse.Namespace(
            qemu=str(QEMU), bios=str(eg), store=str(store), card=str(card),
            sd_image=None, sd_card=False, fixtures=str(FIXTURES), nand=None,
            run_dir=str(run_dir), port=free_port(), timeout=timeout, settle=settle,
            mttcg=mttcg, watchdog=watchdog, icount=icount, card_throttle=card_throttle, port_probe=probe, io_profile=io_profile,
            minimal=False, no_store_prop=bool(sapp_media),
            style=style, keys=keys, key_delay=4.0, machine_extra=machine_extra))
    finally:
        sys.stdout = saved_stdout
    flow.Qmp.mem = orig_mem
    result = json.loads((run_dir / "result.json").read_text())
    try:
        files = card_files(card, flow=flow)
    except Exception as e:
        files = {}
        card_error = "%s: %s" % (type(e).__name__, e)
    inject_out = hook["inject"] if hook else None
    after = (inject_out or {}).get("after") or {}
    ps = (after.get("port_state") or result.get("port_state") or {})
    def pick(key):
        if after.get(key) is not None:
            return after.get(key)
        return result.get(key)
    serial_path = run_dir / "serial.log"
    serial_text = serial_path.read_text(errors="replace") if serial_path.exists() else ""
    faults = parse_serial_faults(serial_text)
    text = lambda n: files[n].decode("ascii", "replace") if n in files else None
    out = {
        "package": str(package),
        "fs": fs,
        "icount": icount, "mttcg": mttcg, "watchdog_fired": bool(result.get("watchdog")),
        "card_throttle": card_throttle,
        "inject": inject_out,
        "phase": pick("phase"), "stage": pick("stage"),
        "result": pick("result"), "ready": result.get("ready_seconds"),
        "gate": pick("gate"), "drive": pick("drive"),
        "worker_count": ps.get("worker_count"),
        "journal_status": ps.get("journal_status"),
        "startup_phase": ps.get("startup_phase"),
        "startup_desired": ps.get("startup_desired"),
        "startup_abnormal": ps.get("startup_abnormal"),
        "app_ready": ps.get("app_ready"),
        "app_ready_claimed": ps.get("app_ready_claimed"),
        "menu": ps.get("menu"), "settings": ps.get("settings"),
        "diag": pick("diag"),
        "after_keys": result.get("after_keys"),
        "serial_faults": faults,
        "exceptions": faults["count"],
        "fault29": faults["fault29"],
        "bootdiag": text("FENESTRA/BOOTDIAG.TXT"),
        "loadtime": text("FENESTRA/LOADTIME.TXT"),
        "gate_cfg": files["FENESTRA/GATE.CFG"].hex() if "FENESTRA/GATE.CFG" in files else None,
        "journal0": files["FENESTRA/S_236BBD.0"].hex() if "FENESTRA/S_236BBD.0" in files else None,
        "written": sorted(files),
        "mem_reads": reads,
    }
    if io_profile:
        out["io"] = io_report((run_dir / "qemu.err.log").read_text(errors="replace"),
                              out["loadtime"], io_budget)
    out["workers_match"] = ((out["worker_count"] == expect_workers)
                            if expect_workers is not None else None)
    if probe:
        from port_v3 import check_bootrec, check_gated
        out["port_v3"] = ps
        out["bootrec"] = text("FENESTRA/BOOTREC.TXT")
        if out["bootrec"] is not None or ps.get("gated"):
            sample = ps.get("final") or ps.get("cold") or {}
            failures = (check_gated(out["bootrec"], sample, probe.expected) if ps.get("gated") else
                        check_bootrec(out["bootrec"], probe.cycles, sample.get("modules", 0)))
            if failures:
                ps.update({"pass": False, "bootrec_errors": failures})
                ps.setdefault("error", "BOOTREC validation failed")
    if "card_error" in locals():
        out["card_error"] = card_error
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pkg", required=True)
    ap.add_argument("--work", required=True)
    ap.add_argument("--loader", type=Path, help="loader for this private run (default: fixture loader)")
    ap.add_argument("--port-v3", action="store_true", help="check the asynchronous Port and its workers")
    ap.add_argument("--warm-cycles", type=int, default=0, choices=range(11),
                    help="inject shutdown/wake pairs into the same retained RTOS")
    ap.add_argument("--port-elf", type=Path, default=os.environ.get("FENESTRA_PORT_ELF"))
    ap.add_argument("--shutdown-during-load", action="store_true")
    ap.add_argument("--settle", type=float)
    ap.add_argument("--timeout", type=float, default=90)
    ap.add_argument("--keys", default="")
    ap.add_argument("--style", default="default", choices=["default", "accepted"])
    ap.add_argument("--machine-extra", default="")
    ap.add_argument("--scenario", default="",
                    help="all-off-cold | all-on-cold | module-fault-recovery")
    ap.add_argument("--fs", choices=["exfat", "fat32"], default="exfat",
                    help="virtual card filesystem (default exfat: stock firmware "
                         "returns long names only from exFAT directories)")
    ap.add_argument("--inject-app-ready", action="store_true",
                    help="after READY, call stock Sysc dispatch with event 0x14 via gdbstub")
    ap.add_argument("--master", type=int, choices=(0, 1), default=None,
                    help="with --inject-app-ready: call fx_z63_fenestra_gate_set_master(state, N) "
                         "(the Fenestra menu master row; N=0 must write GATE.CFG)")
    ap.add_argument("--icount", type=int, default=None,
                    help="pass to QEMU as -icount shift=N,sleep=off (0 = deterministic virtual clock)")
    ap.add_argument("--expect-workers", type=int, default=None,
                    help="fail unless worker_count equals this number exactly")
    ap.add_argument("--card-throttle", default=None,
                    help="iops-read,iops-write,bps-read,bps-write served to the virtual card "
                         "(real-card speed from LOADTIME.TXT); omit for an instant card")
    ap.add_argument("--sapp-media", type=Path)
    ap.add_argument("--audit-stacks", action="store_true")
    add_io_options(ap)
    a = ap.parse_args()
    parse_io(ap, a)
    if FIXTURES is None:
        sys.exit("FENESTRA_FIXTURES is required")
    if QEMU is None:
        sys.exit("FENESTRA_QEMU is required")
    if not a.timeout > 0:
        ap.error("--timeout must be positive")
    package = Path(a.pkg).resolve()
    work = Path(a.work).resolve()
    work.mkdir(parents=True, exist_ok=True)
    if a.scenario and scenario_extra(a.scenario) is None:
        sys.exit("unknown scenario: " + a.scenario)
    probe = None
    if a.shutdown_during_load and (not a.warm_cycles or not a.expect_workers or a.expect_workers < 1):
        ap.error("--shutdown-during-load requires --warm-cycles and a positive --expect-workers")
    if a.reset_cycles:
        if a.warm_cycles or a.io_profile or not a.expect_workers or a.expect_workers < 1:
            ap.error("system reset requires --expect-workers and a separate run from warm or I/O probes")
        a.machine_extra = ",".join(filter(None, (a.machine_extra, "reset-domains=on")))
    if a.sapp_media and (a.loader or a.machine_extra or a.inject_app_ready):
        ap.error("SAPP media requires a direct boot without overrides")
    if a.audit_stacks and (a.warm_cycles or a.reset_cycles):
        ap.error("--audit-stacks is a single cold boot check")
    if a.port_v3 or a.warm_cycles or a.reset_cycles or a.audit_stacks:
        from port_v3 import PortProbe
        if a.inject_app_ready:
            ap.error("Port v3 waits for APP_READY from the loader")
        try:
            probe = PortProbe(package, a.expect_workers, a.warm_cycles, a.port_elf, a.shutdown_during_load)
            probe.reset_cycles = a.reset_cycles
            probe.audit_stacks = a.audit_stacks
        except (OSError, ValueError, KeyError) as exc:
            ap.error(str(exc))
    if a.settle is None:
        a.settle = 10.0 if probe else 2.0  # v3 defers BOOTREC until after worker INIT
    summary = run(load_flow(), package, work, a.settle, a.timeout, keys=a.keys,
                  style=a.style, machine_extra=a.machine_extra,
                  extra=scenario_extra(a.scenario) if a.scenario else None,
                  inject=a.inject_app_ready, master=a.master, fs=a.fs,
                  sapp_media=a.sapp_media, mttcg=a.mttcg, watchdog=a.watchdog, populated=a.populated, io_profile=a.io_profile, io_budget=a.io_budget,
                  icount=a.icount, expect_workers=a.expect_workers, loader=a.loader, probe=probe,
                  card_throttle=tuple(int(x) for x in a.card_throttle.split(",")) if a.card_throttle else None)
    summary["scenario"] = a.scenario or ("warm" if a.warm_cycles else "cold")
    (work / "coldboot.json").write_text(json.dumps(summary, indent=1))
    print(json.dumps(summary, indent=1))
    recovered = (a.shutdown_during_load and summary["port_v3"].get("pass")
                 and (summary["stage"], summary["result"]) == (9, 13))
    ok = (not summary["watchdog_fired"] and summary["phase"] == 4 and (summary["result"] == 0 or recovered)
          and summary["exceptions"] == 0 and not summary["fault29"])
    if ok and summary["worker_count"] is not None and summary["worker_count"] > 64:
        sys.exit("invalid worker count, use --port-v3 for FNP1 v3 packages")
    if ok and a.expect_workers is not None:
        ok = summary["worker_count"] == a.expect_workers
    if probe:
        ok = ok and summary["port_v3"].get("pass") and "card_error" not in summary
    sys.exit(0 if ok and summary.get("io", {}).get("pass", True) else 1)


if __name__ == "__main__":
    main()
