#!/usr/bin/env python3
"""Fenestra-on-Z6III full-flow simulator pieces for the QEMU nikon-z63 board.

Three subcommands correspond to the real-camera flow:

  install   Verify a real v6/v7 .zplugin (vendor/model/firmware identity,
            body SHA-256, every record preimage CRC32) against a stock
            C2.01/C2.02 EG image, apply its NOR-EG records to a copy, and
            write the persistent private plugin-store state the QEMU
            `-machine plugin-store=` model remounts on the next boot.
  revert    Restore the stock bytes from the store's inverse archive.
  check     Re-verify the store against an EG image (identity + hash).
  card      Build a FAT16 card image with real Fenestra files:
              FENESTRA/BOOT.BIN, FENESTRA/PORTS/P_<tag>.BIN and
              FENESTRA/PLUGINS/*.wlm (real-camera layout) or FENESTRA/*.wlm
              (older QEMU/source layout), with VFAT long file names.
  run       Boot QEMU with the installed EG, the card (CFexpress NVMe and
            optionally SD via -drive if=sd), the plugin store and the
            standard C2.01 fixtures; probe ctrl/port_state and the QOM
            plugin-store state over QMP; write result JSON.

The .zplugin parser/verifier is imported from AnyZcam/ZFlashCore's
host/mksappatch.py (override with ZFLASHCORE_HOST) so the wire format stays
single-sourced. The QEMU machine model is hw/arm/nikon-z63-pluginstore.h.
"""
import argparse
import re
import hashlib
import importlib.util
import json
import os
import socket
import struct
import subprocess
import sys
import tempfile
import time
import zlib
from pathlib import Path

STORE_MAGIC = b"Z63PST1\0"
STORE_HEADER_SIZE = 384
MOUNT_STATES = ["UNKNOWN", "MOUNTING", "READY", "NF_UNAVAILABLE", "FAILED",
                "INVALID", "DISABLED", "ARENA_UNAVAILABLE"]
# ZFLASHCORE_HOST must point at AnyZcam/ZFlashCore host/mksappatch.py; nothing is baked in.
DEFAULT_MKSAPPATCH = Path(os.environ["ZFLASHCORE_HOST"]) if os.environ.get("ZFLASHCORE_HOST") else None


def sha(data):
    return hashlib.sha256(data).hexdigest()


def load_mksappatch():
    spec = importlib.util.spec_from_file_location("mksappatch",
                                                  DEFAULT_MKSAPPATCH)
    mod = importlib.util.module_from_spec(spec)
    sys.modules["mksappatch"] = mod
    spec.loader.exec_module(mod)
    return mod


def parse_fw(text):
    return int(text, 0)


def apply_zplugin(zplugin_path, eg_path, model, fw_identity):
    """Return (patched_eg_bytes, stock_eg_bytes, archive, plugin_info).

    archive is a list of (offset, length, original_bytes) runs for revert.
    """
    mk = load_mksappatch()
    stock = Path(eg_path).read_bytes()
    blob = Path(zplugin_path).read_bytes()
    if len(blob) < 12 or blob[:8] != mk.MAGIC:
        raise ValueError("not a ZPLUGIN file (magic mismatch)")
    version = struct.unpack_from("<H", blob, 8)[0]
    members = []
    vendor_expected = None
    if version == 6:
        members.append(("nor-eg", blob))
    elif version == 7:
        (magic, ver, hs, ds, reserved, firmware, count, total,
         vendor_raw, model_raw, body_hash) = mk.ENVELOPE.unpack_from(blob)
        if (magic, ver, hs, ds, reserved) != (mk.MAGIC, mk.BUNDLE_VERSION,
                                               mk.ENVELOPE.size,
                                               mk.DIRECTORY.size, 0):
            raise ValueError("invalid v7 bundle envelope")
        if hs + ds + total - (hs + ds * count) < 0 or len(blob) != total:
            raise ValueError("bundle size mismatch")
        # ENVELOPE fields: header_size, directory_size, reserved, firmware,
        # member_count, total_size, vendor_raw, model_raw, body_hash.
        vendor_expected = mk.decode_id_string(vendor_raw, "vendor")
        model_hdr = mk.decode_id_string(model_raw, "model")
        if model_hdr != mk.canonical_model(model):
            raise ValueError("model mismatch: header=%r expected=%r" %
                             (model_hdr, mk.canonical_model(model)))
        h = hashlib.sha256()
        dir_raw = blob[hs:hs + ds]
        h.update(dir_raw)
        entries = []
        for i in range(count):
            tag, flags, off, length = mk.DIRECTORY.unpack_from(
                dir_raw, i * mk.DIRECTORY.size)
            entries.append((tag, off, length))
            h.update(blob[off:off + length])
        if h.digest() != body_hash:
            raise ValueError("bundle body SHA-256 mismatch")
        for tag, off, length in entries:
            region = {1: "nor-eg", 2: "nand-nisi",
                      0x80000001: "nor-test-885"}.get(tag)
            if region is None:
                raise ValueError("unsupported bundle region %#x" % tag)
            members.append((region, blob[off:off + length]))
    else:
        raise ValueError("unsupported ZPLUGIN version %d" % version)

    patched = bytearray(stock)
    archive = []
    infos = []
    for region, member in members:
        if region != "nor-eg":
            raise ValueError(
                "member region %s is not a NOR-EG patch; this store model "
                "only installs the loader/EG region (keep NISI flashing "
                "in the real AnyZcam tool)" % region)
        with tempfile.TemporaryDirectory() as td:
            mp = Path(td) / "member.spt"
            mp.write_bytes(member)
            summary = mk.verify_patch(
                mp, model, "nor-eg", None, stock, fw_version=fw_identity,
                vendor=vendor_expected) if vendor_expected else mk.verify_patch(
                mp, model, "nor-eg", None, stock, fw_version=fw_identity)
            (magic, ver, hs, rs, reserved, count, region_id, fw, flags,
             vendor_raw, model_raw, length, record_off, data_off, file_len,
             package_hash, old_hash, expected_hash, body_hash) = \
                mk.HEADER.unpack_from(member)
            infos.append({
                "vendor": mk.decode_id_string(vendor_raw, "vendor"),
                "model": mk.decode_id_string(model_raw, "model"),
                "firmware": "0x%08x" % fw,
                "records": count,
                "literal_bytes": summary.literal_bytes,
                "units": sorted(summary.units),
                "result_sha256": expected_hash.hex(),
            })
            literals = member[data_off:]
            pos = 0
            for i in range(count):
                tag, size, start, data_at, preimage, replacement = \
                    mk.RECORD.unpack_from(member, record_off +
                                         i * mk.RECORD.size)
                lit = literals[pos:pos + size]
                pos += size
                archive.append((start, size, bytes(stock[start:start + size])))
                patched[start:start + size] = lit
            if sha(patched) != expected_hash.hex():
                raise ValueError("replayed EG SHA-256 mismatch")
    archive.sort()
    return bytes(patched), stock, archive, infos, blob


def write_store(path, *, firmware_identity, mount_state, mount_reason,
                history_phase, region_base, region_length, generation,
                result_sha, stock_sha, installed_sha, name, records):
    payload = bytearray()
    for offset, length, original in records:
        payload += struct.pack("<II", offset, length) + original
    nameb = name.encode("ascii", "replace")[:63]
    h = bytearray(STORE_HEADER_SIZE)
    h[0:8] = STORE_MAGIC
    struct.pack_into("<I", h, 8, 1)
    struct.pack_into("<I", h, 12, firmware_identity)
    struct.pack_into("<I", h, 16, mount_state)
    struct.pack_into("<I", h, 20, mount_reason)
    struct.pack_into("<I", h, 24, history_phase)
    struct.pack_into("<I", h, 28, region_base)
    struct.pack_into("<I", h, 32, region_length)
    struct.pack_into("<I", h, 36, len(nameb))
    struct.pack_into("<Q", h, 40, generation)
    h[48:48 + 65] = result_sha.encode("ascii")[:65].ljust(65, b"\0")
    h[113:113 + 65] = stock_sha.encode("ascii")[:65].ljust(65, b"\0")
    h[178:178 + 65] = installed_sha.encode("ascii")[:65].ljust(65, b"\0")
    h[243:243 + len(nameb)] = nameb
    struct.pack_into("<I", h, 320, len(records))
    struct.pack_into("<I", h, 324, len(payload))
    struct.pack_into("<I", h, 328, zlib.crc32(bytes(h[:328])) & 0xffffffff)
    Path(path).write_bytes(bytes(h) + bytes(payload))


