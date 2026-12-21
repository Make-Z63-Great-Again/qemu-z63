#!/usr/bin/env python3
"""One QEMU cold boot of a Fenestra card package directory (virtual card only).

Reuses z63-tools/fenestra_flow.py for install/run and its LFN
helpers so the machine model and the ctrl/port_state probe stay single-sourced.
Prints one JSON summary; exit 0 only when phase==4 and result==0.

--inject-app-ready: after READY, call the stock Sysc system_dispatch(message
{event=0x14 APP_READY}, sync=1) from QEMU's gdbstub. Port.c only runs the
APP_READY branch (BOOTDIAG app_ready/menu_install, menu_install) when the
stock RTOS dispatches that event, which the QEMU model never does by itself.
--hotplug: after APP_READY, eject/reinsert CFexpress and inject CardMountComplete.
--expect-workers N: require the exact observed module worker count.

Checks the full card image against the package tree, samples all AArch64 vCPUs
and the MCU over QMP, reads MMU/cache system registers over gdbstub, and fails
on a serial '!! exception !!' even if the control page reached phase 4.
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
from pyfatfs.PyFatFS import PyFatFS  # installed; read-only, to read back guest writes

ROOT = Path(__file__).resolve().parents[1]
FLOW = Path(os.environ.get("FENESTRA_FLOW", ROOT / "z63-tools" / "fenestra_flow.py"))
FIXTURES = Path(os.environ["FENESTRA_FIXTURES"]) if os.environ.get("FENESTRA_FIXTURES") else None
QEMU = Path(os.environ["FENESTRA_QEMU"]) if os.environ.get("FENESTRA_QEMU") else None
CTRL = 0x401ff000            # boot control page (phase, gate, port_state ptr, alias_va)
STOCK_DISPATCH = 0x40d66ef0  # Sysc system_dispatch(message, sync); hooked by the loader
FS_OPEN = 0x402e3674         # PrFILE2 open(path, flags, attr)
FS_CLOSE = 0x402e36d4        # PrFILE2 close(fd)
FS_READ = 0x402e3774         # PrFILE2 read(fd, buf, len, &done)
FS_WRITE = 0x402e37e0        # PrFILE2 write(fd, buf, len, &done) (Port fx_z63_journal_native_write)
PART_LBA = 63
MMU_CONTEXT = 0xa04edb048    # stock rtos.mmu.context (FxNativeMmuContext)

GATE_BITS = {
    1 << 0: "AFTER", 1 << 1: "ATTACHED", 1 << 2: "ABORT", 1 << 3: "READY",
    1 << 4: "COMMITTING", 1 << 5: "COMMITTED", 1 << 6: "ROLLBACK_FAILED",
    1 << 7: "COMMIT_UNCERTAIN", 1 << 8: "BARRIER_EXPIRED", 1 << 9: "START_OPEN",
    1 << 10: "START_CLOSED", 1 << 11: "WORKERS_CLAIMED",
    1 << 12: "WORKERS_CONFIRMED", 1 << 13: "APP_READY",
}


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


def flatten_tree(tree, prefix=""):
    out = {}
    for name, val in tree.items():
        key = prefix + name
        if isinstance(val, dict):
            out.update(flatten_tree(val, key + "/"))
        else:
            out[key] = val
    return out


def card_build_report(tree, built):
    expected = flatten_tree(tree)
    missing = sorted(k for k in expected if k not in built)
    mismatched = sorted(k for k in expected if k in built and built[k] != expected[k])
    wlms = sorted(k.rsplit("/", 1)[-1] for k in expected if k.lower().endswith(".wlm"))
    def fits_83(name):
        base, dot, ext = name.partition(".")
        return bool(dot and len(base) <= 8 and 1 <= len(ext) <= 3 and "." not in ext)
    short_wlms = [n for n in wlms if fits_83(n)]
    manifests = sorted(k for k in expected if k.lower().endswith(".manifest.json"))
    return {
        "expected_files": len(expected),
        "fat_files": len(built),
        "missing": missing,
        "size_or_bytes_mismatch": mismatched,
        "manifests": len(manifests),
        "wlms": len(wlms),
        "wlms_83": short_wlms,
        "wlms_long_for_catalog": sorted(set(wlms) - set(short_wlms)),
        "has_running_flag": "FENESTRA/B_236BBD.FLG" in built,
    }


def parse_serial(path):
    out = {"bytes": 0, "exception": None}
    if not path.is_file():
        return out
    text = path.read_text(errors="replace")
    out["bytes"] = len(text)
    marker = "**** !! exception !! ****"
    pos = text.find(marker)
    if pos < 0:
        return out
    block = re.sub(r"\x1b\[[0-9;]*m", "", text[pos:pos + 6000])
    def grab(pattern, cast=str):
        m = re.search(pattern, block, re.M)
        if not m:
            return None
        try:
            return cast(m.group(1), 16) if cast is int else m.group(1).strip()
        except ValueError:
            return m.group(1).strip()
    stack = re.findall(r"\[([0-9a-fA-F]+)\]\s+([0-9a-fA-F]{16})\s+([0-9a-fA-F]{16})", block)
    out["exception"] = {
        "cpu": grab(r"cpu no\s*:\s*(\d+)"),
        "task": grab(r"^\s*task\s*:\s*(.+)$"),
        "run_task": grab(r"run task\s*:\s*(.+)$"),
        "ec": grab(r"EC\s*=\s*([0-9A-Fa-f]+)"),
        "iss": grab(r"ISS\s*:\s*(0x[0-9A-Fa-f]+)"),
        "pc": grab(r"PC\s*:\s*(0x[0-9A-Fa-f]+)"),
        "sp": grab(r"SP\s*:\s*(0x[0-9A-Fa-f]+)"),
        "far": grab(r"FAR\s*=\s*([0-9A-Fa-f]+)"),
        "esr": grab(r"ESR\s*=\s*([0-9A-Fa-f]+)"),
        "stack": [{"addr": "0x" + a, "w0": "0x" + b, "w1": "0x" + c} for a, b, c in stack[:12]],
    }
    return out


def parse_qemu_err(path):
    out = {"bytes": 0, "power_off": None, "cpu_release": []}
    if not path.is_file():
        return out
    text = path.read_text(errors="replace")
    out["bytes"] = len(text)
    lines = text.splitlines()
    power = [line.strip() for line in lines if "Z63_POWER:" in line]
    out["power_off"] = power[-1] if power else None
    out["cpu_release"] = [line.split("CPU_RELEASE", 1)[-1].strip()
                          for line in lines if "CPU_RELEASE" in line][-4:]
    return out


def parse_hmp_cpus(text):
    out = []
    for line in (text or "").splitlines():
        m = re.search(r"CPU #(\d+): thread_id=(\d+) model=(\S+)", line)
        if m:
            out.append({"cpu": int(m.group(1)), "thread_id": int(m.group(2)),
                        "model": m.group(3)})
    return out


def parse_hmp_registers(text):
    out = {}
    matches = list(re.finditer(r"CPU#(\d+)\s*", text or ""))
    for index, match in enumerate(matches):
        start = match.end()
        end = matches[index + 1].start() if index + 1 < len(matches) else len(text)
        block = text[start:end]
        pc = re.search(r"PC=([0-9A-Fa-f]+)", block)
        sp = re.search(r"SP=([0-9A-Fa-f]+)", block)
        lr = re.search(r"X30=([0-9A-Fa-f]+)", block)
        pstate = re.search(r"PSTATE=([0-9A-Fa-f]+)", block)
        el = re.search(r"(?:NS )?EL(\d)[th]", block)
        out["cpu" + match.group(1)] = {
            "pc": "0x" + pc.group(1).lower() if pc else None,
            "sp": "0x" + sp.group(1).lower() if sp else None,
            "lr": "0x" + lr.group(1).lower() if lr else None,
            "pstate": pstate.group(1) if pstate else None,
            "el": {"level": int(el.group(1)) if el else None,
                   "stack": "h" if el and el.group(0).endswith("h") else ("t" if el else None)},
        }
    return out


def read_mmu_context(qmp):
    words = qmp.mem(MMU_CONTEXT, 22)
    if len(words) < 22:
        return {"error": "short read"}
    raw = b"".join(struct.pack("<I", w) for w in words)
    return {
        "root": hex(struct.unpack_from("<Q", raw, 0x00)[0]),
        "pool": hex(struct.unpack_from("<Q", raw, 0x08)[0]),
        "pages": struct.unpack_from("<I", raw, 0x10)[0],
        "allocated": raw[0x14:0x28].hex(),
        "physical_root": hex(struct.unpack_from("<Q", raw, 0x28)[0]),
        "physical_pool": hex(struct.unpack_from("<Q", raw, 0x30)[0]),
        "private_roots": raw[0x38],
        "roots": [hex(x) for x in struct.unpack_from("<3Q", raw, 0x40)],
    }


def decode_sysregs(sysregs):
    if not sysregs:
        return {}
    out = {"available_count": sysregs.get("available_count", 0)}
    for key, regs in sysregs.items():
        if not key.startswith("cpu") or not isinstance(regs, dict):
            continue
        sctlr = regs.get("SCTLR_EL1")
        tcr = regs.get("TCR_EL1")
        mair = regs.get("MAIR_EL1")
        dec = {}
        if isinstance(sctlr, int):
            dec["sctlr"] = {"M": sctlr & 1, "A": (sctlr >> 1) & 1, "C": (sctlr >> 2) & 1,
                            "I": (sctlr >> 12) & 1, "WXN": (sctlr >> 19) & 1,
                            "EE": (sctlr >> 25) & 1}
        if isinstance(tcr, int):
            dec["tcr"] = {"T0SZ": tcr & 0x3f, "EPD0": (tcr >> 7) & 1,
                          "IRGN0": (tcr >> 8) & 3, "ORGN0": (tcr >> 10) & 3,
                          "SH0": (tcr >> 12) & 3, "TG0": (tcr >> 14) & 3,
                          "T1SZ": (tcr >> 16) & 0x3f, "EPD1": (tcr >> 23) & 1,
                          "IRGN1": (tcr >> 24) & 3, "ORGN1": (tcr >> 26) & 3,
                          "SH1": (tcr >> 28) & 3, "TG1": (tcr >> 30) & 3,
                          "IPS": (tcr >> 32) & 7}
        if isinstance(mair, int):
            dec["mair"] = hex(mair)
        out[key] = dec
    return out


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


def gdb_xfer(r, name):
    """Read a gdbstub feature XML file in offset chunks."""
    out = ""
    offset = 0
    while True:
        reply = r.cmd("qXfer:features:read:%s:%x,fff" % (name, offset))
        if reply[:1] not in ("m", "l"):
            return None
        out += reply[1:]
        offset += len(reply) - 1
        if reply[:1] == "l":
            return out


def gdb_sysreg_numbers(r):
    xml = gdb_xfer(r, "system-registers.xml")
    if not xml:
        return {}
    out = {}
    for m in re.finditer(r'name="([^"]+)"[^>]*regnum="([0-9]+)"', xml):
        out[m.group(1)] = int(m.group(2))
    return out


def gdb_read_sysregs(r, threads=("1", "2", "3"), restore_thread=None):
    """Read MMU/cache system registers from each AArch64 vCPU via gdbstub."""
    numbers = gdb_sysreg_numbers(r)
    names = ("SCTLR_EL1", "TCR_EL1", "TTBR0_EL1", "TTBR1_EL1", "MAIR_EL1",
             "CPACR_EL1", "VBAR_EL1")
    out = {"available_count": len(numbers)}
    for th in threads:
        if not r.cmd("Hg" + th).startswith("OK"):
            continue
        regs = {}
        for name in names:
            if name not in numbers:
                continue
            reply = r.cmd("p%x" % numbers[name])
            if reply.startswith("E") or not reply:
                regs[name] = {"error": reply}
                continue
            raw = bytes.fromhex(reply)
            regs[name] = int.from_bytes(raw, "little")
        if regs:
            out["cpu" + th] = regs
    if restore_thread:
        r.cmd("Hg" + restore_thread)
    return out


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
            if 0 < pc < (1 << 64) and sp > 0 and len(ctrl) == 8 and not ctrl.startswith("E"):
                self.thread = th
                break
        if self.thread is None:
            raise RuntimeError("no live gdb thread maps the ctrl page: %r" % self.probe)
        self.saved = g
        alias = struct.unpack("<Q", self.read(CTRL + 40, 8))[0]
        # CAPSVC's own stack is 8 KiB and FILESRV's MMU root does not map the
        # loader's 0x70000000 alias; use a scratch area in top-of-DRAM for the
        # injected call stack and IPC buffers, restored on exit.
        self.scratch = 0xa3f000000
        self.MSG = self.scratch + 0x1000
        self.sp = self.scratch + 0xff00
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
    if len(v) >= 40:
        st["gate_bits"] = [name for bit, name in sorted(GATE_BITS.items()) if v[1] & bit]
    if len(v) >= 40 and v[2]:
        st["port_state_addr"] = (v[3] << 32) | v[2]
        pv = qmp.mem(st["port_state_addr"], 64)
        if len(pv) >= 48:
            ps = {
                "startup_phase": pv[0], "startup_abnormal": pv[6],
                "journal_status": pv[30], "settings": pv[31],
                "menu": hex((pv[33] << 32) | pv[32]), "catalog_lock": pv[34],
                "worker_count": pv[35], "cleanup_claimed": pv[36],
                "nvm_guard_latched": pv[37],
                "word38": pv[38], "word39": pv[39], "word46": pv[46], "word47": pv[47],
                "workers_db8": hex((pv[41] << 32) | pv[40]),
                "workers_d7": hex((pv[43] << 32) | pv[42]),
                "residents_d7": hex((pv[45] << 32) | pv[44]),
            }
            base = st["port_state_addr"]
            for label, off in (("maintenance_ticks_db8", 0x196830),
                               ("maintenance_ticks_d7", 0x196848),
                               ("activation_pending_d7", 0x19684c)):
                try:
                    ps[label] = qmp.mem(base + off, 1)[0]
                except Exception as e:
                    ps[label] = None
                    ps[label + "_error"] = str(e)
            ptr_db8 = int(ps["workers_db8"], 16)
            ptr_d7 = int(ps["workers_d7"], 16)
            if ptr_db8 >= 0x100000 or (ps["maintenance_ticks_db8"] or 0) > 0:
                ps["layout_guess"] = "db8e90a"
                ps["maintenance_ticks"] = ps["maintenance_ticks_db8"]
            elif (ps["word39"] or ptr_d7 >= 0x100000 or
                  (ps["maintenance_ticks_d7"] or 0) > 0 or
                  ps["activation_pending_d7"] == 1):
                ps["layout_guess"] = "d7f5a02"
                ps["maintenance_ticks"] = ps["maintenance_ticks_d7"]
                ps["app_ready"] = ps["word38"]
                ps["activation_pending"] = ps["activation_pending_d7"]
            else:
                ps["layout_guess"] = "unknown"
                ps["maintenance_ticks"] = None
            st["port_state"] = ps
    return st


def sample_guest(qmp):
    out = {"host_time": round(time.time(), 3)}
    try:
        out["state"] = qmp_state(qmp)
    except Exception as e:
        out["state_error"] = str(e)
    try:
        out["mmu_context"] = read_mmu_context(qmp)
    except Exception as e:
        out["mmu_context_error"] = str(e)
    try:
        out["cpus"] = parse_hmp_cpus(qmp.hmp("info cpus"))
        out["cpu_states"] = parse_hmp_registers(qmp.hmp("info registers -a"))
    except Exception as e:
        out["hmp_error"] = str(e)
    return out


def probe_diag_file(gc):
    """Write FENESTRA\\DIAG.TXT via the stock PrFILE2 service and read it back."""
    buf = gc.scratch + 0x2000
    msg = gc.MSG
    payload = b"qemu-native-diag-probe\n"
    gc.write(msg, b"A:\\FENESTRA\\DIAG.TXT\0")
    out = {}
    gc.write(msg + 0x180, b"\0" * 8)
    r_open = gc.call(FS_OPEN, msg, 0x302, 0, timeout=8.0)
    fd = int(r_open["x0"], 16)
    out["open"] = r_open
    out["fd"] = fd
    if fd >= 0x80000000:
        return out
    gc.write(buf, payload)
    r_write = gc.call(FS_WRITE, fd, buf, len(payload), msg + 0x180, timeout=8.0)
    out["write"] = r_write
    out["close_write"] = gc.call(FS_CLOSE, fd, timeout=8.0)
    written = gc.u32(msg + 0x180)
    out["written"] = written
    gc.write(msg, b"A:\\FENESTRA\\DIAG.TXT\0")
    r_reopen = gc.call(FS_OPEN, msg, 0, 0, timeout=8.0)
    fd2 = int(r_reopen["x0"], 16)
    out["reopen"] = r_reopen
    if fd2 < 0x80000000:
        gc.write(buf, b"\0" * 64)
        gc.write(msg + 0x184, b"\0" * 8)
        r_read = gc.call(FS_READ, fd2, buf, 64, msg + 0x184, timeout=8.0)
        actual = gc.u32(msg + 0x184)
        got = gc.read(buf, written if written < 64 else 64)
        out["read"] = r_read
        out["read_done"] = actual
        out["read_bytes"] = got.decode("ascii", "replace")
        out["match"] = (got == payload)
        out["close_read"] = gc.call(FS_CLOSE, fd2, timeout=8.0)
    return out


def do_inject(qmp, gdb_port, master, settle=3.0, hotplug=False, probe_diag=False):
    """Interrupt the guest, inject APP_READY through the stock dispatcher, optionally
    flip the master switch (the exact call the Fenestra menu row makes), then let the
    guest run `settle` seconds so card writes land, before QMP reads state.

    Uses only stock firmware entry points; no Port ELF symbols are required."""
    out = {"step": "connect"}
    gc = None
    def poll_state():
        st = qmp_state(qmp)
        ps = st.get("port_state") or {}
        return {
            "host_time": round(time.time(), 3),
            "phase": int(st["ctrl"][0], 16) if st.get("ctrl") else None,
            "gate": st["ctrl"][1] if len(st.get("ctrl") or []) > 1 else None,
            "worker_count": ps.get("worker_count"),
            "journal_status": ps.get("journal_status"),
            "settings": ps.get("settings"),
            "maintenance_ticks": ps.get("maintenance_ticks"),
            "activation_pending": ps.get("activation_pending"),
            "app_ready": ps.get("app_ready"),
        }
    def run_and_poll(seconds):
        samples = []
        deadline = time.monotonic() + max(0.0, seconds)
        while True:
            try:
                samples.append(poll_state())
            except Exception as e:
                samples.append({"error": "%s: %s" % (type(e).__name__, e)})
                break
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                break
            time.sleep(min(0.5, remaining))
        return samples
    try:
        out["before"] = sample_guest(qmp)
        gc = GuestCall(gdb_port)
        try:
            out["sysregs"] = gdb_read_sysregs(gc.r, restore_thread=gc.thread)
        except Exception as e:
            out["sysregs_error"] = str(e)
        out["step"] = "app_ready"
        out["stopped_at"] = {"thread": gc.thread, "pc": hex(gc._field(gc.saved, 32)),
                             "sp": hex(gc._field(gc.saved, 31))}
        msg_addr = gc.MSG
        gc.write(msg_addr, b"\0" * 0x20 + struct.pack("<i", 0x14) + b"\0" * 0x1c)
        st_addr = struct.unpack("<Q", gc.read(CTRL + 8, 8))[0]
        out["port_state_addr"] = hex(st_addr)
        # Resume every CPU (plain 'c'): the stock APP_READY handlers talk to the other
        # cores, so resuming one CPU deadlocks in an RTOS syscall.
        out["app_ready"] = gc.call(STOCK_DISPATCH, msg_addr, 1)
        out["menu_after"] = (hex(struct.unpack("<Q", gc.read(st_addr + 0x80, 8))[0])
                             if st_addr >= 0x10000 else None)
        if out["app_ready"]["ok"]:
            if probe_diag:
                out["diag_probe"] = probe_diag_file(gc)
            gc.restore()
            gc.close()
            gc = None
            qmp.cmd("cont")
            out["samples"] = run_and_poll(settle)
            if hotplug:
                qmp.cmd("qom-set", path="/machine", property="cfexpress-card", value=False)
                time.sleep(1.0)
                qmp.cmd("qom-set", path="/machine", property="cfexpress-card", value=True)
                time.sleep(1.0)
                qmp.cmd("stop")
                gc = GuestCall(gdb_port)
                msg_addr = gc.MSG
                gc.write(msg_addr, b"\0" * 0x20 + struct.pack("<I", 0x19) +
                         struct.pack("<I", 0) + struct.pack("<I", 0) + b"\0" * 0x14)
                out["card_mount_complete"] = gc.call(STOCK_DISPATCH, msg_addr, 1)
                out["mount_latch_after"] = gc.u32(CTRL + 48)
                gc.restore()
                gc.close()
                gc = None
                qmp.cmd("cont")
                out["samples_after_hotplug"] = run_and_poll(settle)
            out["after"] = sample_guest(qmp)
            return out
        if not out["app_ready"]["ok"]:
            # The guest did not come back (blocked in an RTOS syscall of the stock
            # APP_READY handlers): restore its registers and let it run.
            out["error"] = "APP_READY dispatch did not return (stop=%r pc=%s)" % (
                out["app_ready"]["stop"], out["app_ready"]["pc"])
        gc.restore()
        gc.close()
        gc = None
        out["samples"] = run_and_poll(settle)
    except Exception as e:  # report everything: a swallowed error here is a silent no-op
        out["error"] = "%s: %s" % (type(e).__name__, e)
    finally:
        if gc is not None:
            try:
                gc.restore()
            except Exception as e:
                out["restore_error"] = str(e)
            gc.close()
    out["after"] = sample_guest(qmp)
    return out


def do_inspect(qmp, gdb_port):
    out = {"step": "inspect", "after": sample_guest(qmp)}
    try:
        r = Rsp(gdb_port, timeout=10)
        r.cmd("qSupported:multiprocess+")
        r.cmd("?")
        out["sysregs"] = gdb_read_sysregs(r)
        r.close(detach=True)
    except Exception as e:
        out["sysregs_error"] = "%s: %s" % (type(e).__name__, e)
    return out


def install_app_ready_hook(flow, work, master=None, settle=3.0, hotplug=False,
                           inject=False, probe_diag=False):
    """Make cmd_run (a) start QEMU with a gdbstub and (b) inject APP_READY just
    before it quits, then re-read ctrl/port_state so the effect is captured."""
    gdb_port = free_port()
    state = {"gdb_port": gdb_port, "inject": None, "inspect": None, "done": False}
    orig_popen = flow.subprocess.Popen

    def popen(cmd, *a, **k):
        if isinstance(cmd, list) and any(str(x).startswith("nikon-z63") for x in cmd):
            cmd = list(cmd) + ["-gdb", "tcp:127.0.0.1:%d" % gdb_port]
        return orig_popen(cmd, *a, **k)

    flow.subprocess.Popen = popen
    orig_cmd = flow.Qmp.cmd

    def cmd(self, execute, **args):
        if execute == "quit" and not state["done"]:
            state["done"] = True
            try:
                phase = None
                try:
                    v = self.mem(CTRL, 1)
                    phase = v[0] if v else None
                except Exception:
                    pass
                if inject and phase == 4:
                    state["inject"] = do_inject(self, gdb_port, master, settle, hotplug, probe_diag)
                else:
                    state["inspect"] = do_inspect(self, gdb_port)
                    if inject:
                        state["inject_skipped_phase"] = phase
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
        style="default", machine_extra="", inject=False, master=None, hotplug=False,
        expect_workers=None, probe_diag=False, icount=None):
    if QEMU is None:
        raise SystemExit("FENESTRA_QEMU is required")
    started = time.monotonic()
    eg, store = ensure_installed(work)
    card = work / "card.raw"
    tree = package_tree(package, extra)
    flow.build_mbr_fat32(tree, card)
    built_before = fat32_files(card)
    card_build = card_build_report(tree, built_before)
    package_has_flag = (package / "FENESTRA" / "B_236BBD.FLG").is_file()
    card_build["package_running_flag"] = package_has_flag
    card_build["scenario_running_flag"] = "B_236BBD.FLG" in (extra or {})
    run_dir = work / "run"
    if run_dir.exists():
        shutil.rmtree(run_dir)
    run_dir.mkdir(parents=True)
    for name in ("snor.bin", "nand.img"):
        shutil.copyfile(FIXTURES / name, run_dir / name)
    hook = install_app_ready_hook(flow, work, master, settle, hotplug, inject, probe_diag)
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
            icount=icount, minimal=False, no_store_prop=False,
            style=style, keys=keys, key_delay=4.0, machine_extra=machine_extra))
    finally:
        sys.stdout = saved_stdout
    flow.Qmp.mem = orig_mem
    result = json.loads((run_dir / "result.json").read_text())
    files = fat32_files(card)
    ps = result.get("port_state") or {}
    inject_info = hook["inject"] if hook else None
    inspect_info = hook["inspect"] if hook else None
    after_state = None
    if inject_info and inject_info.get("after"):
        after_state = (inject_info["after"].get("state") or {}).get("port_state")
    elif inspect_info and inspect_info.get("after"):
        after_state = (inspect_info["after"].get("state") or {}).get("port_state")
    guest_state = after_state or ps
    serial = parse_serial(run_dir / "serial.log")
    qemu_err = parse_qemu_err(run_dir / "qemu.err.log")
    expected = flatten_tree(tree)
    mutable = ("FENESTRA/S_236BBD.", "FENESTRA/B_236BBD.", "FENESTRA/BOOTDIAG.TXT",
               "FENESTRA/LOADTIME.TXT", "FENESTRA/DIAG.TXT", "FENESTRA/GATE.CFG",
               "FENESTRA/MODULES.CFG", "FENESTRA/FN3.CFG", "FENESTRA/LUT.CFG")
    unexpected_changes = sorted(
        k for k in expected
        if not any(k == m or k.startswith(m) for m in mutable)
        and (k not in files or files[k] != expected[k])
    )
    samples = (inject_info or {}).get("samples") or []
    valid = [s for s in samples if isinstance(s, dict) and s.get("worker_count") is not None]
    maintenance = [s.get("maintenance_ticks") for s in valid if s.get("maintenance_ticks") is not None]
    workers = [s.get("worker_count") for s in valid if s.get("worker_count") is not None]
    activation = max([s.get("activation_pending") or 0 for s in valid] or [0])
    maintenance_advanced = len(maintenance) >= 2 and max(maintenance) > min(maintenance)
    workers_advanced = len(workers) >= 2 and max(workers) > min(workers)
    deferred_stalled = bool(activation and not maintenance_advanced and not workers_advanced)
    sysregs = None
    if inject_info:
        sysregs = inject_info.get("sysregs")
    elif inspect_info:
        sysregs = inspect_info.get("sysregs")
    text = lambda n: files[n].decode("ascii", "replace") if n in files else None
    worker_count = guest_state.get("worker_count") if guest_state else ps.get("worker_count")
    return {
        "package": str(package),
        "card": card_build,
        "card_unexpected_changes": unexpected_changes,
        "timing": {
            "host_seconds": round(time.monotonic() - started, 3),
            "host_ready_seconds": result.get("ready_seconds"),
            "settle_seconds": settle,
        },
        "serial": serial,
        "qemu_err": qemu_err,
        "sysregs": sysregs,
        "sysregs_decoded": decode_sysregs(sysregs),
        "deferred_startup_stalled": deferred_stalled,
        "inject": inject_info,
        "inject_skipped_phase": hook.get("inject_skipped_phase"),
        "inspect": inspect_info,
        "phase": result.get("phase"), "stage": result.get("stage"),
        "result": result.get("result"), "ready": result.get("ready_seconds"),
        "gate": result.get("gate"), "drive": result.get("drive"),
        "worker_count": guest_state.get("worker_count", ps.get("worker_count")),
        "journal_status": guest_state.get("journal_status", ps.get("journal_status")),
        "startup_phase": ps.get("startup_phase"), "startup_abnormal": ps.get("startup_abnormal"),
        "menu": guest_state.get("menu", ps.get("menu")),
        "settings": guest_state.get("settings", ps.get("settings")),
        "guest_state": guest_state,
        "expect_workers": expect_workers,
        "workers_match": (worker_count == expect_workers) if expect_workers is not None else None,
        "diag": result.get("diag"),
        "after_keys": result.get("after_keys"),
        "bootdiag": text("FENESTRA/BOOTDIAG.TXT"),
        "diag_txt": text("FENESTRA/DIAG.TXT"),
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
    ap.add_argument("--hotplug", action="store_true",
                    help="with --inject-app-ready: eject/reinsert CFexpress and inject CardMountComplete (0x19)")
    ap.add_argument("--expect-workers", type=int, default=None,
                    help="require this exact module worker count (e.g. 3 for long-name WLMs, 15 with short names)")
    ap.add_argument("--probe-diag", action="store_true",
                    help="with --inject-app-ready: write/read FENESTRA\\DIAG.TXT via PrFILE2 (diagnostic)")
    ap.add_argument("--icount", type=int, default=None,
                    help="pass -icount shift=N,sleep=off to QEMU (deterministic virtual clock)")
    ap.add_argument("--master", type=int, choices=(0, 1), default=None,
                    help="deprecated: Port PIE offsets are build-specific and no longer called")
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
                  inject=a.inject_app_ready, master=a.master, hotplug=a.hotplug,
                  expect_workers=a.expect_workers, probe_diag=a.probe_diag,
                  icount=a.icount)
    summary["scenario"] = a.scenario or "cold"
    (work / "coldboot.json").write_text(json.dumps(summary, indent=1))
    print(json.dumps(summary, indent=1))
    ok = summary["phase"] == 4 and summary["result"] == 0
    if summary["serial"].get("exception"):
        ok = False
    wc = summary.get("worker_count")
    if a.expect_workers is not None:
        ok = ok and wc == a.expect_workers
    elif a.scenario != "module-fault-recovery":
        ok = ok and (wc or 0) > 0
    if (summary["card"].get("package_running_flag") and
            a.scenario != "module-fault-recovery"):
        ok = False
    if a.hotplug and not ((summary.get("inject") or {}).get("card_mount_complete") or {}).get("ok"):
        ok = False
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
