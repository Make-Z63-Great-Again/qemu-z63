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


def needs_lfn(name):
    """Whether a directory entry needs VFAT LFNs alongside its 8.3 short name."""
    if not (len(name) <= 12 and name.upper() == name and
            all(c in "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-." for c in name)):
        return True
    base, dot, ext = name.partition(".")
    return not (dot and len(base) <= 8 and 1 <= len(ext) <= 3 and
                "." not in ext and base != "." and name not in (".", ".."))


def dir_entry_bytes(name):
    """On-disk size in bytes of one directory entry (LFN chain + 8.3 entry)."""
    n = 1
    if needs_lfn(name):
        # A trailing 0xffff terminator slot is emitted when the UTF-16 length
        # is an exact multiple of 13 characters (26 bytes).
        n += (len(name.encode("utf-16le")) + 25) // 26 + 1
    return 32 * n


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
        out = lfn_entries(name, short) if needs_lfn(name) else b""
        e = bytearray(32)
        e[0:11] = short
        e[11] = attr
        struct.pack_into("<H", e, 20, cluster >> 16)
        struct.pack_into("<H", e, 26, cluster & 0xffff)
        struct.pack_into("<I", e, 28, size)
        return out + bytes(e)

    dir_clusters = {}

    def assign_dirs(tree, key):
        if not key:
            next_c[0] = 3
            fat[2] = 0x0FFFFFFF
            dir_clusters[()] = (2, 1)
            for name, val in tree.items():
                if isinstance(val, dict):
                    assign_dirs(val, (name,))
            return 0
        total = 0
        for name, val in tree.items():
            total += dir_entry_bytes(name)
            if isinstance(val, dict):
                assign_dirs(val, key + (name,))
        need = max(1, (total + SEC - 1) // SEC)
        first = next_c[0]
        for k in range(need):
            c = next_c[0]
            next_c[0] += 1
            fat[c] = (c + 1) if k < need - 1 else 0x0FFFFFFF
        dir_clusters[key] = (first, need)
        return total

    assign_dirs(files, ())

    def emit_dir(tree, key, parent_cluster):
        used = set()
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
        first, need = dir_clusters[key]
        if len(blob) > need * SEC:
            raise ValueError("directory %r needs more clusters" % (key,))
        write_clusters(first, blob)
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

    def mem(self, addr, n):
        ret = self.hmp("x/%dwx %#x" % (n, addr))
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


def cmd_run(a):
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
        cmd += ["-drive", "if=none,id=cf,file=%s,format=raw" %
                absf(a.card),
                "-device", "nvme,drive=cf,serial=Z63CF0001,"
                "bus=dw-pcie,addr=0"]
    if a.sd_image:
        cmd += ["-drive", "if=sd,file=%s,format=raw" %
                absf(a.sd_image)]
    if getattr(a, "icount", None) is not None:
        cmd += ["-icount", "shift=%d,sleep=off" % a.icount]
    env = dict(os.environ)
    if os.environ.get("FENESTRA_LLVM_BIN"):
        env["PATH"] = os.environ["FENESTRA_LLVM_BIN"] + ";" + env.get("PATH", "")
    err = open(run / "qemu.err.log", "wb")
    out = open(run / "qemu.out.log", "wb")
    p = subprocess.Popen(cmd, stdout=out, stderr=err, env=env, cwd=str(run))
    result = {"cmd": cmd}
    try:
        q = None
        deadline = time.time() + 20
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
        while time.time() - t0 < a.timeout and p.poll() is None:
            v = q.mem(0x401ff000, 1)
            if v and v[0] in (2, 4):
                ready = round(time.time() - t0, 2)
                break
            time.sleep(0.5)
        if ready is not None and getattr(a, "settle", 0):
            time.sleep(a.settle)
        result["ready_seconds"] = ready
        result["qemu_exited"] = p.poll()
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
            if v[2]:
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
                        "workers": hex((pv[41] << 40) | pv[40]),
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
            if len(v2) >= 40 and v2[2]:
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
                        "workers": hex((pv[41] << 40) | pv[40]),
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
    p.add_argument("--fs", choices=["mbr-fat32", "sd-fat32", "sd-raw-fat32", "fat16"],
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
