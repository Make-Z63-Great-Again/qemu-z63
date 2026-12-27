"""Observe the asynchronous Z63 Port in a running offline QEMU guest."""
import hashlib
import json
import re
import struct
import time


CTRL = 0x401ff000
APP_READY = 1 << 13
MENU_MAGIC = 0x465a364d
WORKER_MAGIC = 0x46504d57
ACTIVE, QUIESCED = 2, 4


def metadata(image, magic, version, words):
    tag = struct.pack("<II", magic, version)
    at = image.find(tag)
    if at < 0 or at % 4 or at + 4 * words > len(image) or image.count(tag) != 1:
        raise ValueError("missing or ambiguous Port metadata %#x" % magic)
    return struct.unpack_from("<%dI" % words, image, at)


def layout(image, boot):
    if not image.startswith(struct.pack("<4sII", b"FNP1", 3, 144)):
        raise ValueError("expected an FNP1 v3 Port")
    menu = metadata(image, MENU_MAGIC, 4, 14)
    startup = metadata(image, 0x46585336, 3, 10)
    runtime = startup[2]
    size, magic, phase, activation, error, modules, workers = menu[2:9]
    # port_state.h also has unexported fields. Only use their relative offsets
    # with the C2.01 layouts sharing this exact prefix.
    if (size not in (21160, 21216, 21232, 21424) or menu[3:9] != (64, 96, 92, 100, 21096, 20992)
            or startup[2:9] != (21152, 208, 212, 216, 200, 204, 220)):
        raise ValueError("unsupported FxPortState layout")
    # Validate the Startup, StartupFiles and PTP entries of fx_core_sub_offsets.
    if not boot.startswith(b"FNB3") or boot.count(struct.pack("<III", 72496, 72744, 72800)) != 1:
        raise ValueError("unsupported Core runtime layout")
    return dict(size=size, magic=magic, phase=phase, activation=activation, error=error,
                modules=modules, workers=workers, runtime=runtime, menu_attached=magic + 8,
                boot_settled=runtime - 24, task_start_error=runtime - 20, epochs=72496 + startup[6])


def pointer(words):
    return words[0] | (words[1] << 32)


def ram(qmp, addr, n):
    # CPU0's current address space need not map the loader task's DDR.
    if addr % 4 or not 0xa00000000 <= addr <= 0xa40000000 - 4 * n:
        raise ValueError("invalid DDR address %#x" % addr)
    words = qmp.mem(addr, n, physical=True)
    if len(words) != n:
        raise RuntimeError("short DDR read at %#x" % addr)
    return words


def workers(qmp, table, count, guards=None):
    if not 0 <= count <= 64:
        raise ValueError("invalid module count %d" % count)
    ptrs = ram(qmp, table, 2 * count) if count else []
    rows = []
    seen = set()
    for i in range(count):
        addr = pointer(ptrs[2*i:])
        if not addr:
            rows.append(None)
            continue
        magic, phase, error = ram(qmp, addr, 3)
        if magic != WORKER_MAGIC or addr in seen:
            raise ValueError("bad worker or repeated slot %d" % i)
        seen.add(addr)
        rows.append([phase, error])
        if guards is not None and phase == ACTIVE:
            # FXLO v1 session pointer at +64, then FxPortSessionBuffers.
            data = ram(qmp, addr + 64 + 8 + 16, 4)
            stack, size = pointer(data), data[3]
            if (stack % 4096 or size % 4096 or not 4096 <= size <= 2 << 20
                    or stack + size > 0xa40000000):
                raise ValueError("invalid native stack in slot %d" % i)
            # Read only. Keep the last guard line and first stack line private.
            guards[i] = (addr, stack, size, ram(qmp, stack - 64, 32))
    return rows


def check_guards(before, after):
    if not before or before.keys() != after.keys():
        raise RuntimeError("missing or changed native stack set")
    for i, (addr, stack, size, words) in before.items():
        if after[i][:3] != (addr, stack, size):
            raise RuntimeError("native stack moved in slot %d" % i)
        if after[i][3][:16] != words[:16]:
            raise RuntimeError("native stack guard changed in slot %d" % i)
        if after[i][3][16:] != words[16:]:
            raise RuntimeError("native stack bottom changed in slot %d" % i)