def read_store(path):
    raw = Path(path).read_bytes()
    if len(raw) < STORE_HEADER_SIZE or raw[:8] != STORE_MAGIC:
        raise ValueError("bad plugin store magic/size")
    h = raw[:STORE_HEADER_SIZE]
    rec = {
        "version": struct.unpack_from("<I", h, 8)[0],
        "firmware_identity": struct.unpack_from("<I", h, 12)[0],
        "mount_state": struct.unpack_from("<I", h, 16)[0],
        "mount_reason": struct.unpack_from("<I", h, 20)[0],
        "history_phase": struct.unpack_from("<I", h, 24)[0],
        "region_base": struct.unpack_from("<I", h, 28)[0],
        "region_length": struct.unpack_from("<I", h, 32)[0],
        "name_len": struct.unpack_from("<I", h, 36)[0],
        "generation": struct.unpack_from("<Q", h, 40)[0],
        "result_sha256": h[48:113].split(b"\0", 1)[0].decode("ascii"),
        "stock_sha256": h[113:178].split(b"\0", 1)[0].decode("ascii"),
        "installed_sha256": h[178:243].split(b"\0", 1)[0].decode("ascii"),
        "name": h[243:307].split(b"\0", 1)[0].decode("ascii", "replace"),
        "record_count": struct.unpack_from("<I", h, 320)[0],
        "archive_bytes": struct.unpack_from("<I", h, 324)[0],
    }
    rec["mount_name"] = (MOUNT_STATES[rec["mount_state"]]
                         if rec["mount_state"] < len(MOUNT_STATES)
                         else str(rec["mount_state"]))
    pos = STORE_HEADER_SIZE
    records = []
    for _ in range(rec["record_count"]):
        off, length = struct.unpack_from("<II", raw, pos)
        pos += 8
        records.append((off, length, raw[pos:pos + length]))
        pos += length
    rec["records"] = records
    return rec


def verify_store(store_path, eg_path, expected_fw):
    try:
        st = read_store(store_path)
    except OSError:
        return {"mount": "NF_UNAVAILABLE", "reason": "missing store file"}
    except ValueError as e:
        return {"mount": "INVALID", "reason": str(e)}
    eg = Path(eg_path).read_bytes()
    if st["firmware_identity"] != expected_fw:
        return {"mount": "FAILED", "reason": "identity mismatch",
                "store_fw": "0x%08x" % st["firmware_identity"],
                "expected_fw": "0x%08x" % expected_fw}
    if st["region_length"] != len(eg) or sha(eg) != st["result_sha256"]:
        return {"mount": "FAILED", "reason": "installed EG hash mismatch",
                "expected_sha256": st["result_sha256"], "eg_sha256": sha(eg)}
    return {"mount": "READY", "plugin": st["name"],
            "identity": "0x%08x" % st["firmware_identity"],
            "history_phase": st["history_phase"]}


def cmd_install(a):
    fw = parse_fw(a.fw_identity)
    patched, stock, archive, infos, blob = apply_zplugin(
        a.zplugin, a.eg, a.model, fw)
    out_eg = Path(a.out_eg)
    out_eg.parent.mkdir(parents=True, exist_ok=True)
    out_eg.write_bytes(patched)
    gen = 1
    if Path(a.store).exists():
        try:
            gen = read_store(a.store)["generation"] + 1
        except Exception:
            pass
    write_store(
        a.store, firmware_identity=fw, mount_state=2, mount_reason=0,
        history_phase=3 if archive else 0, region_base=0,
        region_length=len(patched), generation=gen,
        result_sha=sha(patched), stock_sha=sha(stock), installed_sha=sha(blob),
        name=Path(a.zplugin).name, records=archive)
    result = {
        "result": "READY", "model": a.model,
        "firmware_identity": "0x%08x" % fw,
        "plugin": Path(a.zplugin).name,
        "plugin_sha256": sha(blob),
        "out_eg": str(out_eg), "out_eg_sha256": sha(patched),
        "stock_eg_sha256": sha(stock),
        "records": len(archive),
        "archive_bytes": sum(8 + len(r[2]) for r in archive),
        "members": infos, "store": a.store, "generation": gen,
    }
    print(json.dumps(result, indent=1))
    return 0


def cmd_check(a):
    st = verify_store(a.store, a.eg, parse_fw(a.fw_identity))
    try:
        full = read_store(a.store)
        st["records"] = full["record_count"]
        st["generation"] = full["generation"]
    except Exception:
        pass
    print(json.dumps(st, indent=1))
    return 0 if st["mount"] == "READY" else 2


def cmd_revert(a):
    st = read_store(a.store)
    eg = bytearray(Path(a.eg).read_bytes())
    if sha(eg) != st["result_sha256"] and sha(eg) != st["stock_sha256"]:
        raise SystemExit("EG matches neither installed nor stock SHA-256")
    if sha(eg) == st["result_sha256"]:
        for off, length, original in sorted(st["records"]):
            eg[off:off + length] = original
    if sha(eg) != st["stock_sha256"]:
        raise SystemExit("restored EG SHA-256 does not match stock")
    out = Path(a.out_eg or a.eg)
    out.write_bytes(eg)
    write_store(
        a.store, firmware_identity=st["firmware_identity"], mount_state=2,
        mount_reason=0, history_phase=0, region_base=st["region_base"],
        region_length=len(eg), generation=st["generation"] + 1,
        result_sha=sha(eg), stock_sha=st["stock_sha256"],
        installed_sha=st["installed_sha256"], name="", records=[])
    print(json.dumps({"result": "READY", "reverted_to_stock": True,
                      "eg_sha256": sha(eg), "store": a.store,
                      "history_phase": 0}, indent=1))
    return 0


# --------------------------------------------------------------------------
# FAT16 card with VFAT LFNs
# --------------------------------------------------------------------------

def lfn_checksum(short11):
    s = 0
    for b in short11:
        s = (((s & 1) << 7) + (s >> 1) + b) & 0xff
    return s


def make_short_name(name, used):
    base, _, ext = name.rpartition(".")
    if not base:
        base, ext = name, ""
    def ok83(s):
        return (1 <= len(s) <= 8 and
                all(c in "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-~" for c in s))
    up_b, up_e = base.upper(), ext.upper()
    if ok83(up_b) and len(up_e) <= 3 and all(
            c in "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789" for c in up_e):
        short = (up_b.ljust(8) + up_e.ljust(3)).encode("ascii")
        if short not in used:
            used.add(short)
            return short, False
    stem = "".join(c for c in up_b if c in
                   "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789")[:6] or "FILE"
    ext3 = "".join(c for c in up_e if c in
                   "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789")[:3] or "WLM"
    for i in range(1, 10):
        short = ("%s~%d" % (stem, i)).ljust(8)[:8] + ext3.ljust(3)
        short = short.encode("ascii")
        if short not in used:
            used.add(short)
            return short, True
    raise RuntimeError("no free short name")


def dirent_83(short11, attr, cluster, size):
    e = bytearray(32)
    e[0:11] = short11
    e[11] = attr
    struct.pack_into("<H", e, 20, cluster >> 16)
    struct.pack_into("<H", e, 26, cluster & 0xffff)
    struct.pack_into("<I", e, 28, size)
    return bytes(e)


