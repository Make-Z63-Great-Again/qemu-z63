#!/usr/bin/env python3
"""Real-camera incident replay set for the Z6III QEMU model.

Boots one card package once and replays incidents that already happened on
the real camera, reading what the camera code itself keeps (Port state,
worker records) and what it writes to the virtual card (BOOTREC.TXT,
DIAG.TXT). Every check is red on the package that had the bug and green on
the one that fixed it. What the model cannot reproduce is reported as
"unsupported" with the real-camera field that stands in for it.

Default scenario = the camera's: nothing is ready until the SET-UP menu
opens and Port finishes APP_READY from there (ar_src=3). --mode inject is
qemu-coldboot.py --inject-app-ready (ar_src=1): the simulator readying
early. It is never the default; c1 is reported red there on purpose.

Port addresses come from the package's own port.elf (FENESTRA_PORT_ELF, or
port/port.elf beside the package) and the struct layout from the source
tree it was built from (tools/port_offs.py --src <tree> --out <json>).
Nothing is hardcoded per package.
"""
import argparse
import hashlib
import importlib.util
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("qemu_coldboot", HERE / "qemu-coldboot.py")
qc = importlib.util.module_from_spec(spec)
spec.loader.exec_module(qc)

SETUP_PAGE = 690             # stock SET-UP menu page id
FX_BOOT_SHUTDOWN = 8         # stock Sysc event id
PHYS_MASK = 0x0000FFFFFFFFF000
H265_PAGE, NRAW_PAGE = 0x7004, 0x7005
HEAP_BUDGET = 4 * 1024 * 1024
MANIFEST_SUFFIX = ".manifest.json"
REQUIRED = ("z63_port_gate", "fx_z63_menu_page", "fx_z63_port_app_ready_src",
            "fx_card_boot_clock_ms", "fx_z63_plugin_result_count",
            "fx_z63_plugin_result_get", "heap_reserved", "fx_card_port_phase",
            "own_row_select", "fx_z63_session_layout_stacks",
            "fx_z63_fenestra_gate_set_master", "z63_menu2_select")


def elf_image_bytes(elf_path):
    """Concatenated PT_LOAD bytes of a PIE ELF, i.e. what P_<tag>.BIN holds."""
    data = Path(elf_path).read_bytes()
    if data[:4] != b"\x7fELF" or data[4] != 2:
        return b""
    phoff = struct.unpack_from("<Q", data, 0x20)[0]
    phentsize, phnum = struct.unpack_from("<HH", data, 0x36)
    image = bytearray()
    for i in range(phnum):
        p_type, _flags, p_offset, _vaddr, p_paddr, p_filesz = struct.unpack_from(
            "<IIQQQQ", data, phoff + i * phentsize)
        if p_type != 1 or not p_filesz:
            continue
        if p_paddr > len(image):
            image += b"\0" * (p_paddr - len(image))
        image[p_paddr:p_paddr + p_filesz] = data[p_offset:p_offset + p_filesz]
    return bytes(image)


def find_port_elf(package, work):
    """The port.elf whose load image is the package's P_<tag>.BIN."""
    explicit = os.environ.get("FENESTRA_PORT_ELF")
    cands = [Path(explicit)] if explicit else []
    for root in (package.parent, Path(work)):
        if root.is_dir():
            cands += sorted(root.glob("port/port.elf")) + sorted(root.glob("*/port/port.elf"))
    ports_dir = package / "FENESTRA" / "PORTS"
    ports = sorted(ports_dir.glob("P_*.BIN")) if ports_dir.is_dir() else []
    want = ports[0].read_bytes() if ports else b""
    head = struct.unpack_from("<I", want, 8)[0] if want else 0
    for c in cands:
        if not c.is_file():
            continue
        # P_<tag>.BIN is the ELF image with its 0xf8-byte FNP1 header patched;
        # the body is what identifies the build.
        img = elf_image_bytes(c)
        if (want and len(img) > head + 65536 and len(want) > head + 65536
                and img[head:head + 65536] == want[head:head + 65536]):
            return c.resolve()
    return None


