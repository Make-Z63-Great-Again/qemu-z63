#!/usr/bin/env python3
"""Compile the FxZ63PortState field offsets of one Port source tree.

The Port ELF carries no DWARF, so replay_incidents.py needs the struct
layout of the exact source revision a package's Port was built from. This
compiles one tiny translation unit against that tree with clang
(--target=aarch64-none-elf) and prints the offsets as JSON. The layout is
pinned by _Static_assert in port.h (menu2 slot = 704 bytes), so a tree that
does not match will not compile.
"""
import argparse
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

OFFS_C = r"""
#include <stddef.h>
#include <stdint.h>
#include "src/platform/z63_c201/port.h"
#include "src/platform/z63_c201/module_worker.h"
#include "src/platform/z63_c201/module_session.h"
#include "src/platform/z63_c201/task.h"
#include "include/fenestra_native_menu.h"
#include "include/fenestra_nraw_service.h"
#include "include/fenestra_services.h"
#include "include/fenestra_exec.h"
/* struct FxZ63ModuleWorker is private to module_worker.c; this is the same
 * declaration in the same order, so sizeof/offsetof match the real type. */
struct FxZ63ModuleWorkerProbe {
    _Atomic uint32_t phase,stop,entered,ui_puts,resume_uncertain,runtime_enabled;
    _Atomic uint32_t pending_action;
    FxResult result;
    FxZ63TaskScope task;
    _Atomic uint32_t load_ms;
    FxPlatformOwner platform;
    FxServiceOwner service;
    FxZ63ModuleSession *session;
    FxZ63SessionBuffers buffers;
    FxDiscoveredModule entry;
};
__attribute__((section(".offs"))) const uint32_t k_offs[] = {
    (uint32_t)sizeof(FxZ63PortState),
    (uint32_t)offsetof(FxZ63PortState, app_ready),
    (uint32_t)offsetof(FxZ63PortState, menu2),
    (uint32_t)sizeof(FxZ63Menu2Slot),
    (uint32_t)offsetof(FxZ63Menu2Slot, id),
    (uint32_t)offsetof(FxZ63Menu2Slot, value),
    (uint32_t)offsetof(FxZ63Menu2Slot, in_use),
    (uint32_t)offsetof(FxZ63Menu2Slot, control),
    (uint32_t)offsetof(FxZ63Menu2Slot, order),
    (uint32_t)offsetof(FxZ63Menu2Slot, option_count),
    (uint32_t)Z63_MENU2_ROWS,
    (uint32_t)offsetof(FxZ63PortState, plugin_results),
    (uint32_t)offsetof(FxZ63PortState, worker_count),
    (uint32_t)offsetof(FxZ63PortState, workers),
    (uint32_t)offsetof(FxZ63PortState, nraw),
    (uint32_t)offsetof(FxZ63PortState, h265),
    (uint32_t)offsetof(FxZ63PortState, h265_hook),
    (uint32_t)offsetof(FxZ63PortState, nraw_hook),
    (uint32_t)sizeof(struct FxZ63ModuleWorkerProbe),
    (uint32_t)offsetof(struct FxZ63ModuleWorkerProbe, entry),
    (uint32_t)offsetof(FxDiscoveredModule, bytes),
    (uint32_t)offsetof(FxDiscoveredModule, image_bytes),
    (uint32_t)offsetof(FxDiscoveredModule, stacks),
    (uint32_t)offsetof(FxDiscoveredModule, explicit_stacks),
    (uint32_t)offsetof(FxNativePage, selected),
    (uint32_t)offsetof(FxNativeMenu, rows),
    (uint32_t)offsetof(FxZ63NrawHook, words),
    (uint32_t)offsetof(FxZ63NrawPolicySet, tier),
    (uint32_t)offsetof(FxZ63NrawPolicySet, lease_map),
    (uint32_t)sizeof(FxExecLayout),
    (uint32_t)sizeof(FxZ63PluginResult),
};
"""
NAMES = ("sizeof_state app_ready menu2 slot_size slot_id slot_value in_use control order "
         "option_count rows plugin_results worker_count workers nraw h265 h265_hook nraw_hook "
         "sizeof_worker w_entry dm_bytes dm_image dm_stacks dm_explicit pg_sel menu_rows "
         "nh_words ps_tier ps_lmap sizeof_layout sizeof_pr").split()


def find_llvm():
    d = os.environ.get("FENESTRA_LLVM_BIN")
    if d:
        for host in ("clang.exe", "clang"):
            if (Path(d) / host).is_file():
                return Path(d)
    clang = shutil.which("clang")
    if clang and shutil.which("llvm-objcopy"):
        return Path(clang).parent
    return None


def build(root, work):
    llvm = find_llvm()
    if not llvm:
        raise SystemExit("clang not found: set FENESTRA_LLVM_BIN")
    clang = llvm / ("clang.exe" if os.name == "nt" else "clang")
    objcopy = llvm / ("llvm-objcopy.exe" if os.name == "nt" else "llvm-objcopy")
    src, obj, binary = work / "offs.c", work / "offs.o", work / "offs.bin"
    src.write_text(OFFS_C, encoding="ascii")
    inc = [root / p for p in ("", "include", "core", "src", "src/platform/z63_c201",
                              "src/platform/z63_c201/sdk_services", "adapters/fenestra")]
    cmd = [str(clang), "--target=aarch64-none-elf", "-std=c11", "-Oz", "-ffreestanding",
           "-DFX_FREESTANDING=1", "-DFX_CARD_PORT_INPUTS=1", "-DFX_Z63_EMBEDDED=1",
           "-DFX_PORT_HAS_PREIMAGE_CHECK=1", "-DFX_Z63_PRO_RES_WRITER=1",
           "-DFX_Z63_ROUTE_B_PRODUCTION=1", "-DFX_Z63_H265_QUALITY=1"]
    cmd += ["-I" + str(p) for p in inc] + ["-c", str(src), "-o", str(obj)]
    subprocess.run(cmd, check=True, capture_output=True, text=True)
    subprocess.run([str(objcopy), "-O", "binary", "--only-section=.offs", str(obj), str(binary)],
                   check=True, capture_output=True, text=True)
    data = binary.read_bytes()
    return dict(zip(NAMES, struct.unpack("<%dI" % (len(data) // 4), data)))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", required=True, help="Port source tree (M6GA-Fenestra checkout)")
    ap.add_argument("--out", required=True, help="JSON file for replay_incidents.py --offs")
    a = ap.parse_args()
    root = Path(a.src).resolve()
    if not (root / "src/platform/z63_c201/port.h").is_file():
        sys.exit("not a Port source tree: %s" % root)
    with tempfile.TemporaryDirectory(prefix="port-offs-") as tmp:
        offs = build(root, Path(tmp))
    Path(a.out).write_text(json.dumps(offs, indent=1))
    print(json.dumps({k: hex(v) for k, v in offs.items()}, indent=1))


if __name__ == "__main__":
    main()