def lfn_entries(long_name, short11):
    chk = lfn_checksum(short11)
    chars = long_name.encode("utf-16le")
    parts = [chars[i:i + 26] for i in range(0, len(chars), 26)]
    if len(parts) > 20:
        raise ValueError("LFN too long")
    if len(chars) % 26 == 0:
        parts.append(b"")
    out = bytearray()
    total = len(parts)
    for idx in range(total - 1, -1, -1):
        p = parts[idx]
        if idx < total - 1:
            p = p + b"\0\0"
        p = p.ljust(26, b"\xff")
        e = bytearray(32)
        seq = idx + 1
        e[0] = seq | (0x40 if idx == total - 1 else 0)
        e[1:11] = p[0:10]
        e[11] = 0x0F
        e[13] = chk
        e[14:26] = p[10:22]
        e[26:28] = b"\0\0"
        e[28:32] = p[22:26]
        out += e
    return bytes(out)


def build_fat16(files, out_path, size_mib=64):
    # Match the geometry of the card the RTOS/Fenestra flow is known to
    # mount (scratch-v21-run.raw): 64 MiB, 4 KiB clusters, 32 reserved
    # sectors, two 64-sector FATs, 512 root entries.
    SEC = 512
    SPB = size_mib * 2048
    SPC = 8
    RES = 32
    NFATS = 2
    ROOTENT = 512
    SPF = 64
    root_secs = ROOTENT * 32 // SEC
    data_sec = RES + NFATS * SPF + root_secs
    nclus = (SPB - data_sec) // SPC
    if not (4085 <= nclus <= 65524):
        raise ValueError("not FAT16 cluster range: %d" % nclus)
    img = bytearray(SPB * SEC)
    # boot sector
    img[0:3] = b"\xeb\x3c\x90"
    img[3:11] = b"FENESTRA"
    struct.pack_into("<H", img, 11, SEC)
    img[13] = SPC
    struct.pack_into("<H", img, 14, RES)
    img[16] = NFATS
    struct.pack_into("<H", img, 17, ROOTENT)
    struct.pack_into("<H", img, 19, SPB if SPB < 65536 else 0)
    struct.pack_into("<I", img, 32, SPB)  # total sectors 32-bit (SPB > 65535)
    img[21] = 0xf8
    struct.pack_into("<H", img, 22, SPF)
    struct.pack_into("<H", img, 24, 32)
    struct.pack_into("<H", img, 26, 64)
    img[36] = 0x80
    img[38] = 0x29
    struct.pack_into("<I", img, 39, 0x12345678)
    img[43:54] = b"Z63FLOW    "
    img[54:62] = b"FAT16   "
    img[510:512] = b"\x55\xaa"
    fat_off = RES * SEC
    root_off = (RES + NFATS * SPF) * SEC
    data_off = data_sec * SEC
    fat = [0] * (nclus + 2)  # index == cluster number (0 and 1 reserved)
    fat[0], fat[1] = 0xfff8, 0xffff
    next_c = [2]

    def alloc(nbytes):
        need = max(1, (nbytes + SPC * SEC - 1) // (SPC * SEC))
        first = next_c[0]
        for k in range(need):
            c = next_c[0]
            next_c[0] += 1
            fat[c] = (c + 1) if k < need - 1 else 0xffff
        return first, need

    def write_clusters(first, data):
        off = data_off + (first - 2) * SPC * SEC
        img[off:off + len(data)] = data

    used = set()
    # Normalize tree: dict name -> (bytes) or dict
    def build_dir(tree, is_root=False):
        entries = []
        for name, val in tree.items():
            if isinstance(val, dict):
                sub_first, sub_need = alloc(sum(
                    32 * (1 + ((len(n) + 12) // 13) if n != n.upper()
                          or len(n) > 12 else 0) for n in val) + 64)
                short, need_lfn = make_short_name(name, used)
                es = (lfn_entries(name, short) if need_lfn else b"") + \
                    dirent_83(short, 0x10, sub_first, 0)
                entries.append((es, True))
                build_dir_into(val, sub_first, sub_need)
            else:
                first, need = alloc(len(val))
                write_clusters(first, val)
                short, need_lfn = make_short_name(name, used)
                es = (lfn_entries(name, short) if need_lfn else b"") + \
                    dirent_83(short, 0x20, first, len(val))
                entries.append((es, False))
        return b"".join(e[0] for e in entries)

    def build_dir_into(tree, first_cluster, cluster_count):
        blob = build_dir(tree)
        cap = cluster_count * SPC * SEC
        if len(blob) > cap:
            raise ValueError("directory too small for entries")
        write_clusters(first_cluster, blob)

    root_blob = bytearray()
    for name, val in files.items():
        if isinstance(val, dict):
            # allocate a generously sized contiguous cluster run for entries
            # by first building a prototype with preallocated clusters.
            pass
    # Simpler deterministic two-pass: assign directory clusters with enough
    # space from the full recursive entry count, then write.
    def count_entries(tree):
        total = 0
        for name, val in tree.items():
            total += 32
            total += 32 * ((len(name) + 12) // 13) if (
                len(name) > 12 or name != name.upper() or name.count(".") > 1
            ) else 0
            if isinstance(val, dict):
                total += count_entries(val)
        return total

    dir_clusters = {}
    def assign_dirs(tree, key):
        total = 0
        for name, val in tree.items():
            total += 64  # LFN+83 slack
            if isinstance(val, dict):
                total += assign_dirs(val, key + (name,))
        need = max(1, (total + SPC * SEC - 1) // (SPC * SEC))
        dir_clusters[key] = (next_c[0], need)
        next_c[0] += need
        for k in range(need):
            fat[next_c[0] - need + k] = (
                next_c[0] - need + k + 1 if k < need - 1 else 0xffff)
        return total

    assign_total = assign_dirs(files, ())
    if assign_total > ROOTENT * 32:
        raise ValueError("root directory too large")
    # file data allocation follows directory clusters
    def emit_dir(tree, key):
        entries = []
        for name, val in tree.items():
            if isinstance(val, dict):
                first, need = dir_clusters[key + (name,)]
                write_clusters(first, emit_dir(val, key + (name,)))
                short, need_lfn = make_short_name(name, used)
                es = (lfn_entries(name, short) if need_lfn else b"") + \
                    dirent_83(short, 0x10, first, 0)
            else:
                first, need = alloc(len(val))
                write_clusters(first, val)
                short, need_lfn = make_short_name(name, used)
                es = (lfn_entries(name, short) if need_lfn else b"") + \
                    dirent_83(short, 0x20, first, len(val))
            entries.append(es)
        return b"".join(entries)

    root_blob = emit_dir(files, ())
    img[root_off:root_off + len(root_blob)] = root_blob
    # write FATs
    fat_bytes = bytearray((nclus + 2) * 2)
    for i, v in enumerate(fat):
        struct.pack_into("<H", fat_bytes, i * 2, v)
    for f in range(NFATS):
        off = fat_off + f * SPF * SEC
        img[off:off + len(fat_bytes)] = fat_bytes
    Path(out_path).parent.mkdir(parents=True, exist_ok=True)
    Path(out_path).write_bytes(img)
    return {"image": str(out_path), "size": len(img), "clusters": nclus,
            "fat16": True}


def build_mbr_fat32(files, out_path, part_lba=63, part_secs=262144,
                    disk_secs=None):
    """Real-camera-style card: MBR partition 0x0C at LBA 63, FAT32 128 MiB.

    Geometry matches the card the C2.01 takeover flow mounts
    (scratch-v21 / real-plugins-aclass): bps=512, spc=1, reserved=32,
    2 FATs x 2033 sectors, root cluster 2, backup boot sector 6.
    """
    PART_LBA = part_lba
    PART_SECS = part_secs
    SEC = 512
    SPF = 2033
    RES = 32
    NFATS = 2
    DATA_SEC = RES + NFATS * SPF
    NCLUS = PART_SECS - DATA_SEC
    part_off = PART_LBA * SEC
    total_disk_secs = disk_secs if disk_secs is not None else PART_LBA + PART_SECS
    img = bytearray(total_disk_secs * SEC)
    if PART_LBA > 0:
        # MBR
        mbr = bytearray(512)
        pe = mbr[446:462]
        pe[4] = 0x0C
        struct.pack_into("<II", pe, 8, PART_LBA, PART_SECS)
        mbr[446:462] = pe
        mbr[510:512] = b"\x55\xaa"
        img[0:512] = mbr
    # FAT32 BPB
    bs = bytearray(512)
    bs[0:3] = b"\xeb\x58\x90"
    bs[3:11] = b"MSWIN4.1"
    struct.pack_into("<H", bs, 11, SEC)
    bs[13] = 1
    struct.pack_into("<H", bs, 14, RES)
    bs[16] = NFATS
    struct.pack_into("<H", bs, 17, 0)
    struct.pack_into("<H", bs, 19, 0)
    bs[21] = 0xF8
    struct.pack_into("<H", bs, 22, 0)
    struct.pack_into("<I", bs, 32, PART_SECS)
    struct.pack_into("<I", bs, 36, SPF)
    struct.pack_into("<I", bs, 44, 2)      # root cluster
    struct.pack_into("<H", bs, 48, 1)      # FSInfo
    struct.pack_into("<H", bs, 50, 6)      # backup boot sector
    bs[64] = 0x80
    bs[66] = 0x29
    struct.pack_into("<I", bs, 67, 0x12345678)
    bs[71:82] = b"FENESTRA   "
    bs[82:90] = b"FAT32   "
    bs[510:512] = b"\x55\xaa"
    img[part_off:part_off + 512] = bs
    img[part_off + 6 * SEC:part_off + 7 * SEC] = bs
    # FSInfo
    fsi = bytearray(512)
    struct.pack_into("<I", fsi, 0, 0x41615252)
    struct.pack_into("<I", fsi, 484, 0x61417272)
    struct.pack_into("<I", fsi, 488, 0xFFFFFFFF)
    struct.pack_into("<I", fsi, 492, 0xFFFFFFFF)
    struct.pack_into("<I", fsi, 508, 0xAA550000)
    img[part_off + SEC:part_off + 2 * SEC] = fsi

    fat = [0] * (NCLUS + 2)
    fat[0], fat[1] = 0x0FFFFFF8, 0x0FFFFFFF
    next_c = [3]  # cluster 2 is the root directory
    # Root directory uses cluster 2 (one cluster suffices).
    fat[2] = 0x0FFFFFFF

    def alloc(nbytes):
        need = max(1, (nbytes + SEC - 1) // SEC)
        first = next_c[0]
        for k in range(need):
            c = next_c[0]
            next_c[0] += 1
            if c >= NCLUS + 2:
                raise ValueError("card full")
            fat[c] = (c + 1) if k < need - 1 else 0x0FFFFFFF
        return first, need

    def write_clusters(first, data):
        off = part_off + DATA_SEC * SEC + (first - 2) * SEC
        img[off:off + len(data)] = data

    def entry_with_optional_lfn(name, short, attr, cluster, size):
        need_lfn = not (
            len(name) <= 12 and
            all(c in "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-." for c in name) and
            name.upper() == name
        )
        out = lfn_entries(name, short) if need_lfn else b""
        e = bytearray(32)
        e[0:11] = short
        e[11] = attr
        struct.pack_into("<H", e, 20, cluster >> 16)
        struct.pack_into("<H", e, 26, cluster & 0xffff)
        struct.pack_into("<I", e, 28, size)
        return out + bytes(e)

    used = set()
    dir_clusters = {}

    def assign_dirs(tree, key):
        total = 0
        for name, val in tree.items():
            total += 64
            if isinstance(val, dict):
                total += assign_dirs(val, key + (name,))
        need = max(1, (total + SEC - 1) // SEC)
        first = next_c[0]
        for k in range(need):
            c = next_c[0]
            next_c[0] += 1
            fat[c] = (c + 1) if k < need - 1 else 0x0FFFFFFF
        dir_clusters[key] = (first, need)
        return total

    assign_dirs(files, ())
    dir_clusters[()] = (2, 1)

    def emit_dir(tree, key, parent_cluster):
        entries = []
        if key:
            self_first = dir_clusters[key][0]
            entries.append(dirent_83(b".          ", 0x10, self_first, 0))
            entries.append(dirent_83(b"..         ", 0x10, parent_cluster, 0))
        for name, val in tree.items():
            short, _ = make_short_name(name, used)
            if isinstance(val, dict):
                first, need = dir_clusters[key + (name,)]
                entries.append(entry_with_optional_lfn(
                    name, short, 0x10, first, 0))
                # children emitted after allocating this directory's bytes
                continue
            first, need = alloc(len(val))
            write_clusters(first, val)
            entries.append(entry_with_optional_lfn(
                name, short, 0x20, first, len(val)))
        blob = b"".join(entries)
        if key:
            first, need = dir_clusters[key]
            if len(blob) > need * SEC:
                raise ValueError("directory %r needs more clusters" % (key,))
            write_clusters(first, blob)
        else:
            if len(blob) > SEC:
                raise ValueError("root directory exceeds one FAT32 cluster")
            write_clusters(2, blob)
        for name, val in tree.items():
            if isinstance(val, dict):
                emit_dir(val, key + (name,), dir_clusters[key][0] if key else 0)
        return blob

    emit_dir(files, (), 0)
    # Write FATs (4-byte entries)
    fat_bytes = bytearray((NCLUS + 2) * 4)
    for i, v in enumerate(fat):
        struct.pack_into("<I", fat_bytes, i * 4, v)
    for f in range(NFATS):
        off = part_off + (RES + f * SPF) * SEC
        img[off:off + len(fat_bytes)] = fat_bytes
    Path(out_path).parent.mkdir(parents=True, exist_ok=True)
    Path(out_path).write_bytes(img)
    return {"image": str(out_path), "size": len(img), "clusters": NCLUS,
            "filesystem": "mbr-fat32", "partition_lba": PART_LBA}


# --------------------------------------------------------------------------
# exFAT card with long file names (real CFexpress format)
# --------------------------------------------------------------------------

def _exfat_ror32(v, n=1):
    return ((v >> n) | ((v << (32 - n)) & 0xFFFFFFFF)) & 0xFFFFFFFF


def _exfat_checksum32(data, skip=()):
    c = 0
    skip = set(skip)
    for i, b in enumerate(data):
        if i in skip:
            continue
        c = (_exfat_ror32(c) + b) & 0xFFFFFFFF
    return c


def _exfat_ror16(v, n=1):
    return ((v >> n) | ((v << (16 - n)) & 0xFFFF)) & 0xFFFF


def _exfat_name_hash(name):
    # Stock firmware 0x4090d8ec folds each character through the up-case
    # table and does two rotate16-add steps: low byte, then high byte.
    # For ASCII (up-case entries 0x00XX) this is ROR16(ROR16(h)+up), ROR16+0.
    h = 0
    for ch in name:
        u = ord(ch)
        if 0x61 <= u <= 0x7A:
            u -= 0x20
        h = (_exfat_ror16(h) + (u & 0xFF)) & 0xFFFF
        h = (_exfat_ror16(h) + ((u >> 8) & 0xFF)) & 0xFFFF
    return h


def _exfat_entry_checksum(entries):
    c = 0
    for idx, e in enumerate(entries):
        for i, b in enumerate(e):
            if idx == 0 and i in (2, 3):
                continue
            c = (_exfat_ror16(c) + b) & 0xFFFF
    return c


def _exfat_file_entries(name, attr, first_cluster, size):
    """File (0x85) + Stream Extension (0xC0) + File Name (0xC1...) entries."""
    u = name.encode("utf-16le")
    chars = [u[i:i + 2] for i in range(0, len(u), 2)]
    n = len(chars)
    if not (1 <= n <= 255):
        raise ValueError("exFAT name length out of range: %r" % name)
    nname = (n + 14) // 15
    fe = bytearray(32)
    fe[0] = 0x85
    fe[1] = 1 + nname
    struct.pack_into("<H", fe, 4, attr)
    ts = 0 | (((2026 - 1980) << 25 | 12 << 21 | 21 << 16))
    struct.pack_into("<I", fe, 8, ts)
    struct.pack_into("<I", fe, 12, ts)
    struct.pack_into("<I", fe, 16, ts)
    se = bytearray(32)
    se[0] = 0xC0
    se[1] = 0x01  # AllocationPossible, FAT chain
    se[3] = n
    struct.pack_into("<H", se, 4, _exfat_name_hash(name))
    struct.pack_into("<Q", se, 8, size)
    struct.pack_into("<I", se, 20, first_cluster)
    struct.pack_into("<Q", se, 24, size)
    entries = [fe, se]
    for k in range(nname):
        ne = bytearray(32)
        ne[0] = 0xC1
        for j in range(15):
            idx = k * 15 + j
            if idx < n:
                ne[2 + j * 2:4 + j * 2] = chars[idx]
        entries.append(ne)
    ck = _exfat_entry_checksum(entries)
    struct.pack_into("<H", fe, 2, ck)
    return b"".join(bytes(e) for e in entries)


def build_mbr_exfat(files, out_path, part_lba=63, part_secs=262272,
                    cluster_shift=6, populated=False):
    """Real-camera-style exFAT card: MBR partition 0x07 at LBA 63, 32 KiB
    clusters, long UTF-16LE names in root/sub-directory entries.

    The stock firmware's FAT32 directory-next skips 0x0F LFN entries and only
    returns 8.3 short names; its exFAT branch returns the UTF-16LE long name at
    raw[14..], which Port's catalog.c expects. Pure Python, no mkfs.exfat.
    """
    SEC = 512
    if populated:
        # 8 directories spanning two clusters each, with holes between extents.
        if any(k.upper() == "DCIM" for k in files):
            raise ValueError("DCIM already supplied")
        files = {"DCIM": {f"{100+i}NZ63": {f"DSC_{j:04}.JPG": b"dcim"
                                          for j in range(384)} for i in range(8)}, **files}
        part_secs = 524544
    # part_secs=262272 makes ClusterCount 4096 (a multiple of 8): the stock
    # exFAT directory scan (0x4090df30) miscomputes its bitmap remainder when
    # ClusterCount % 8 != 0 and the bitmap is an exact sector multiple.
    csize = (1 << cluster_shift) * SEC
    part_off = part_lba * SEC
    img = bytearray((part_lba + part_secs) * SEC)
    if part_lba > 0:
        mbr = bytearray(512)
        pe = mbr[446:462]
        pe[4] = 0x07
        struct.pack_into("<II", pe, 8, part_lba, part_secs)
        mbr[446:462] = pe
        mbr[510:512] = b"\x55\xaa"
        img[0:512] = mbr
    fat_off = max(24, 1 << cluster_shift)
    if fat_off % (1 << cluster_shift):
        fat_off = ((fat_off + (1 << cluster_shift) - 1) // (1 << cluster_shift)) * (1 << cluster_shift)
    heap_off = fat_off + 1
    while True:
        cluster_count = (part_secs - heap_off) // (1 << cluster_shift)
        fat_len = ((cluster_count + 2) * 4 + SEC - 1) // SEC
        new_heap = fat_off + fat_len
        if new_heap % (1 << cluster_shift):
            new_heap = ((new_heap + (1 << cluster_shift) - 1) // (1 << cluster_shift)) * (1 << cluster_shift)
        if new_heap == heap_off:
            break
        heap_off = new_heap
    cluster_count = (part_secs - heap_off) // (1 << cluster_shift)
    fat_len = ((cluster_count + 2) * 4 + SEC - 1) // SEC
    heap_off = fat_off + fat_len
    if heap_off % (1 << cluster_shift):
        heap_off = ((heap_off + (1 << cluster_shift) - 1) // (1 << cluster_shift)) * (1 << cluster_shift)
    cluster_count = (part_secs - heap_off) // (1 << cluster_shift)
    if cluster_count + 2 > fat_len * SEC // 4:
        raise ValueError("exFAT geometry overflow")
    fat = [0] * (cluster_count + 2)
    fat[0], fat[1] = 0xFFFFFFF8, 0xFFFFFFFF
    next_cluster = [2]
    allocated = set()

    def alloc(n, stride=1):
        if n <= 0:
            return 0
        first = next_cluster[0]
        if first + n * stride > cluster_count + 2:
            raise ValueError("card full")
        for k in range(n):
            c = first + k * stride
            allocated.add(c)
            fat[c] = (c + stride) if k < n - 1 else 0xFFFFFFFF
        next_cluster[0] += n * stride
        return first

    def cl_offset(c):
        return part_off + heap_off * SEC + (c - 2) * csize

    def clusters_for(nbytes):
        return max(1, (nbytes + csize - 1) // csize)

    # Allocation bitmap (one or more clusters) and up-case table (128 KiB).
    bitmap_len = (cluster_count + 7) // 8
    bitmap_first = alloc(clusters_for(bitmap_len))
    upcase_data = bytearray(0x20000)
    for c in range(0x10000):
        struct.pack_into("<H", upcase_data, c * 2,
                         c - 0x20 if 0x61 <= c <= 0x7A else c)
    upcase_len = len(upcase_data)
    upcase_first = alloc(clusters_for(upcase_len))

    def dir_entry_count(node):
        return sum(2 + (len(name) + 14) // 15 for name in node)

    plan = {}

    def allocate_tree(node, path, is_root=False):
        nbytes = (3 if is_root else 0) * 32 + dir_entry_count(node) * 32
        nclus = max(1, (nbytes + csize - 1) // csize)
        plan[path] = (alloc(nclus, 2 if populated else 1), nclus, "dir", nbytes)
        for name, val in node.items():
            p = path + (name,)
            if isinstance(val, dict):
                allocate_tree(val, p, False)
            else:
                plan[p] = (alloc(clusters_for(len(val))), clusters_for(len(val)),
                           "file", len(val))

    allocate_tree(files, ())

    def write_files(node, path):
        for name, val in node.items():
            p = path + (name,)
            if isinstance(val, dict):
                write_files(val, p)
            elif len(val):
                fc = plan[p][0]
                img[cl_offset(fc):cl_offset(fc) + len(val)] = val

    write_files(files, ())

    def emit_dir(node, path, is_root=False):
        ents = []
        if is_root:
            label = "FENESTRA"
            le = bytearray(32)
            le[0] = 0x83
            le[1] = len(label)
            lu = label.encode("utf-16le")
            le[2:2 + len(lu)] = lu
            ents.append(bytes(le))
            be = bytearray(32)
            be[0] = 0x81
            struct.pack_into("<I", be, 20, bitmap_first)
            struct.pack_into("<Q", be, 24, bitmap_len)
            ents.append(bytes(be))
            ue = bytearray(32)
            ue[0] = 0x82
            # Stock 0x4090c220 (exFAT up-case scan) accumulates the checksum
            # while walking sectors but drops the final sector when
            # UpcaseTableSize is an exact multiple of the sector size
            # (observed 0xfaab54ff = checksum of all but the last 512 bytes).
            ue_ck = _exfat_checksum32(upcase_data[:-SEC] if upcase_len % SEC == 0
                                      else upcase_data)
            struct.pack_into("<I", ue, 4, ue_ck)
            struct.pack_into("<I", ue, 20, upcase_first)
            struct.pack_into("<Q", ue, 24, upcase_len)
            ents.append(bytes(ue))
        dirs = []
        for name, val in node.items():
            p = path + (name,)
            fc = plan[p][0]
            if isinstance(val, dict):
                ents.append(_exfat_file_entries(name, 0x10, fc, 0))
                dirs.append((val, p))
            else:
                ents.append(_exfat_file_entries(name, 0x20, fc, len(val)))
        blob = b"".join(ents)
        fc, nclus, _, nbytes = plan[path]
        if len(blob) > nclus * csize:
            raise ValueError("exFAT directory %r overflow" % (path,))
        for i in range(0, len(blob), csize):
            chunk = blob[i:i+csize]
            img[cl_offset(fc):cl_offset(fc) + len(chunk)] = chunk
            fc = fat[fc]
        for val, p in dirs:
            emit_dir(val, p, False)

    emit_dir(files, (), True)

    bm = bytearray(bitmap_len)
    for c in allocated:
        idx = c - 2
        if 0 <= idx < cluster_count:
            bm[idx >> 3] |= (1 << (idx & 7))
    img[cl_offset(bitmap_first):cl_offset(bitmap_first) + len(bm)] = bm
    img[cl_offset(upcase_first):cl_offset(upcase_first) + upcase_len] = upcase_data
    fat_bytes = b"".join(struct.pack("<I", v) for v in fat)
    img[part_off + fat_off * SEC:part_off + fat_off * SEC + len(fat_bytes)] = fat_bytes

    bs = bytearray(512)
    bs[0:3] = b"\xeb\x76\x90"
    bs[3:11] = b"EXFAT   "
    struct.pack_into("<Q", bs, 64, part_lba)
    struct.pack_into("<Q", bs, 72, part_secs)
    struct.pack_into("<I", bs, 80, fat_off)
    struct.pack_into("<I", bs, 84, fat_len)
    struct.pack_into("<I", bs, 88, heap_off)
    struct.pack_into("<I", bs, 92, cluster_count)
    struct.pack_into("<I", bs, 96, plan[()][0])
    struct.pack_into("<I", bs, 100, 0x12345678)
    struct.pack_into("<H", bs, 104, 0x0100)
    struct.pack_into("<H", bs, 106, 0)
    bs[108] = 9
    bs[109] = cluster_shift
    bs[110] = 1
    bs[111] = 0x80
    bs[112] = min(100, (len(allocated) * 100) // max(1, cluster_count))
    bs[510:512] = b"\x55\xaa"
    region = bytearray(12 * SEC)
    region[0:512] = bs
    for n in range(1, 9):
        region[n * SEC + 510:n * SEC + 512] = b"\x55\xaa"
    # The exFAT boot checksum skips VolumeFlags (106-107) and PercentInUse
    # (112) in the Main Boot Sector; the stock parser enforces this.
    ck = _exfat_checksum32(region[0:11 * SEC], skip=(106, 107, 112))
    for n in range(128):
        struct.pack_into("<I", region, 11 * SEC + n * 4, ck)
    img[part_off:part_off + 12 * SEC] = region
    img[part_off + 12 * SEC:part_off + 24 * SEC] = region
    Path(out_path).parent.mkdir(parents=True, exist_ok=True)
    Path(out_path).write_bytes(img)
    return {"image": str(out_path), "size": len(img), "clusters": cluster_count,
            "filesystem": "mbr-exfat", "partition_lba": part_lba,
            "cluster_size": csize, "root_cluster": plan[()][0]}


def exfat_files(image_path, part_lba=63):
    """{dir/name: bytes} of everything on a virtual exFAT card (read-only)."""
    raw = Path(image_path).read_bytes()
    p0 = part_lba * 512
    bs = raw[p0:p0 + 512]
    if bs[3:11] != b"EXFAT   ":
        raise ValueError("not an exFAT boot sector")
    csize = 512 << bs[109]
    fat_off = struct.unpack_from("<I", bs, 80)[0]
    heap_off = struct.unpack_from("<I", bs, 88)[0]
    root_cluster = struct.unpack_from("<I", bs, 96)[0]
    fat_base = p0 + fat_off * 512
    heap_base = p0 + heap_off * 512

    def chain(first, length=None):
        if not first:
            return []
        out = []
        c = first
        limit = 1 << 20
        while c >= 2 and c < 0xFFFFFFF8 and len(out) < limit:
            out.append(c)
            if length is not None and len(out) * csize >= length:
                break
            nxt = struct.unpack_from("<I", raw, fat_base + c * 4)[0]
            if nxt in (0, 0xFFFFFFFF) or nxt < 2:
                break
            c = nxt
        return out

    def read_chain(clusters, length=None):
        data = b"".join(raw[heap_base + (c - 2) * csize:
                              heap_base + (c - 1) * csize] for c in clusters)
        return data[:length] if length is not None else data

    out = {}

    def walk(first, prefix, length=None):
        data = read_chain(chain(first, length), length)
        i = 0
        while i + 32 <= len(data):
            e = data[i:i + 32]
            et = e[0]
            if et == 0x85:
                sec_count = e[1]
                attr = struct.unpack_from("<H", e, 4)[0]
                if i + (1 + sec_count) * 32 > len(data):
                    break
                se = data[i + 32:i + 64]
                if se[0] != 0xC0:
                    i += 32
                    continue
                name_len = se[3]
                first_c = struct.unpack_from("<I", se, 20)[0]
                data_len = struct.unpack_from("<Q", se, 24)[0]
                flags = se[1]
                u16 = b""
                nent = (name_len + 14) // 15
                for k in range(nent):
                    ne = data[i + (2 + k) * 32:i + (3 + k) * 32]
                    if ne[0] != 0xC1:
                        break
                    u16 += bytes(ne[2:32])
                name = u16[:name_len * 2].decode("utf-16le", "replace")
                if data_len and not (flags & 0x02) and not (attr & 0x10):
                    clusters = chain(first_c, data_len)
                elif attr & 0x10:
                    clusters = chain(first_c)
                else:
                    clusters = [first_c] if first_c else []
                if attr & 0x10:
                    walk(first_c, (prefix + "/" + name).lstrip("/"))
                else:
                    out[(prefix + "/" + name).lstrip("/")] = read_chain(clusters, data_len)
                i += (1 + sec_count) * 32
                continue
            i += 32

    walk(root_cluster, "")
    return out


def cmd_card(a):
    tree = {}
    fen = {}
    if a.boot:
        fen["BOOT.BIN"] = Path(a.boot).read_bytes()
    if a.port:
        fen["PORTS"] = {Path(a.port).name: Path(a.port).read_bytes()}
    wlms = {}
    for p in a.wlm or []:
        wlms[Path(p).name] = Path(p).read_bytes()
    if a.layout in ("plugins", "both"):
        fen["PLUGINS"] = dict(wlms)
    if a.layout in ("root", "both"):
        for k, v in wlms.items():
            fen[k] = v
    for item in a.extra or []:
        name, _, path = item.partition("=")
        fen[name] = Path(path).read_bytes()
    tree["FENESTRA"] = fen
    def build_chosen(tree, out):
        if a.fs == "mbr-fat32":
            return build_mbr_fat32(tree, out)
        if a.fs == "exfat":
            return build_mbr_exfat(tree, out)
        if a.fs == "sd-fat32":
            # 128 MiB power-of-two disk (QEMU SD requirement): keep the real
            # card's MBR partition start at LBA 63 and fit 262081 sectors.
            return build_mbr_fat32(tree, out, part_lba=63,
                                   part_secs=262144 - 63,
                                   disk_secs=262144)
        if a.fs == "sd-raw-fat32":
            return build_mbr_fat32(tree, out, part_lba=0,
                                   part_secs=262144, disk_secs=262144)
        return build_fat16(tree, out, a.size_mib)
    if a.sd_out:
        info = build_chosen(tree, a.sd_out)
        print(json.dumps(info, indent=1))
    if a.out:
        info = build_chosen(tree, a.out)
        info["layout"] = a.layout
        info["wlms"] = list(wlms)
        print(json.dumps(info, indent=1))
    return 0


# --------------------------------------------------------------------------
# QEMU run / QMP probe
# --------------------------------------------------------------------------

class Qmp:
    def __init__(self, port, timeout=30):
        self.s = socket.create_connection(("127.0.0.1", port), timeout)
        self.s.settimeout(timeout)
        self.f = self.s.makefile("rwb", 0)
        self.f.readline()
        self.cmd("qmp_capabilities")

    def cmd(self, execute, **args):
        self.f.write((json.dumps({"execute": execute, "arguments": args}) +
                      "\n").encode())
        while True:
            r = json.loads(self.f.readline())
            if "return" in r:
                return r["return"]
            if "error" in r:
                raise RuntimeError(r["error"])

    def hmp(self, line):
        r = self.cmd("human-monitor-command", **{"command-line": line})
        return r if isinstance(r, str) else json.dumps(r)

    def mem(self, addr, n, *, physical=False):
        ret = self.hmp(("xp" if physical else "x") + "/%dwx %#x" % (n, addr))
        words = []
        for line in ret.splitlines():
            if ":" in line:
                words += [int(x, 16) for x in line.split(":", 1)[1].split()
                          if x.startswith("0x")]
        return words[:n]

    def qom_get(self, prop):
        try:
            return self.cmd("qom-get", path="/machine", property=prop)
        except Exception as e:
            return {"error": str(e)}


def watchdog_snapshot(q, run):
    q.cmd("stop")
    cores = []
    for cpu in q.cmd("query-cpus-fast"):
        index = cpu["cpu-index"]
        regs = q.cmd("human-monitor-command", **{"command-line": "info registers", "cpu-index": index})
        core = {"cpu": index, "registers": regs, "frames": []}
        cores.append(core)
        match = re.search(r"\bX29=([0-9a-fA-F]+)", regs)
        if not match:
            continue
        fp = int(match[1], 16)
        for _ in range(16):
            if fp % 16 or not 0xa00000000 <= fp <= 0xa40000000 - 16:
                break
            pair = q.mem(fp, 4, physical=True)
            if len(pair) != 4:
                break
            core["frames"].append(hex(pair[2] | pair[3] << 32))
            prev = pair[0] | pair[1] << 32
            if prev <= fp:
                break
            fp = prev
    (run / "watchdog.json").write_text(json.dumps(cores, indent=2))
    q.cmd("system_reset")
    q.cmd("cont")


def cmd_run(a):
    probe = getattr(a, "port_probe", None)
    fixtures = Path(a.fixtures) if a.fixtures else None
    run = Path(a.run_dir)
    run.mkdir(parents=True, exist_ok=True)
    snor = run / "snor.bin"
    nand = Path(a.nand) if a.nand else run / "nand.img"
    if fixtures and not a.minimal:
        import shutil
        if not snor.exists():
            shutil.copyfile(fixtures / "snor.bin", snor)
        if not a.nand and not nand.exists():
            shutil.copyfile(fixtures / "nand.img", nand)
    absf = lambda p: Path(p).resolve().as_posix()
    mach = ["nikon-z63"]
    if not a.no_store_prop:
        mach.append("plugin-store=" + absf(a.store))
    if not a.minimal:
        if fixtures:
            if a.style == "default":
                mach += [
                    "snor-user=" + absf(snor),
                    "nand=" + absf(nand),
                    "mcu-image=" + absf(fixtures / "mcu.bi"),
                    "li-image=" + absf(fixtures / "li.bi"),
                    "z9-capture=on",
                    "z9-capture-raw=" + absf(fixtures / "bars.raw"),
                    "rom-page-stub=on", "mcu-camctl-reply=on",
                    "mcu-capture-sync=on", "mcu-rtc=host",
                    "gfx-skip-unmodelled=on", "cfexpress=on",
                    "sio-sink=9:8:7", "service-core-events=on",
                    "imu-mg=0:1000:0", "gpio-input-level=0xffffffff",
                ]
            else:
                mach += [
                    "snor-user=" + absf(snor),
                    "mcu-image=" + absf(fixtures / "mcu.bi"),
                    "nand=" + absf(nand),
                    "li-image=" + absf(fixtures / "li.bi"),
                    "z9-capture-raw=" + absf(fixtures / "bars.raw"),
                    "body-resume=on", "gfx-skip-unmodelled=on",
                    "power-off=continue", "cfexpress=on", "z9-capture=on",
                    "lens=on", "cpu3-entry=0xa07800000",
                    "snor-user-save=on",
                    "mcu-keys=power=on:mode=M:lever=photo",
                ]
    if a.sd_card:
        mach.append("sd-card=on")
    if a.machine_extra:
        mach.append(a.machine_extra)
    cmd = [a.qemu, "-name", "z63fen", "-machine", ",".join(mach),
           "-cpu", "cortex-a53", "-smp", "4,maxcpus=5",
           "-bios", absf(a.bios),
           "-serial", "file:" + absf(run / "serial.log"),
           "-display", "none", "-monitor", "none",
           "-qmp", "tcp:127.0.0.1:%d,server=on,wait=off" % a.port,
           "-action", "shutdown=pause"]
    if a.card:
        throttle = getattr(a, "card_throttle", None)
        if throttle:
            # Real-card speed: the CFexpress slot is served through a throttle
            # group (iops-read,iops-write,bps-read,bps-write) so guest I/O waits
            # like it does on the camera. Values come from LOADTIME.TXT.
            iops_r, iops_w, bps_r, bps_w = throttle
            cmd += ["-object",
                    "throttle-group,id=cardtg,x-iops-read=%d,x-iops-write=%d,"
                    "x-bps-read=%d,x-bps-write=%d" % (iops_r, iops_w, bps_r, bps_w),
                    "-blockdev", "driver=file,filename=%s,node-name=cardfile" % absf(a.card),
                    "-blockdev", "driver=throttle,node-name=cardth,throttle-group=cardtg,file=cardfile",
                    "-device", "nvme,drive=cardth,serial=Z63CF0001,bus=dw-pcie,addr=0"]
        else:
            cmd += ["-drive", "if=none,id=cf,file=%s,format=raw" %
                    absf(a.card),
                    "-device", "nvme,drive=cf,serial=Z63CF0001,"
                    "bus=dw-pcie,addr=0"]
    if getattr(a, "io_profile", None):
        if not a.card:
            raise ValueError("I/O profile requires NVMe")
        cmd[-1] += ",x-io-profile=" + ("2" if a.io_profile == "delay" else "1")
    if a.sd_image:
        cmd += ["-drive", "if=sd,file=%s,format=raw" %
                absf(a.sd_image)]
    if getattr(a, "mttcg", False):
        if getattr(a, "icount", None) is not None:
            raise ValueError("MTTCG cannot use icount")
        cmd += ["-accel", "tcg,thread=multi"]
    if getattr(a, "icount", None) is not None:
        cmd += ["-icount", "shift=%d,sleep=off" % a.icount]
    if probe and probe.gdb_port:
        cmd += ["-gdb", "tcp:127.0.0.1:%d" % probe.gdb_port]
    env = dict(os.environ)
    if os.environ.get("FENESTRA_LLVM_BIN"):
        env["PATH"] = os.environ["FENESTRA_LLVM_BIN"] + ";" + env.get("PATH", "")
    err = open(run / "qemu.err.log", "wb")
    out = open(run / "qemu.out.log", "wb")
    p = subprocess.Popen(cmd, stdout=out, stderr=err, env=env, cwd=str(run))
    result = {"cmd": cmd}
    try:
        q = None
        # A busy host can take >20 s to launch QEMU; the wait is free when
        # QMP answers at once.
        deadline = time.time() + 60
        while time.time() < deadline:
            try:
                q = Qmp(a.port)
                break
            except OSError:
                time.sleep(0.2)
        if q is None:
            raise SystemExit("QMP did not come up")
        t0 = time.time()
        ready = None
        early = probe and probe.early
        start_probe = False
        last_progress = time.monotonic()
        last_ctrl = None
        watchdog = getattr(a, "watchdog", None)
        while time.time() - t0 < a.timeout and p.poll() is None:
            if watchdog:
                ctrl = q.mem(0x401ff000, 7)
                if len(ctrl) == 7 and ctrl != last_ctrl:
                    last_ctrl, last_progress = ctrl, time.monotonic()
                if time.monotonic() - last_progress >= watchdog:
                    result["watchdog"] = True
                    watchdog_snapshot(q, run)
                    break
            v = q.mem(0x401ff000, 8 if early else 1)
            if v and v[0] in (2, 4):
                ready = round(time.time() - t0, 2)
                start_probe = probe and v[0] == 4
                break
            if early and len(v) == 8 and v[0] == 3 and v[2] and v[5] >= 7 and v[1] & (1 << 13):
                start_probe = True
                break
            if getattr(a, "mttcg", False):
                # Interleave short, uneven vCPU pauses with timer delivery.
                q.cmd("stop")
                time.sleep(0.001 * (1 + time.monotonic_ns() % 7))
                q.cmd("cont")
            time.sleep(0.01 if early and v and v[0] else 0.1 if early else 0.5)
        if start_probe:
            result["port_state"] = probe(q, a.timeout, a.settle)
        elif ready is not None and getattr(a, "settle", 0):
            time.sleep(a.settle)
        result["ready_seconds"] = ready
        result["qemu_exited"] = p.poll()
        if start_probe and result["port_state"].get("pass"):
            v = probe.control(q, 40)
        else:
            v = q.mem(0x401ff000, 40)
        result["ctrl"] = [hex(x) for x in v]
        if len(v) >= 40:
            result["phase"] = v[0]
            result["gate"] = hex(v[1])
            result["stage"] = v[5]
            result["result"] = v[6]
            result["drive"] = hex(v[4])
            result["port_state_addr"] = hex((v[3] << 32) | v[2])
            result["diag"] = [hex(x) for x in v[16:32]]
            alias = (v[11] << 32) | v[10]
            if alias and alias != 0x401ff000:
                result["alias_ctrl"] = [hex(x) for x in q.mem(alias, 40)]
            if v[2] and not probe:
                base = (v[3] << 32) | v[2]
                pv = q.mem(base, 64)
                tail = q.mem(base + 0x6b8, 4)
                if len(pv) >= 44:
                    result["port_state"] = {
                        "startup_phase": pv[0],
                        "startup_desired": pv[1],
                        "startup_abnormal": pv[6],
                        "startup_error": pv[8],
                        "journal_status": pv[30],
                        "settings": pv[31],
                        "menu": hex((pv[33] << 32) | pv[32]),
                        "catalog_lock": pv[34],
                        "worker_count": pv[35],
                        "cleanup_claimed": pv[36],
                        "nvm_guard_latched": pv[37],
                        "workers": hex((pv[41] << 32) | pv[40]),
                        "video_lock": pv[42],
                        "video_revision": pv[43],
                    }
                    if len(tail) >= 3:
                        result["port_state"]["r3d_state"] = tail[1]
                        result["port_state"]["maintenance_ticks"] = tail[2]
        result["plugin_store"] = {
            "state": q.qom_get("plugin-store-state"),
            "identity": q.qom_get("plugin-store-identity"),
            "plugin": q.qom_get("plugin-store-plugin"),
        }
        if a.keys and ready is not None:
            for k in a.keys.split(":"):
                q.cmd("qom-set", path="/machine", property="mcu-keys",
                      value=k)
                time.sleep(0.4)
                q.cmd("qom-set", path="/machine", property="mcu-keys",
                      value="")
                time.sleep(a.key_delay)
            v2 = q.mem(0x401ff000, 40)
            after = {"ctrl": [hex(x) for x in v2]}
            if len(v2) >= 40 and v2[2] and not probe:
                base = (v2[3] << 32) | v2[2]
                pv = q.mem(base, 64)
                if len(pv) >= 44:
                    after["port_state"] = {
                        "startup_phase": pv[0],
                        "startup_desired": pv[1],
                        "startup_abnormal": pv[6],
                        "startup_error": pv[8],
                        "journal_status": pv[30],
                        "settings": pv[31],
                        "menu": hex((pv[33] << 32) | pv[32]),
                        "catalog_lock": pv[34],
                        "worker_count": pv[35],
                        "workers": hex((pv[41] << 32) | pv[40]),
                        "maintenance_ticks": q.mem(base + 0x6bc, 1),
                    }
            result["after_keys"] = after
        try:
            q.cmd("quit")
        except Exception:
            pass
        (run / "result.json").write_text(json.dumps(result, indent=1))
        print(json.dumps(result, indent=1))
    finally:
        try:
            p.wait(timeout=5)
        except Exception:
            p.kill()
            p.wait()
        err.close()
        out.close()
    return 0


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("install")
    p.add_argument("--zplugin", required=True)
    p.add_argument("--eg", required=True)
    p.add_argument("--out-eg", required=True)
    p.add_argument("--store", required=True)
    p.add_argument("--model", default="Z6III")
    p.add_argument("--fw-identity", default="0x00020001")
    p.set_defaults(func=cmd_install)
    p = sub.add_parser("check")
    p.add_argument("--store", required=True)
    p.add_argument("--eg", required=True)
    p.add_argument("--fw-identity", default="0x00020001")
    p.set_defaults(func=cmd_check)
    p = sub.add_parser("revert")
    p.add_argument("--store", required=True)
    p.add_argument("--eg", required=True)
    p.add_argument("--out-eg")
    p.set_defaults(func=cmd_revert)
    p = sub.add_parser("card")
    p.add_argument("--out")
    p.add_argument("--sd-out")
    p.add_argument("--boot")
    p.add_argument("--port")
    p.add_argument("--wlm", action="append")
    p.add_argument("--layout", choices=["plugins", "root", "both"],
                   default="plugins")
    p.add_argument("--fs", choices=["mbr-fat32", "exfat", "sd-fat32",
                                    "sd-raw-fat32", "fat16"],
                   default="mbr-fat32")
    p.add_argument("--extra", action="append",
                   help="FENESTRA\\<name>=<path> extra file (e.g. S_236BBD.0=...)")
    p.add_argument("--size-mib", type=int, default=64)
    p.set_defaults(func=cmd_card)
    p = sub.add_parser("run")
    p.add_argument("--qemu", default=os.environ.get("FENESTRA_QEMU"))
    p.add_argument("--bios", required=True)
    p.add_argument("--store", required=True)
    p.add_argument("--card")
    p.add_argument("--sd-image")
    p.add_argument("--sd-card", action="store_true")
    p.add_argument("--fixtures")
    p.add_argument("--nand")
    p.add_argument("--run-dir", required=True)
    p.add_argument("--port", type=int, default=4601)
    p.add_argument("--timeout", type=float, default=90)
    p.add_argument("--settle", type=float, default=0)
    p.add_argument("--icount", type=int)
    p.add_argument("--machine-extra", default="")
    p.add_argument("--minimal", action="store_true")
    p.add_argument("--no-store-prop", action="store_true",
                    help="do not pass plugin-store= (handoff QEMU binary)")
    p.add_argument("--style", choices=["accepted", "default"],
                   default="accepted")
    p.add_argument("--keys", default="",
                   help="post-READY key presses, e.g. menu:right:ok")
    p.add_argument("--key-delay", type=float, default=4.0)
    p.set_defaults(func=cmd_run)
    a = ap.parse_args()
    return a.func(a)


if __name__ == "__main__":
    sys.exit(main())