def read_symbols(elf, cache=None):
    if cache is not None and cache.is_file():
        try:
            return json.loads(cache.read_text())
        except (OSError, ValueError):
            pass
    llvm = Path(os.environ.get("FENESTRA_LLVM_BIN", ""))
    nm = llvm / ("llvm-nm.exe" if os.name == "nt" else "llvm-nm")
    if not nm.is_file():
        found = shutil.which("llvm-nm")
        if not found:
            raise SystemExit("llvm-nm not found: set FENESTRA_LLVM_BIN")
        nm = Path(found)
    # A loaded host can stall llvm-nm for minutes; the symbol table is worth
    # the wait once, then it is cached next to the run.
    out = subprocess.run([str(nm), "-n", str(elf)], capture_output=True, text=True,
                         check=False, timeout=300).stdout
    syms = {}
    for line in out.splitlines():
        f = line.split()
        if len(f) >= 3 and re.fullmatch(r"[0-9a-fA-F]+", f[0]):
            syms[f[-1]] = int(f[0], 16)
    if cache is not None and syms:
        try:
            cache.write_text(json.dumps(syms))
        except OSError:
            pass
    return syms


def x0(res):
    v = res.get("x0") or "0"
    return int(v, 16) if isinstance(v, str) else int(v)


def branch_target(word, site):
    delta = word & 0x03ffffff
    if delta & 0x02000000:
        delta -= 0x04000000
    return (site + (delta << 2)) & 0xffffffffffffffff


def with_guest(gdb_port, fn):
    gc = qc.GuestCall(gdb_port)
    try:
        out = fn(gc)
        gc.restore()
        return out
    finally:
        gc.close()


def u32(gc, addr):
    return struct.unpack("<I", gc.read(addr, 4))[0]


def u64(gc, addr):
    return struct.unpack("<Q", gc.read(addr, 8))[0]


class Port:
    """Port base, FxZ63PortState address and the menu2 rows of this boot."""

    def __init__(self, gc, syms, offs):
        self.syms, self.offs = syms, offs
        self.base = u64(gc, 0x401a0010) - syms["z63_port_gate"]
        self.state = u64(gc, qc.CTRL + 8)
        if not self.base or not self.state:
            raise RuntimeError("Port not mapped (base=%#x state=%#x)" % (self.base, self.state))

    def fn(self, name):
        return self.base + self.syms[name]

    def rows(self, gc):
        """{row_id: slot_addr} of the menu2 rows the plugins registered."""
        o, rows = self.offs, {}
        for i in range(o["rows"]):
            slot = self.state + o["menu2"] + i * o["slot_size"]
            if not u32(gc, slot + o["in_use"]):
                continue
            rid = gc.read(slot + o["slot_id"], 32).split(b"\0", 1)[0]
            if rid:
                rows[rid.decode("ascii", "replace")] = slot
        return rows

    def hook(self, gc, kind):
        """The camera-side value a menu click has to reach."""
        o = self.offs
        if kind == "h265":
            _seq, active, num, den = struct.unpack("<4I", gc.read(self.state + o["h265_hook"], 16))
            # state->h265: {lock, rev, st, owner, generation, bound}; tier = st & 7
            st = struct.unpack("<6I", gc.read(self.state + o["h265"], 24))[2]
            return {"active": active, "tier": st & 7, "num": num, "den": den}
        _seq, valid, rev = struct.unpack("<3I", gc.read(self.state + o["nraw_hook"], 12))
        policy = self.state + o["nraw_hook"] + o["nh_words"]
        tier = u32(gc, policy + o["ps_tier"])
        lmap = struct.unpack("<36I", gc.read(policy + o["ps_lmap"], 144))
        return {"hook_valid": valid, "hook_rev": rev,
                "tier": -1 if tier == 0xFFFFFFFF else tier,
                "map_orig2": lmap[tier * 9 + 2] if tier < 4 else -1}

    def click(self, gc, page_id, row_id):
        """One user click on a menu2 row, the way menu.c's own_row_select
        handles it (cursor on the row's position in its option page); returns
        its rc or None when the row is not there."""
        o = self.offs
        rows = self.rows(gc)
        if row_id not in rows:
            return None
        pg = x0(gc.call(self.fn("fx_z63_menu_page"), 2, page_id, timeout=5.0))
        if not pg:
            # An older plugin registers the row but never builds its option
            # page; selecting the row's slot is what a click would reach.
            return x0(gc.call(self.fn("z63_menu2_select"), rows[row_id], timeout=5.0))
        # Position inside the option page = rank of the row's order among
        # the rows that share its prefix (h265.t*, nraw.*; .tier is the parent row).
        prefix = row_id.split(".")[0] + "."
        siblings = sorted((r for r in rows if r.startswith(prefix) and not r.endswith(".tier")),
                          key=lambda r: u32(gc, rows[r] + o["order"]))
        gc.write(pg + o["pg_sel"], struct.pack("<H", siblings.index(row_id)))
        gc.write(pg + 0x58, struct.pack("<Q", 0))
        return x0(gc.call(self.fn("own_row_select"), 0, timeout=5.0))

    def plugin_table(self, gc):
        """Port's own per-plugin startup record and the heap it charges."""
        heap = u32(gc, self.fn("heap_reserved"))
        n = x0(gc.call(self.fn("fx_z63_plugin_result_count"), self.state, timeout=10.0))
        buf = gc.MSG + 0x100  # the writable alias is one page: keep scratch inside it
        items = []
        for i in range(min(n, 64)):
            gc.write(buf, b"\0" * self.offs["sizeof_pr"])
            gc.call(self.fn("fx_z63_plugin_result_get"), self.state, i, buf, timeout=10.0)
            name = gc.read(buf, 32).split(b"\0", 1)[0].decode("ascii", "replace")
            stage, result, phase, elapsed = struct.unpack("<4I", gc.read(buf + 32, 16))
            kind, requested = struct.unpack("<2I", gc.read(buf + 48, 8))
            items.append({"name": name, "stage": stage, "rc": result, "phase": phase,
                          "elapsed_ms": elapsed, "fail_kind": kind, "requested": requested})
        return heap, items

    def per_plugin_heap(self, gc):
        """Bytes each started plugin holds: layout.bytes + 4096 +
        sizeof(FxZ63ModuleWorker), the terms fx_z63_worker_start charges."""
        o = self.offs
        count = min(u32(gc, self.state + o["worker_count"]), 64)
        workers = u64(gc, self.state + o["workers"])
        used, layout = [], gc.MSG + 0x60
        for i in range(count):
            w = u64(gc, workers + 8 * i)
            if not w:
                continue
            entry = w + o["w_entry"]
            nbytes, image = u32(gc, entry + o["dm_bytes"]), u32(gc, entry + o["dm_image"])
            native, user = struct.unpack("<2I", gc.read(entry + o["dm_stacks"], 8))
            if not u32(gc, entry + o["dm_explicit"]):  # worker_stacks() default
                native, user = 32768, 8192
            gc.write(layout, b"\0" * o["sizeof_layout"])
            rc = x0(gc.call(self.fn("fx_z63_session_layout_stacks"), nbytes, image,
                            (user << 32) | native, layout, timeout=5.0))
            used.append(0 if rc else u32(gc, layout) + 4096 + o["sizeof_worker"])
        return used


