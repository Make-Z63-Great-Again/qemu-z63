#!/usr/bin/env python3
"""One QEMU cold boot of a Fenestra card package directory (virtual card only).

Reuses z63-tools/fenestra_flow.py for install/run and its LFN
helpers so the machine model and the ctrl/port_state probe stay single-sourced.
Prints one JSON summary; exit 0 only when phase==4 and result==0.

--inject-app-ready: after READY, call the stock Sysc system_dispatch(message
{event=0x14 APP_READY}, sync=1) from QEMU's gdbstub. Port.c only runs the
APP_READY branch (BOOTDIAG app_ready/menu_install, menu_install) when the
stock RTOS dispatches that event, which the QEMU model never does by itself.
--master N: additionally call fx_z63_fenestra_gate_set_master(state, N), the
exact call the Fenestra menu master row makes (N=0 must rewrite GATE.CFG).
"""
import argparse
import importlib.util
import json
import os
import shutil
import socket
import struct
import subprocess
import sys
import time
import warnings
from pathlib import Path

warnings.filterwarnings("ignore")
from pyfatfs.PyFatFS import PyFatFS  # installed; read-only, to read back guest writes

ROOT = Path(__file__).resolve().parents[1]
FLOW = Path(os.environ.get("FENESTRA_FLOW", ROOT / "z63-tools" / "fenestra_flow.py"))
FIXTURES = Path(os.environ["FENESTRA_FIXTURES"]) if os.environ.get("FENESTRA_FIXTURES") else None
QEMU = Path(os.environ["FENESTRA_QEMU"]) if os.environ.get("FENESTRA_QEMU") else None
CTRL = 0x401ff000            # boot control page (phase, gate, port_state ptr, alias_va)
STOCK_DISPATCH = 0x40d66ef0  # Sysc system_dispatch(message, sync); hooked by the loader
PART_LBA = 63


def load_flow():
    if not FLOW.is_file():
        raise SystemExit("missing FENESTRA_FLOW or repository flow: %s" % FLOW)
    spec = importlib.util.spec_from_file_location("fenestra_flow", FLOW)
    flow = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(flow)
    return flow


def fat32_files(image_path, part_lba=PART_LBA):
    """{dir/name: bytes} of everything on the virtual card, via pyfatfs."""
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
                n = (len(name.encode("utf-16le")) + 25) // 26 + 1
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


