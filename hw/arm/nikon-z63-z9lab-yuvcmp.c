// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


/* Object1fb uses a distinct1530 front and15b0 core, not1534/1538. */
/* Functional retention of original YUVCMP parameter/address registers.
 * Never interpret a processing/result register as ordinary configuration. */
uint32_t yuvcmp_config_mask(unsigned off)
{
    if ((off >= 0x8000 && off < 0x8080) ||
        (off >= 0x20000 && off < 0x20080)) {
        switch (off & 0x7f) {
        case 0: case 0x10: return 1;
        case 0x20: case 0x28: return 0x2200000f;
        case 0x30: return 0xf;
        /* +50/+58/+64 are processing results; +70 is a command. */
        default: return 0;
        }
    }
    if (!((off >= 0x9000 && off < 0xa000) ||
          (off >= 0x21000 && off < 0x22000))) { return 0; }
    unsigned reg = off & 0x3ff;
    switch (reg) {
    case 0: case 4: case 0xc: return 3;
    case 8: return 0x7fff;
    }
    if (reg < 0x200) { return 0; }
    reg &= 0xff;
    switch (reg) {
    case 0: return 0x700f;
    case 0x18: case 0x28: return 0x3fffffff;
    case 0x1c: case 0x2c: return 0xffff;
    case 0x20: case 0x30: return 0xffffff;
    case 0x40: return 0xf;
    case 0x44: case 0x4c: return 0x3fff7fff;
    case 0x48: return 0x03ff07ff;
    case 0x64: return 0x003f0003;
    case 0x68: return 0xfff;
    case 0x7c: return 0x3ff;
    }
    if (reg >= 0x80 && reg < 0xc0) { return (reg & 4) ? 0xf : UINT32_MAX; }
    return 0;
}


bool yuvcmp_config_access(NikonZ9State *s, hwaddr addr,
                                 uint64_t *value, unsigned size, bool write)
{
    if (!s->yuvcmp_config_model || addr < 0x15640000 || addr >= 0x15662000) { return false; }
    unsigned off = addr - 0x15640000;
    bool plane = (off >= 0x9000 && off < 0xa000) ||
                 (off >= 0x21000 && off < 0x22000);
    if (s->yuvcmp_channels_model && plane && (off & 0x3ff) == 0x20) {
        /* Original status getter: low2 state, bits4..7 queue occupancy.
         * There are no owned jobs in this empty-channel model. Writes and
         * result/codec registers remain strict rather than inventing data. */
        if (write || size != 4 || !s->bootstrap_fixtures) {
            unknown_access(s, addr, *value, size, write);
        }
        *value = 0; return true;
    }
    uint64_t mask = yuvcmp_config_mask(off);
    if ((off & 3) || !mask) { return false; }
    bool pair = size == 8 && !(off & 7) &&
        (off & 0x3ff) >= 0x280 && (off & 0xff) < 0xc0;
    if (pair) { mask |= (uint64_t)yuvcmp_config_mask(off + 4) << 32; }
    if ((size != 4 && !pair) || !s->bootstrap_fixtures) {
        unknown_access(s, addr, *value, size, write); *value = 0; return true;
    }
    if (!write) {
        *value = s->yuvcmp_config[off / 4];
        if (pair) { *value |= (uint64_t)s->yuvcmp_config[off / 4 + 1] << 32; }
        return true;
    }
    bool plane_start = ((off >= 0x9000 && off < 0xa000) || off >= 0x21000) && !(off & 0x3ff);
    if ((*value & ~mask) || (plane_start && *value &&
        (!s->yuvcmp_channels_model || *value != 1))) {
        unknown_access(s, addr, *value, size, true); return true;
    }
    if (plane_start && s->yuvcmp_channels_model) {
        uint32_t previous = s->yuvcmp_config[off / 4];
        if (*value == 1 && previous != 1) { s->yuvcmp_arms++; }
        if (*value == 0 && previous != 0) { s->yuvcmp_stops++; }
        /* 1 arms the channel. The original getter treats 2 as busy.
         * Arming alone neither transfers a frame nor claims a completion. */
    }
    if (off == 0x8028 || off == 0x20028) {
        s->yuvcmp_config[off / 4] &= ~(uint32_t)*value;
    } else if (off == 0x8010 || off == 0x20010) {
        /* Empty controller reset has no owned work or completion to retire.
         * Keep programmed parameters; hardware retention is unverified. */
        if (*value) { s->yuvcmp_local_resets++; }
        s->yuvcmp_config[off / 4] = 0;
        s->yuvcmp_config[(off + 0x18) / 4] = 0;
        if (*value && s->yuvcmp_channels_model) {
            unsigned base = off == 0x8010 ? 0x9000 : 0x21000;
            for (unsigned i = 0; i < 4; i++) {
                unsigned ch = (base + 0x400 * i) / 4;
                if (s->yuvcmp_config[ch]) { s->yuvcmp_stops++; }
                s->yuvcmp_config[ch] = 0;
            }
        }
    } else {
        s->yuvcmp_config[off / 4] = *value;
        if (pair) { s->yuvcmp_config[off / 4 + 1] = *value >> 32; }
    }
    s->yuvcmp_config_writes++;
    return true;
}