def replay(qmp, gdb_port, mode, settle, timeout, fs, syms, offs, port_elf, package):
    """Runs with the guest stopped, right before the cold-boot tool quits."""
    missing = [s for s in REQUIRED if s not in syms]
    if missing:
        raise SystemExit("port.elf lacks symbols: %s" % ", ".join(missing))
    out = {"package": str(package), "port_elf": str(port_elf),
           "mode": "default(menu-open, ar_src=3)" if mode == "default" else "inject(ar_src=1)"}
    checks = out["checks"] = {}
    port = with_guest(gdb_port, lambda gc: Port(gc, syms, offs))
    out["port_base"], out["port_state"] = hex(port.base), hex(port.state)

    def app_ready_src(gc):
        return x0(gc.call(port.fn("fx_z63_port_app_ready_src"), timeout=5.0))

    # ---- C1: on the camera nothing is ready until the SET-UP menu opens.
    c1 = checks["c1_boot_timing"] = {"ar_src_before_menu": with_guest(gdb_port, app_ready_src)}
    t0 = time.time()
    if mode == "default":
        c1["menu_open_rc"] = hex(with_guest(gdb_port, lambda gc: x0(gc.call(
            port.fn("fx_z63_menu_page"), 2, SETUP_PAGE, timeout=8.0))))
    ready_s, ar_src = None, 0
    while time.time() - t0 < 25:
        ar_src = with_guest(gdb_port, app_ready_src)
        if ar_src:
            ready_s = round(time.time() - t0, 2)
            break
        time.sleep(0.5)
    c1["ar_src_after"], c1["ready_after_menu_s"] = ar_src, ready_s
    c1["pass"] = c1["ar_src_before_menu"] == 0 and ar_src == 3 and ready_s is not None
    time.sleep(settle)  # the settings worker writes BOOTREC/LOADTIME/DIAG

    # ---- C6 heap + C5 plugin table, from Port's own per-plugin record.
    def table(gc):
        heap, plugins = port.plugin_table(gc)
        return heap, plugins, port.per_plugin_heap(gc)
    heap, plugins, used = with_guest(gdb_port, table)
    started = [p["name"] for p in plugins if p["stage"] == 3 and p["rc"] == 0]
    failed = [p for p in plugins if p["name"] not in started]
    per_plugin = dict(zip(sorted(p["name"] for p in plugins if p["stage"] == 3), sorted(used)))
    checks["c6_heap"] = {
        "heap_reserved": heap, "budget": HEAP_BUDGET, "headroom": HEAP_BUDGET - heap,
        "per_plugin_bytes": per_plugin, "peak_plugin_bytes": max(used, default=0),
        "sum_per_plugin": sum(used),
        "budget_refused": [{"name": p["name"], "requested": p["requested"]} for p in plugins
                           if p["fail_kind"] == 5],
        "pass": bool(started) and heap <= HEAP_BUDGET and not failed,
    }
    checks["c5_missing_plugin"] = {"plugins": len(plugins), "started": started, "not_started": failed,
                                   "pass": bool(plugins) and not failed}
    out["rows"] = sorted(with_guest(gdb_port, port.rows))

    # ---- C7 effect: click two rows; the word the camera-side code reads
    # must change, not just the menu cursor.
    # The camera's own order: the user turns the master switch on first
    # (z63_menu2_select answers 0 while it is off), then picks a tier.
    master_rc = with_guest(gdb_port, lambda gc: x0(gc.call(
        port.fn("fx_z63_fenestra_gate_set_master"), port.state, 1, timeout=8.0)))
    c7 = checks["c7_effect"] = {"master_on_rc": master_rc, "clicks": []}
    time.sleep(2.0)  # the settings worker saves GATE.CFG and rows re-sync
    def click_and_read(row_id, page_id, kind, expect):
        rc = with_guest(gdb_port, lambda gc: port.click(gc, page_id, row_id))
        if rc is None:
            return {"row": row_id, "clicked": False, "pass": False}
        time.sleep(4.0)  # the hook update is applied by the plugin worker
        got = with_guest(gdb_port, lambda gc: port.hook(gc, kind))
        return {"row": row_id, "clicked": True, "select_rc": rc, "hook": got, "expect": expect,
                "pass": rc == 1 and all(got[k] == v for k, v in expect.items())}
    c7["clicks"] = [click_and_read("h265.t60", H265_PAGE, "h265", {"active": 1, "tier": 1, "num": 60}),
                    click_and_read("nraw.fine", NRAW_PAGE, "nraw", {"hook_valid": 1, "tier": 1, "map_orig2": 1})]
    c7["pass"] = all(c["pass"] for c in c7["clicks"])

    # ---- C3 shutdown: the F1 fix journals every patched page and puts the
    # original mapping back; a pre-fix Port has no journal at all.
    def do_shutdown(gc):
        r = {"entry_before_target": hex(branch_target(u32(gc, qc.STOCK_DISPATCH), qc.STOCK_DISPATCH)),
             "phase_before": u32(gc, port.fn("fx_card_port_phase"))}
        msg = gc.MSG
        gc.write(msg, b"\0" * 0x40)
        gc.write(msg + 32, struct.pack("<I", FX_BOOT_SHUTDOWN))
        r["shutdown"] = gc.call(qc.STOCK_DISPATCH, msg, 1, timeout=30.0)
        r["entry_after_target"] = hex(branch_target(u32(gc, qc.STOCK_DISPATCH), qc.STOCK_DISPATCH))
        r["phase_after"] = u32(gc, port.fn("fx_card_port_phase"))
        r["ctrl_after_zero"] = all(w == 0 for w in gc.read(qc.CTRL, 48))
        if "k_page_undo" in syms and "k_page_undo_count" in syms:
            n = min(u32(gc, port.fn("k_page_undo_count")), 384)
            entries = gc.read(port.fn("k_page_undo"), n * 24) if n else b""
            r["undo_pages"] = n
            r["undo_restored"] = sum(1 for i in range(n) if entries[i * 24 + 20])
            # The page table is the proof: each journaled page must translate
            # back to its recorded original physical page, unpatched.
            if "fx_card_boot_translation" in syms and n:
                mapped = 0
                for i in range(n):
                    va, orig_pa = struct.unpack("<QQ", entries[i * 24:i * 24 + 16])
                    t = x0(gc.call(port.fn("fx_card_boot_translation"), va, 0, timeout=5.0))
                    mapped += (t & 1) == 0 and (t & PHYS_MASK) == orig_pa
                r["undo_remapped"] = mapped
        return r
    try:
        sd = with_guest(gdb_port, do_shutdown)
    except Exception as e:
        sd = {"error": "%s: %s" % (type(e).__name__, e)}
    checks["c3_shutdown_warm"] = sd
    out["fs"] = fs
    return out