class PortProbe:
    gdb_port = None
    audit_stacks = False

    def __init__(self, package, expected, cycles=0, elf=None, early=False):
        ports = list((package / "FENESTRA" / "PORTS").glob("P_*.BIN"))
        if len(ports) != 1:
            raise ValueError("Port v3 needs a single Port binary")
        image = ports[0].read_bytes()
        boot = (package / "FENESTRA" / "BOOT.BIN").read_bytes()
        self.offsets = layout(image, boot)
        self.image = image
        self.expected = expected
        self.cycles, self.early = cycles, early
        if cycles:
            from replay_incidents import read_symbols, elf_image_bytes, qc
            if not elf or self.offsets["size"] != 21216:
                raise ValueError("warm replay requires a matching Port ELF and retained-RTOS layout")
            build = json.loads(elf.with_name("build.json").read_text(encoding="utf-8-sig"))
            if (build["target"] != "z63-c201" or build["port_sha256"] != hashlib.sha256(image).hexdigest()
                    or build["boot_sha256"] != hashlib.sha256(boot).hexdigest()):
                raise ValueError("Port build does not match package")
            self.elf = elf_image_bytes(elf)
            self.syms = read_symbols(elf)
            for name in ("fx_port_services", "fx_port_task_start", "fx_port_allocate",
                         "s_resume_armed", "s_loader_exited"):
                if name not in self.syms:
                    raise ValueError("missing Port symbol: " + name)
            if len(image) < 144 + 65536 or self.elf[144:144+65536] != image[144:144+65536]:
                raise ValueError("Port ELF does not match package")
            self.gdb_port = qc.free_port()

    @staticmethod
    def control(qmp, words):
        # The current MMU context can briefly hide the control page. Retry
        # incomplete reads only, never substitute a previous generation.
        for _ in range(10):
            ctrl = qmp.mem(CTRL, words)
            if len(ctrl) == words:
                return ctrl
            time.sleep(0.02)
        raise RuntimeError("control page unavailable")

    def sample(self, qmp, interrupted=False):
        ctrl = self.control(qmp, 18)
        if ctrl[7] != 3 or not ctrl[1] & APP_READY or ctrl[16]:
            raise RuntimeError("no retained APP_READY control page")
        # z63_page_undo.c also arms wake after ev8 interrupts attach. The
        # outer stage/result stay latched even after all workers restart.
        deferred = self.early and interrupted and ctrl[5:7] == [9, 13]
        attaching = self.early and ctrl[0] == 3 and ctrl[5:7] == [7, 0]
        if not (attaching or ctrl[0] in (3, 4) and (ctrl[5:7] == [8, 0] or deferred)):
            raise RuntimeError("unexpected loader phase/stage/result: %s" % ctrl[:7])
        state = pointer(ctrl[2:])
        o = self.offsets
        head = ram(qmp, state + o["magic"], 10)
        tail = ram(qmp, state + o["modules"], 10)
        if head[0] != MENU_MAGIC:
            raise RuntimeError("live Port state magic mismatch")
        fields = {k: head[(o[k] - o["magic"]) // 4]
                  for k in ("phase", "activation", "error", "menu_attached")}
        fields.update({k: tail[(o[k] - o["modules"]) // 4]
                       for k in ("modules", "boot_settled", "task_start_error")})
        fields.update(state=state, power=hex(ctrl[17]), app_ready=True, gate=ctrl[1],
                      loader_phase=ctrl[0], attach_interrupted=deferred)
        runtime = pointer(ram(qmp, state + o["runtime"], 2))
        epoch, done, phase, desired, error, abnormal = ram(qmp, runtime + o["epochs"], 6)
        fields.update(epoch=epoch, done=done, startup_phase=phase, startup_desired=desired,
                      startup_error=error, startup_abnormal=abnormal)
        if self.cycles:
            base = pointer(ram(qmp, runtime, 2)) - self.syms["fx_port_services"]
            fields.update(base=base, warm_count=ram(qmp, state + o["runtime"] + 20, 1)[0],
                          armed=ram(qmp, base + self.syms["s_resume_armed"], 1)[0],
                          exited=ram(qmp, base + self.syms["s_loader_exited"], 1)[0])
        return fields

    def dispatch(self, qmp, before, event):
        from replay_incidents import qc
        # C2.01 FX_BOOT_DELAY from the target's card_boot_profile.h.
        gc = qc.GuestCall(self.gdb_port, task_delay=0x4018ddc8)
        base = before["base"]

        def call(fn, *args):
            result = gc.call(fn, *args)
            if not result["ok"]:
                raise RuntimeError("guest call did not return: %r" % result)
            return int(result["x0"], 16)

        try:
            live = self.sample(qmp, interrupted=before["attach_interrupted"])
            if any(before[k] != live[k] for k in ("state", "base", "warm_count", "armed", "exited")):
                raise RuntimeError("Port changed before dispatch")
            if before["phase"] == 1:
                if live["phase"] != 1 or live["modules"] >= self.expected:
                    raise RuntimeError("missed the loading window at dispatch")
                before.update(live)
            for name in ("fx_port_allocate", "fx_port_task_start"):
                off = self.syms[name]
                if gc.read(base + off, 12) != self.elf[off:off+12]:
                    raise RuntimeError("live code mismatch: " + name)
            gc.write(gc.MSG, struct.pack("<32xI28x", event))
            if event == 8:
                # The cleanup waits for the loader. Running it on that same
                # task deadlocks, so give it a separate guest task and stack.
                stack = (call(base + self.syms["fx_port_allocate"], 32784) + 15) & ~15
                if not 0xa00000000 <= stack <= 0xa40000000 - 32768:
                    raise RuntimeError("guest task allocation failed")
                gc.write(gc.MSG + 128, bytes(64))
                rc = call(base + self.syms["fx_port_task_start"], gc.MSG + 128,
                          qc.STOCK_DISPATCH, gc.MSG, stack, 32768)
                if rc:
                    raise RuntimeError("cannot start shutdown task: %#x" % rc)
            else:
                rc = call(qc.STOCK_DISPATCH, gc.MSG, 1)
            return {"event": event, "thread": gc.thread, "return": rc}
        finally:
            try:
                gc.restore()
            finally:
                gc.close()

    def wait(self, qmp, timeout, cycle, target):
        deadline = time.monotonic() + timeout
        while True:
            sample = self.sample(qmp, interrupted=target == "off" or cycle > 0)
            if sample["phase"] == 3 or sample["task_start_error"]:
                raise RuntimeError("Port loader failure: %r" % sample)
            if target == "loading":
                if sample["phase"] == 1 and sample["modules"] < self.expected:
                    return sample
                if sample["boot_settled"]:
                    raise RuntimeError("missed the loading window")
            elif target == "off":
                if sample["armed"] and sample["exited"] and not sample["menu_attached"]:
                    break
            elif (sample["boot_settled"] and sample.get("warm_count", 0) == cycle
                  and not sample.get("armed") and not sample.get("exited")):
                break
            if time.monotonic() >= deadline:
                raise RuntimeError("timeout waiting for %s: %r" % (target, sample))
            time.sleep(0.005 if target == "loading" else 0.1)
        table = pointer(ram(qmp, sample["state"] + self.offsets["workers"], 2))
        guards = {} if self.audit_stacks else None
        sample["workers"] = workers(qmp, table, sample["modules"], guards)
        if self.audit_stacks:
            self.guards = guards
        return sample

    reset_cycles = 0

    def system_cycles(self, qmp, timeout, settle, expected, rows):
        for epoch in range(1, self.reset_cycles + 1):
            row = {"epoch": epoch, "pass": False}
            rows.append(row)
            qmp.cmd("qom-set", path="/machine", property="mcu-keys", value="power=off")
            deadline = time.monotonic() + min(5, timeout)
            while time.monotonic() < deadline:
                if not qmp.cmd("query-status")["running"]:
                    break
                time.sleep(0.1)
            row["off_status"] = qmp.cmd("query-status")["status"]
            qmp.cmd("stop")
            qmp.cmd("qom-set", path="/machine", property="mcu-keys", value="power=on")
            qmp.cmd("system_reset")
            qmp.cmd("cont")
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                ctrl = qmp.mem(CTRL, 7)
                if len(ctrl) == 7:
                    row["phase"] = ctrl[0]
                    if ctrl[0] in (0, 1, 3):
                        row["fresh"] = True
                    if ctrl[0] == 2 or (ctrl[0] == 4 and row.get("fresh")):
                        break
                time.sleep(0.1)
            if row.get("phase") != 4 or not row.get("fresh"):
                row["registers"] = [qmp.hmp("info registers -a")]
                raise RuntimeError("reset did not reach a fresh phase 4")
            time.sleep(settle)
            sample = row["resumed"] = self.wait(qmp, timeout, 0, "ready")
            check_ready(sample, expected)
            if row["off_status"] != "shutdown":
                raise RuntimeError("system reset recovered without confirmed guest shutdown")
            row["pass"] = True

    def __call__(self, qmp, timeout, settle):
        report = {"pass": False, "cycles": [], "injected": bool(self.cycles)}
        try:
            if self.audit_stacks:
                if (self.cycles or self.reset_cycles or settle <= 0 or
                        metadata(self.image, 0x46584c4f, 1, 3)[2] != 64):
                    raise ValueError("stack audit needs a supported cold boot with positive settle")
            current = report["cold"] = self.wait(qmp, timeout, 0, "loading" if self.early else "ready")
            if self.audit_stacks:
                before = self.guards
            if not self.early:
                report["worker_count"] = current["workers"].count([ACTIVE, 0])
                if self.cycles:
                    check_ready(current, self.expected)
            expected = self.expected if self.early or not self.cycles else current["modules"]
            for i in range(1, self.cycles + 1):
                row = {}
                report["cycles"].append(row)
                row["shutdown"] = self.dispatch(qmp, current, 8)
                off = row["off"] = self.wait(qmp, timeout, i - 1, "off")
                check_off(current, off)
                row["wake"] = self.dispatch(qmp, off, 16)
                current = row["resumed"] = self.wait(qmp, timeout, i, "ready")
                report["worker_count"] = current["workers"].count([ACTIVE, 0])
                if (current["state"] != off["state"] or current["epoch"] <= off["epoch"]
                        or current["base"] != off["base"] or current["warm_count"] != i):
                    raise RuntimeError("retained Port state or generation mismatch")
                check_ready(current, expected)
            # Recheck after deferred INIT and menu work, not just at activation.
            if settle:
                time.sleep(settle)
                current = report["final"] = self.wait(qmp, timeout, self.cycles, "ready")
            if self.audit_stacks:
                check_guards(before, self.guards)
                report["native_stacks_checked"] = len(before)
            report["worker_count"] = current["workers"].count([ACTIVE, 0])
            report.update({k: current[k] for k in ("app_ready", "startup_phase", "startup_desired", "startup_abnormal")})
            if (self.offsets["size"] == 21424 and expected and not self.cycles
                    and not self.reset_cycles and expected < current["modules"]):
                report["gated"] = True
                if any(w not in (None, [ACTIVE, 0]) for w in current["workers"]):
                    raise RuntimeError("invalid gated worker")
                check_ready(dict(current, modules=expected), expected)
            else:
                check_ready(current, expected)
            if self.reset_cycles:
                report["system_resets"] = []
                self.system_cycles(qmp, timeout, settle, current["modules"], report["system_resets"])
            report["pass"] = True
        except Exception as exc:
            report["error"] = str(exc)
        return report


def check_gated(text, sample, expected):
    """Match every slot, including disabled trailing rows beyond the high-water mark."""
    lines = (text or "").splitlines()
    rows = [line for line in lines if line.startswith("#")]
    live = sample["workers"]
    if (len(lines) < 2 or " cold cycle=0 " not in lines[0] or not 0 < len(rows) <= 64
            or not lines[1].startswith(f"count={len(rows)} ") or len(live) > len(rows)
            or live.count([ACTIVE, 0]) != expected):
        return ["inconsistent gated worker report"]
    errors = []
    for i, row in enumerate(rows):
        worker = live[i] if i < len(live) else None
        status = (r"load=0/ok worker=2 rc=0/ok rows=\d+ menu=0/ok" if worker else
                  r"load=12/empty worker=0 rows=0 menu=0/ok")
        if worker not in (None, [ACTIVE, 0]) or not re.fullmatch(rf"#{i+1} \S+ {status}", row):
            errors.append(row)
    return errors


def check_bootrec(text, cycle, count):
    """Return failed rows of a v3 report, including menu-only failures."""
    lines = text.splitlines()
    kind = "warm" if cycle else "cold"
    if not lines or not re.search(r"\b%s cycle=%d\b" % (kind, cycle), lines[0]):
        return ["wrong or missing boot generation"]
    rows = [line for line in lines if line.startswith("#")]
    if (len(rows) != count or len(lines) < 2 or not lines[1].startswith("count=%d " % count)):
        return ["incomplete worker report"]
    return [line for i, line in enumerate(rows, 1)
            if not re.fullmatch(r"#%d \S+ load=0/ok worker=2 rc=0/ok rows=\d+ menu=0/ok" % i, line)]


def check_off(before, off):
    if (off["armed"] != 1 or off["exited"] != 1 or off["menu_attached"]
            or off["warm_count"] != before["warm_count"] or off["state"] != before["state"]
            or off["base"] != before["base"] or off["startup_phase"] != 5 or off["startup_error"]
            or off["epoch"] <= before["epoch"] or off["epoch"] & 3 != 1
            or off["done"] != (off["epoch"] & ~3)
            or off["modules"] < before["modules"] or any(w != [QUIESCED, 0] for w in off["workers"])):
        raise RuntimeError("Port did not quiesce")


def check_ready(sample, expected):
    active = sample["workers"].count([ACTIVE, 0])
    required = 0x22 if sample.get("attach_interrupted") else 0x2a
    if (sample["loader_phase"] != 4 or sample["gate"] & 0x1fe != required
            or sample["epoch"] & 3 or sample["startup_phase"] != 4 or sample["startup_error"]
            or sample["boot_settled"] != 1 or sample["menu_attached"] != 1 or sample["error"]
            or sample["phase"] != 2 or sample["activation"] != 1 or active != sample["modules"]
            or (active != expected if expected is not None else not active)):
        raise RuntimeError("Port, menu or worker state mismatch (%d active)" % active)