def ensure_installed(work):
    if FIXTURES is None:
        raise SystemExit("FENESTRA_FIXTURES is required")
    """(installed EG, plugin store) for the fixture loader; built once per work dir."""
    eg, store = work / "eg.installed.bin", work / "plugin-store.bin"
    if not (eg.exists() and store.exists()):
        saved, sys.stdout = sys.stdout, None  # cmd_install prints its own JSON
        try:
            load_flow().cmd_install(argparse.Namespace(
                zplugin=str(FIXTURES / "loader.zplugin"), eg=str(FIXTURES / "eg.bi"),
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

    def _recv_pkt(self):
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

    def cmd(self, payload):
        self._send(payload)
        return self._recv_pkt()

    def wait_stop(self, timeout=None):
        """Continue and wait for the async stop reply."""
        self._send("c")
        try:
            r = self._recv_pkt()
        except socket.timeout:
            return None
        return r if r[:1] in "TSC" else None

    def close(self, detach=False):
        try:
            if detach:
                self._send("D")
                self.s.settimeout(2)
                try:
                    self._recv_pkt()
                except (OSError, ConnectionError):
                    pass
        finally:
            try:
                self.s.close()
            except OSError:
                pass


class GuestCall:
    """Calls one guest function from the stopped CPU of QEMU's gdbstub.

    Saves the full register file, parks the return on a hardware execute breakpoint
    at the ctrl page and restores everything afterwards, so the interrupted stock
    code never notices. Registers go through the 'g'/'G' packets (x0..x30, sp, pc
    as 8-byte LE words, then a 4-byte pstate): this stub's 'p' numbering differs.
    The ctrl page is RX, so a message cannot be written there: it goes to the ctrl
    page's writable alias (CONTROL+40), above the control block.
    """

    RET = CTRL

    def __init__(self, gdb_port, timeout=30):
        self.r = Rsp(gdb_port, timeout)
        r = self.r
        r.cmd("qSupported:multiprocess+")
        stop = r.cmd("?")
        if stop[:1] not in "TSC":
            raise RuntimeError("gdb '?' returned %r" % stop)
        # QEMU gdb thread N is CPU N-1. Pick the first thread whose pc/sp are live
        # and whose view maps the ctrl page (QC_THREAD_ORDER overrides the order).
        self.thread = None
        self.probe = {}
        g = ""
        for th in os.environ.get("QC_THREAD_ORDER", "1,2,3,4").split(","):
            hg = r.cmd("Hg" + th)
            if not hg.startswith("OK"):
                self.probe[th] = hg
                continue
            g = r.cmd("g")
            ctrl = r.cmd("m%x,4" % CTRL)
            pc, sp = self._field(g, 32), self._field(g, 31)
            self.probe[th] = {"pc": hex(pc), "sp": hex(sp), "ctrl": ctrl}
            if 0 < pc < (1 << 64) and sp > 0 and ctrl[:2] in ("04", "02"):
                self.thread = th
                break
        if self.thread is None:
            raise RuntimeError("no live gdb thread maps the ctrl page: %r" % self.probe)
        self.saved = g
        self.sp = (self._field(g, 31) - 0x4000) & ~0xf
        alias = struct.unpack("<Q", self.read(CTRL + 40, 8))[0]
        self.MSG = (alias or CTRL) + 0x900
        r.cmd("Z1,%x,4" % self.RET)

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
        self.r.s.settimeout(timeout)
        stop = self.r.wait_stop()
        after = self.r.cmd("g")
        x0, pc = self._field(after, 0), self._field(after, 32)
        return {"stop": stop, "x0": hex(x0), "pc": hex(pc),
                "ok": bool(stop) and pc == self.RET}

    def restore(self):
        self.r.cmd("G" + self.saved)
        self.r.cmd("z1,%x,4" % self.RET)

    def close(self):
        self.r.close(detach=True)


def qmp_state(qmp):
    v = qmp.mem(CTRL, 40)
    st = {"ctrl": [hex(x) for x in v]}
    if len(v) >= 40 and v[2]:
        st["port_state_addr"] = (v[3] << 32) | v[2]
        pv = qmp.mem(st["port_state_addr"], 44)
        if len(pv) >= 44:
            st["port_state"] = {
                "startup_phase": pv[0], "journal_status": pv[30], "settings": pv[31],
                "menu": hex((pv[33] << 32) | pv[32]), "catalog_lock": pv[34],
                "worker_count": pv[35], "nvm_guard_latched": pv[37]}
    return st


def do_inject(qmp, gdb_port, master, settle=3.0):
    """Interrupt the guest, inject APP_READY through the stock dispatcher, optionally
    flip the master switch (the exact call the Fenestra menu row makes), then let the
    guest run `settle` seconds so card writes land, before QMP reads state.

    PIE offsets are from build\\card-pkg\\port\\port.elf of the package under test
    (w1-robust, v4)."""
    off_set_master, off_save_diag = 0x342b8, 0xb7ea0
    off_master_on = 0x1a4a8      # FxZ63PortState.fenestra_master_on
    out = {"step": "connect"}
    gc = None
    try:
        gc = GuestCall(gdb_port)
        out["step"] = "app_ready"
        out["stopped_at"] = {"thread": gc.thread, "pc": hex(gc._field(gc.saved, 32)),
                             "sp": hex(gc._field(gc.saved, 31))}
        port_base = struct.unpack("<Q", gc.read(0x401a0010, 8))[0] - 0x1000
        out["port_base"] = hex(port_base)
        msg_addr = gc.MSG
        gc.write(msg_addr, b"\0" * 0x20 + struct.pack("<i", 0x14) + b"\0" * 0x1c)
        st_addr = struct.unpack("<Q", gc.read(CTRL + 8, 8))[0]
        out["port_state_addr"] = hex(st_addr)
        out["master_on_before"] = gc.u32(st_addr + off_master_on)
        # Resume every CPU (plain 'c'): the stock APP_READY handlers talk to the other
        # cores, so resuming one CPU deadlocks in an RTOS syscall.
        out["app_ready"] = gc.call(STOCK_DISPATCH, msg_addr, 1)
        out["master_on_after"] = gc.u32(st_addr + off_master_on)
        out["menu_after"] = hex(struct.unpack("<Q", gc.read(st_addr + 0x80, 8))[0])
        if master is not None and out["app_ready"]["ok"]:
            out["step"] = "set_master"
            # Reset the save diag so a stale value cannot be mistaken for this call.
            gc.write(port_base + off_save_diag, b"\xff" * 12)
            out["set_master"] = gc.call(port_base + off_set_master, st_addr, master)
            diag = struct.unpack("<III", gc.read(port_base + off_save_diag, 12))
            out["save_diag"] = {"step": diag[0], "rc": hex(diag[1]), "bytes": diag[2]}
            out["master_on_final"] = gc.u32(st_addr + off_master_on)
        if not out["app_ready"]["ok"]:
            # The guest did not come back (blocked in an RTOS syscall of the stock
            # APP_READY handlers): restore its registers and let it run.
            out["error"] = "APP_READY dispatch did not return (stop=%r pc=%s)" % (
                out["app_ready"]["stop"], out["app_ready"]["pc"])
        gc.restore()
        gc.close()
        gc = None
        time.sleep(settle)
    except Exception as e:  # report everything: a swallowed error here is a silent no-op
        out["error"] = "%s: %s" % (type(e).__name__, e)
    finally:
        if gc is not None:
            try:
                gc.restore()
            except Exception as e:
                out["restore_error"] = str(e)
            gc.close()
    try:
        out["after"] = qmp_state(qmp)
    except Exception as e:  # QMP may already be gone if the guest crashed QEMU
        out["after_error"] = str(e)
    return out


def install_app_ready_hook(flow, work, master=None, settle=3.0):
    """Make cmd_run (a) start QEMU with a gdbstub and (b) inject APP_READY just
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
                state["inject"] = {"step": "hook", "error": "%s: %s" % (type(e).__name__, e)}
        return orig_cmd(self, execute, **args)

    flow.Qmp.cmd = cmd
    return state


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


def run(flow, package, work, settle=2.0, timeout=90, extra=None, keys="",
        style="default", machine_extra="", inject=False, master=None):
    if QEMU is None:
        raise SystemExit("FENESTRA_QEMU is required")
    eg, store = ensure_installed(work)
    card = work / "card.raw"
    build_mbr_fat32(flow, package_tree(package, extra), card)
    run_dir = work / "run"
    if run_dir.exists():
        shutil.rmtree(run_dir)
    run_dir.mkdir(parents=True)
    for name in ("snor.bin", "nand.img"):
        shutil.copyfile(FIXTURES / name, run_dir / name)
    hook = install_app_ready_hook(flow, work, master, settle) if inject else None
    # Record every guest-memory read so a missing port_state can be explained.
    reads = []
    orig_mem = flow.Qmp.mem

    def logged_mem(self, addr, n):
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
            icount=None, minimal=False, no_store_prop=False,
            style=style, keys=keys, key_delay=4.0, machine_extra=machine_extra))
    finally:
        sys.stdout = saved_stdout
    flow.Qmp.mem = orig_mem
    result = json.loads((run_dir / "result.json").read_text())
    files = fat32_files(card)
    ps = result.get("port_state") or {}
    text = lambda n: files[n].decode("ascii", "replace") if n in files else None
    return {
        "package": str(package),
        "inject": hook["inject"] if hook else None,
        "phase": result.get("phase"), "stage": result.get("stage"),
        "result": result.get("result"), "ready": result.get("ready_seconds"),
        "gate": result.get("gate"), "drive": result.get("drive"),
        "worker_count": ps.get("worker_count"), "journal_status": ps.get("journal_status"),
        "startup_phase": ps.get("startup_phase"), "startup_abnormal": ps.get("startup_abnormal"),
        "menu": ps.get("menu"), "settings": ps.get("settings"),
        "diag": result.get("diag"),
        "after_keys": result.get("after_keys"),
        "bootdiag": text("FENESTRA/BOOTDIAG.TXT"),
        "loadtime": text("FENESTRA/LOADTIME.TXT"),
        "gate_cfg": files["FENESTRA/GATE.CFG"].hex() if "FENESTRA/GATE.CFG" in files else None,
        "journal0": files["FENESTRA/S_236BBD.0"].hex() if "FENESTRA/S_236BBD.0" in files else None,
        "written": sorted(files),
        "mem_reads": reads,
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pkg", required=True)
    ap.add_argument("--work", required=True)
    ap.add_argument("--settle", type=float, default=2.0)
    ap.add_argument("--timeout", type=float, default=90)
    ap.add_argument("--keys", default="")
    ap.add_argument("--style", default="default", choices=["default", "accepted"])
    ap.add_argument("--machine-extra", default="")
    ap.add_argument("--scenario", default="",
                    help="all-off-cold | all-on-cold | module-fault-recovery")
    ap.add_argument("--inject-app-ready", action="store_true",
                    help="after READY, call stock Sysc dispatch with event 0x14 via gdbstub")
    ap.add_argument("--master", type=int, choices=(0, 1), default=None,
                    help="with --inject-app-ready: call fx_z63_fenestra_gate_set_master(state, N) "
                         "(the Fenestra menu master row; N=0 must write GATE.CFG)")
    a = ap.parse_args()
    if FIXTURES is None:
        sys.exit("FENESTRA_FIXTURES is required")
    if QEMU is None:
        sys.exit("FENESTRA_QEMU is required")
    package = Path(a.pkg).resolve()
    work = Path(a.work).resolve()
    work.mkdir(parents=True, exist_ok=True)
    if a.scenario and scenario_extra(a.scenario) is None:
        sys.exit("unknown scenario: " + a.scenario)
    summary = run(load_flow(), package, work, a.settle, a.timeout, keys=a.keys,
                  style=a.style, machine_extra=a.machine_extra,
                  extra=scenario_extra(a.scenario) if a.scenario else None,
                  inject=a.inject_app_ready, master=a.master)
    summary["scenario"] = a.scenario or "cold"
    (work / "coldboot.json").write_text(json.dumps(summary, indent=1))
    print(json.dumps(summary, indent=1))
    sys.exit(0 if summary["phase"] == 4 and summary["result"] == 0 else 1)


if __name__ == "__main__":
    main()