def fs_check(package, fs):
    """C4: the camera's card is exFAT and the stock file open refuses long
    or double-extension names for a new file, so a package must not carry
    such names (manifests are host-side and never opened by the camera)."""
    bad = []
    for p in (package / "FENESTRA").rglob("*"):
        n = p.name
        if p.is_file() and not n.lower().endswith(MANIFEST_SUFFIX):
            stem, _, ext = n.partition(".")
            if len(stem) > 8 or len(ext) > 3 or "." in ext:
                bad.append(p.relative_to(package).as_posix())
    return {"fs": fs, "non_83_names": bad, "pass": fs == "exfat" and not bad}


def manifest_check(package):
    """C5: every manifest must point at a file that is on the card with the
    recorded hash; the camera incident was a manifest naming a long file
    (prores_ctrl.wlm, wav_shutter.wlm) while the card held the 8.3 name."""
    fen = package / "FENESTRA"
    broken = []
    for m in sorted(fen.glob("*" + MANIFEST_SUFFIX)):
        try:
            j = json.loads(m.read_text(encoding="utf-8-sig"))
        except (OSError, ValueError):
            broken.append({"manifest": m.name, "why": "unreadable"})
            continue
        target = fen / j.get("file", "")
        if not target.is_file():
            broken.append({"manifest": m.name, "file": j.get("file"), "why": "missing"})
        elif hashlib.sha256(target.read_bytes()).hexdigest() != str(j.get("sha256", "")).lower():
            broken.append({"manifest": m.name, "file": j["file"], "why": "sha256 mismatch"})
    return {"broken": broken, "pass": not broken}


def num(text, key):
    m = re.search(r"\b%s=(\d+)" % key, text or "")
    return int(m.group(1)) if m else None


def boot_timeouts(bootrec):
    # Some records report timed_out=0 even when a worker returned FX_TIMEOUT.
    rows = [line for line in (bootrec or "").splitlines()
            if re.match(r"\S+\.wlm\s", line, re.I) and num(line, "rc") == 7]
    total = num(bootrec, "timed_out")
    passed = total == 0 if total is not None else None
    return {"timeout_rows": rows, "pass": False if rows else passed}


def diag_fields(text):
    """The camera-side fields DIAG.TXT reports for the clicked features."""
    out = {}
    for line in (text or "").splitlines():
        if line.startswith(("nraw_diag", "h265_diag", "raw_pc")):
            for kv in line.split()[1:]:
                k, _, v = kv.partition("=")
                out[k] = v
        m = re.match(r"heap_reserved=(\d+)/(\d+)", line)
        if m:
            out["heap_reserved"], out["heap_budget"] = m.group(1), m.group(2)
    return out


def run_boot(flow, package, work, a, gdb_port, state, eg, store, card):
    """One cold boot; the replay hook runs when the tool is about to quit."""
    run_dir = work / "run"
    if run_dir.exists():
        shutil.rmtree(run_dir)
    run_dir.mkdir(parents=True)
    for name in ("snor.bin", "nand.img"):
        shutil.copyfile(qc.FIXTURES / name, run_dir / name)
    orig_popen = flow.subprocess.Popen

    def popen(cmd, *args, **kwargs):
        if isinstance(cmd, list) and any(str(x).startswith("nikon-z63") for x in cmd):
            cmd = list(cmd) + ["-gdb", "tcp:127.0.0.1:%d" % gdb_port]
        return orig_popen(cmd, *args, **kwargs)
    flow.subprocess.Popen = popen
    orig_cmd = flow.Qmp.cmd

    def cmd(self, execute, **args):
        if execute == "quit" and state["replay"] is None and not (run_dir / "watchdog.json").exists():
            try:
                if a.mode == "inject":
                    # qemu-coldboot.py's own path: APP_READY dispatched from
                    # the idle context, before any menu was opened (ar_src=1).
                    state["inject"] = qc.do_inject(self, gdb_port, settle=a.settle)
                state["replay"] = replay(self, gdb_port, a.mode, a.settle, a.timeout, a.fs,
                                         state["syms"], state["offs"], state["port_elf"], package)
            except Exception as e:
                state["replay"] = {"error": "%s: %s" % (type(e).__name__, e)}
                if "inject" not in state:
                    state["inject"] = None
        return orig_cmd(self, execute, **args)
    flow.Qmp.cmd = cmd
    state.setdefault("inject", None)
    throttle = tuple(int(x) for x in a.card_throttle.split(",")) if a.card_throttle else None
    saved, sys.stdout = sys.stdout, None
    try:
        flow.cmd_run(argparse.Namespace(
            qemu=str(qc.QEMU), bios=str(eg), store=str(store), card=str(card),
            sd_image=None, sd_card=False, fixtures=str(qc.FIXTURES), nand=None,
            run_dir=str(run_dir), port=qc.free_port(), timeout=a.timeout, settle=0,
            mttcg=a.mttcg, watchdog=a.watchdog, io_profile=a.io_profile, icount=a.icount, card_throttle=throttle, minimal=False, no_store_prop=False,
            style="default", keys="", key_delay=4.0, machine_extra=""))
    finally:
        sys.stdout = saved
    result = json.loads((run_dir / "result.json").read_text())
    result["inject"] = state.get("inject")
    return result


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pkg", required=True)
    ap.add_argument("--work", required=True)
    ap.add_argument("--expect-workers", type=int)
    ap.add_argument("--loader", type=Path)
    ap.add_argument("--offs", help="JSON written by tools/port_offs.py")
    ap.add_argument("--fs", choices=["exfat", "fat32"], default="exfat")
    ap.add_argument("--mode", choices=["default", "inject"], default="default",
                    help="inject = qemu-coldboot --inject-app-ready (ar_src=1); not the camera's path")
    ap.add_argument("--icount", type=int)
    ap.add_argument("--card-throttle", default=None,
                    help="iops-read,iops-write,bps-read,bps-write served to the virtual card")
    ap.add_argument("--settle", type=float, default=6.0)
    ap.add_argument("--timeout", type=float, default=120)
    qc.add_io_options(ap)
    a = ap.parse_args()
    qc.parse_io(ap, a)
    if not a.mttcg and a.icount is None:
        a.icount = 0
    package, work = Path(a.pkg).resolve(), Path(a.work).resolve()
    work.mkdir(parents=True, exist_ok=True)
    if a.reset_cycles:
        if not a.expect_workers or a.expect_workers < 1 or a.io_profile or a.card_throttle or a.mode == "inject":
            ap.error("--reset-cycles needs --expect-workers without injection or I/O profile")
        from port_v3 import PortProbe
        probe = PortProbe(package, a.expect_workers)
        probe.reset_cycles = a.reset_cycles
        run = qc.run(qc.load_flow(), package, work, a.settle, a.timeout, fs=a.fs,
                     machine_extra="reset-domains=on", probe=probe, loader=a.loader,
                     mttcg=a.mttcg, watchdog=a.watchdog, populated=a.populated, icount=a.icount, expect_workers=a.expect_workers)
        status = run["port_v3"]
        passed = bool(not run["watchdog_fired"] and status.get("pass") and run["workers_match"] and not run["exceptions"]
                      and not run.get("card_error") and run["phase"] == 4 and run["result"] == 0
                      and len(status.get("system_resets", [])) == a.reset_cycles)
        check = dict(status, warm_supported=passed)
        check["pass"] = passed
        rep = {"checks": {"c3_shutdown_warm": check}, "verdict": "PASS" if passed else "FAIL"}
        (work / "replay.json").write_text(json.dumps(rep, indent=1))
        print(json.dumps(rep, indent=1))
        sys.exit(0 if passed else 1)
    if not a.offs:
        ap.error("--offs required for legacy incident replay")
    port_elf = find_port_elf(package, work)
    if not port_elf:
        sys.exit("port.elf not found: set FENESTRA_PORT_ELF")
    state = {"replay": None, "offs": json.loads(Path(a.offs).read_text()),
             "syms": read_symbols(port_elf, work / "syms.json"), "port_elf": port_elf}

    flow = qc.load_flow()
    eg, store = qc.ensure_installed(work, a.loader)
    card = work / "card.raw"
    if a.fs == "exfat":
        flow.build_mbr_exfat(qc.package_tree(package), card, **({"populated": True} if a.populated else {}))
    else:
        qc.build_mbr_fat32(flow, qc.package_tree(package), card)
    result = run_boot(flow, package, work, a, qc.free_port(), state, eg, store, card)
    try:
        files = qc.card_files(card, flow=flow)
    except Exception as e:
        files, result["card_error"] = {}, "%s: %s" % (type(e).__name__, e)
    rep = state["replay"] or {"error": "replay never ran"}
    if "error" in rep:
        rep.setdefault("checks", {})["c0_replay_ran"] = {"pass": False, "error": rep["error"]}
    rep["cold"] = {"phase": result.get("phase"), "result": result.get("result"),
                   "ready_s": result.get("ready_seconds")}
    rep["card_txt"] = {n: files[n].decode("ascii", "replace") for n in files if n.endswith(".TXT")}
    checks = rep.setdefault("checks", {})
    checks["c4_fs"] = fs_check(package, a.fs)
    c5 = checks.setdefault("c5_missing_plugin", {"pass": True})
    c5["manifest"] = manifest_check(package)
    c5["pass"] = c5.get("pass", False) and c5["manifest"]["pass"]
    bootrec = rep["card_txt"].get("FENESTRA/BOOTREC.TXT")
    checks["c2_card_speed"] = {
        # The camera incident was a 10 s plugin timeout (BOOTREC timed_out);
        # other failures are C5/C6's business, not the card's.
        **boot_timeouts(bootrec),
        "bootrec": {k: num(bootrec, k) for k in ("entered", "failed", "timed_out", "ar_src")},
        "supported": False,
        "why": ("QEMU serves each .wlm as 1-2 merged NVMe I/O; the camera pays "
                "~215 ms per file open inside its own file system (LOADTIME workers), "
                "which no block-layer throttle reproduces."),
        "real_camera_fields": ["LOADTIME.TXT catalog/workers/attach_total",
                               "BOOTREC.TXT timed_out, per-plugin rc/stage"],
    }
    if a.io_profile:
        checks["c2_io_budget"] = qc.io_report(
            (work / "run" / "qemu.err.log").read_text(errors="replace"),
            rep["card_txt"].get("FENESTRA/LOADTIME.TXT"), a.io_budget)
    c7 = checks.get("c7_effect")
    if c7:
        d = diag_fields(rep["card_txt"].get("FENESTRA/DIAG.TXT"))
        c7["diag"] = {k: d[k] for k in ("active", "num", "den", "tier", "hook_valid") if k in d}
        # DIAG.TXT is rewritten by a camera-side periodic task the model does
        # not run, so on QEMU the file still shows the values from before the
        # click; on the camera these are the fields to read.
        c7["diag_note"] = ("QEMU: DIAG.TXT on the card lags the click; the verdict is the "
                           "hook word. Camera: read DIAG.TXT h265_diag/nraw_diag >= 2 s after "
                           "clicking.")
    sd = checks.get("c3_shutdown_warm") or {}
    sd["warm_supported"] = None  # legacy replay checks undo only
    sd["has_page_undo"] = "k_page_undo" in state["syms"]
    sd["pass"] = (sd.get("shutdown", {}).get("ok") is True and sd.get("phase_after") == 0
                  and sd.get("ctrl_after_zero") is True and sd["has_page_undo"]
                  and sd.get("undo_pages", 0) > 0 and sd.get("undo_restored") == sd.get("undo_pages")
                  and sd.get("undo_remapped") == sd.get("undo_pages"))
    serial = work / "run" / "serial.log"
    rep["serial_faults"] = qc.parse_serial_faults(
        serial.read_text(errors="replace") if serial.exists() else "")
    checks["c0_no_exception"] = {"pass": rep["serial_faults"]["count"] == 0}
    rep["verdict"] = "PASS" if all(c.get("pass") for c in checks.values()) else "FAIL"
    (work / "replay.json").write_text(json.dumps(rep, indent=1))
    print(json.dumps({k: v for k, v in rep.items() if k not in ("card_txt", "rows")}, indent=1))
    sys.exit(0 if rep["verdict"] == "PASS" else 1)


if __name__ == "__main__":
    main()
