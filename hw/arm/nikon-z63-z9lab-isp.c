// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


/* Original selector40000 always writes mode, sixteen lane pairs and one
 * selected address bank per lane. Optional pointer-selected configuration
 * is retained when absent. Requiring these mandatory writes is a bounded
 * functional admission rule, not a physical reset/submit specification. */
bool secondary150d_ready(NikonZ9State *s)
{
    if (!s->secondary150d_valid[0]) {
        return false;
    }
    for (unsigned lane = 0; lane < 16; lane++) {
        unsigned base = (lane + 2) * 0x100;
        static const unsigned mandatory[] = {0x10, 0x3c, 0x40, 0x48, 0x4c, 0xa8};
        for (unsigned i = 0; i < ARRAY_SIZE(mandatory); i++) {
            if (!s->secondary150d_valid[(base + mandatory[i]) / 4]) {
                return false;
            }
        }
        if (lane || (s->config150d_words[1][(base + 0x10) / 4] & 1)) {
            if (!s->secondary150d_valid[(base + 0x14) / 4] ||
                !s->secondary150d_valid[(base + 0x44) / 4]) {
                return false;
            }
        }
        if (lane != 6 && lane != 7 && lane != 11 && lane != 12 && lane < 14 &&
            !s->secondary150d_valid[(base + 0x20) / 4]) {
            return false;
        }
        unsigned address = base +
            ((s->config150d_words[1][(base + 0x3c) / 4] & 1) ? 0x70 : 0x50);
        if (!s->secondary150d_valid[address / 4] || !s->secondary150d_valid[(address + 4) / 4]) {
            return false;
        }
        if (lane >= 13) {
            for (unsigned delta = 8; delta <= 24; delta += 8) {
                if (!s->secondary150d_valid[(address + delta) / 4]) {
                    return false;
                }
            }
        }
    }
    return true;
}


/* ZR's 1548d000 layout matches the DesignWare MIPI DSI host. Native
 * 402e4374 writes payload then header and waits for +74 bits0/2, followed
 * by +b0 stop states. This explicit lab transmitter consumes complete
 * bounded write packets; it never answers reads or creates scanout/IRQ.
 * Reference: Linux drivers/gpu/drm/bridge/synopsys/dw-mipi-dsi.c;
 * ST RM0386 table135 and ISR1 GPTXE: payload underflow corrupts the
 * packet instead of waiting forever. Discard that packet, preserve its
 * actual bytes in the log, and expose GPTXE in QOM diagnostics. No
 * guessed data is sent to the panel and late data cannot repair it.
 * Packet service and PHY transitions are immediate functional assumptions;
 * subsequent packets can be serviced, but only reset clears the diagnostic.
 * Nikon-specific error-register mapping/clear semantics remain unmodeled. */
bool zr_dsi_enabled(NikonZ9State *s)
{
    return s->zr_dsi_command_model && s->bootstrap_fixtures &&
           s->engine1548_config_model &&
           object_dynamic_cast(OBJECT(s), MACHINE_TYPE_NAME("nikon-zr-lab"));
}


uint32_t *engine1548_field_word(NikonZ9State *s, hwaddr addr,
                                      unsigned size, uint32_t *mask)
{
    /* ZR 402b7974/79bc and 402b79f4: shared output parameters and one
     * configuration bit under the already modeled e100 setup hold.
     * Retention only; these words create no pixels or display events. */
    if (s->engine1548_config_model && s->bootstrap_fixtures && size == 4 &&
        object_dynamic_cast(OBJECT(s), MACHINE_TYPE_NAME("nikon-zr-lab"))) {
        switch (addr) {
        case 0x1548e000: *mask = 0x101; return &s->zr_display_shared_config[0];
        case 0x1548e008: *mask = 0xffff00ff; return &s->zr_display_shared_config[1];
        case 0x1548e300: *mask = 1; return &s->zr_display_shared_config[2];
        /* ZR 402b7aac/7ad0 and 402b7af0/7b40: ordinary setters
         * and getters, with no update-completion polling. */
        case 0x1548e104: *mask = 1; return &s->zr_display_shared_config[3];
        case 0x1548e200: *mask = 0x03330033; return &s->zr_display_shared_config[4];
        default: break;
        }
        /* ZR 402b6a34/6b30, 402b6bc8/6cd8 and 402b6da8/6f84:
         * exact packed output configuration and geometry words. Byte
         * setters OR full bytes even where getters narrow boolean bits.
         * d100 bit8 stays retained: no invented update completion. */
        uint32_t allowed = 0;
        if (zr_dsi_enabled(s) && (addr == 0x1548d06c || addr == 0x1548d070)) {
            return NULL; /* rejected FIFO/packet writes cannot fall back to retention */
        }
        switch (addr) {
        case 0x1548d004: case 0x1548d0a0: allowed = 1; break;
        case 0x1548d008: allowed = 0xffff; break;
        case 0x1548d0a4: allowed = 0xff03; break;
        case 0x1548d0c8: allowed = UINT32_MAX; break;
        case 0x1548d00c: allowed = 3; break;
        case 0x1548d010: allowed = 0xff0f; break;
        case 0x1548d014: allowed = 0xfff; break;
        case 0x1548d018: allowed = 0xff00ff; break;
        case 0x1548d090: allowed = 0xff1fff; break;
        case 0x1548d094: allowed = 1; break;
        case 0x1548d0f0: allowed = 0xff0301; break;
        case 0x1548d038: allowed = 0xffffff03; break;
        case 0x1548d03c: case 0x1548d060: allowed = 0x3fff; break;
        case 0x1548d040: case 0x1548d044: allowed = 0x1fff; break;
        case 0x1548d048: case 0x1548d04c: allowed = 0xfff; break;
        case 0x1548d050: allowed = 0x7fff; break;
        case 0x1548d054: case 0x1548d058: case 0x1548d05c: allowed = 0x3ff; break;
        case 0x1548d100: allowed = 0xffffff; break;
        /* ZR 402b70d8/71dc and 402b72f4/739c: optional byte/bit
         * parameters, including full-byte OR setters. No status words. */
        case 0x1548d02c: case 0x1548d034: allowed = 0xff; break;
        case 0x1548d068: allowed = 0x7ffff00; break;
        case 0x1548d06c: allowed = 0xffffff; break;
        case 0x1548d070: allowed = UINT32_MAX; break;
        /* ZR 402b7424/7570 pack/query output coefficients. d0a8/d0b0
         * are command/status and deliberately remain outside retention. */
        case 0x1548d098: allowed = 0x03ff03ff; break;
        case 0x1548d09c: allowed = 0x00ff00ff; break;
        case 0x1548d0ac: allowed = 0xf; break;
        case 0x1548d400: allowed = 0x3fff3f3f; break;
        case 0x1548d404: allowed = 0x3f3f3f3f; break;
        case 0x1548d408: allowed = 0x3f; break;
        case 0x1548d410: allowed = 0x1f010f; break;
        default: break;
        }
        if (allowed) {
            *mask = allowed;
            return &s->zr_display_output_config[(addr - 0x1548d000) / 4];
        }
    }
    /* Original 402abe5c/402ac0dc pack/unpack these exact parameters.
     * 402ae444/48c/4b8 control bank setup. No command/status word is RW. */
    if (!s->engine1548_config_model || !s->bootstrap_fixtures || size != 4 ||
        (addr & 3) || addr < 0x15480000 || addr >= 0x15488000) {
        return NULL;
    }
    unsigned unit = (addr - 0x15480000) / 0x4000;
    unsigned off = (addr - 0x15480000) % 0x4000;
    /* Original 402ab478 / 402ab5b4 direct source record. Retention only;
     * validation remains in 402b0c18. Getter narrows +268 to bit0 even
     * though the original setter writes a complete byte. */
    static const unsigned direct_offsets[] = {
        0x200, 0x204, 0x208, 0x250, 0x254, 0x800, 0x804, 0x268, 0x270, 0x274,
    };
    static const uint32_t direct_masks[] = {
        0x331f, 0xff7f0, 0x3fffffff, 0xffff, 0xffff,
        0x3fffffff, 0x101, 0xff, 0xffff, 0xffff,
    };
    for (unsigned i = 0; i < ARRAY_SIZE(direct_offsets); i++) {
        if (off == direct_offsets[i]) {
            *mask = direct_masks[i];
            return &s->engine1548_direct_fields[unit][i];
        }
    }
    /* 402ab790/402ab840: ratio/phase record; 402b0d0c validates
     * the original byte ratios before the setter narrows their fields. */
    if (off >= 0x400 && off <= 0x40c) {
        static const uint32_t masks[] = { 1, 0x1f001f1f, 0x1f001f1f, 0x3f3f };
        unsigned index = (off - 0x400) / 4;
        *mask = masks[index];
        return &s->engine1548_direct_ratio[unit][index];
    }
    /* 402ab218 writes two complete bytes; 402ab234 reads only bit0
     * of each. Retain the asymmetry instead of narrowing the setter. */
    if (off == 0x540) {
        *mask = 0xffff;
        return &s->engine1548_direct_pair[unit];
    }
    /* 402ac5d8/402ac6fc: validated 32-byte layout record. Parameters
     * only; 402ac798/7ac retain a one-bit setting at +1620. */
    if (off >= 0x1600 && off <= 0x1618) {
        static const uint32_t masks[] = {
            0x3fffffff, 0x3fffffff, 0x3fffffff, 0x003f003f,
            0xffff3fff, 0x00070007, 0x03ffffff,
        };
        unsigned index = (off - 0x1600) / 4;
        *mask = masks[index];
        return &s->engine1548_layout[unit][index];
    }
    if (off == 0x1620) {
        *mask = 1;
        return &s->engine1548_layout[unit][7];
    }
    /* 402ac980/c9d8: 64 pairs of 16/14-bit fields. The getter bounds
     * the index; the setter only truncates to one byte, so index 64
     * reaches +1b00 below. Do not invent a hardware index validation. */
    if (off >= 0x1a00 && off <= 0x1afc) {
        *mask = 0x3fffffff;
        return &s->engine1548_points[unit][(off - 0x1a00) / 4];
    }
    switch (off) {
    /* Original optional source disable 402aba7c reads/modifies +470;
     * 402aba9c queries bit0 and selector bits10..8. Inactive initial
     * state, retention only: no extra source fetch or completion. */
    case 0x470: *mask = 0x701; return &s->engine1548_overlay_control[unit];
    /* Original 402ab68c / 402ab714 pack/query this six-word record. */
    case 0x410: *mask = 0xffff0; return &s->engine1548_aux_parameters[unit][0];
    case 0x418: *mask = 0xff01ff; return &s->engine1548_aux_parameters[unit][1];
    case 0x41c: *mask = 0xff00ff; return &s->engine1548_aux_parameters[unit][2];
    case 0x42c: *mask = UINT32_MAX; return &s->engine1548_aux_parameters[unit][3];
    case 0x430: *mask = UINT32_MAX; return &s->engine1548_aux_parameters[unit][4];
    case 0x434: *mask = 0xffff; return &s->engine1548_aux_parameters[unit][5];
    case 0x1b00: *mask = 0x3fffffff; return &s->engine1548_geometry[unit][0];
    case 0x1b04: *mask = 0x003f003f; return &s->engine1548_geometry[unit][1];
    case 0x1b08: *mask = 0x00ffffff; return &s->engine1548_geometry[unit][2];
    case 0x1b10: *mask = UINT32_MAX; return &s->engine1548_geometry[unit][3];
    case 0x1b20: *mask = UINT32_MAX; return &s->engine1548_geometry[unit][4];
    case 0x1b24: *mask = UINT32_MAX; return &s->engine1548_geometry[unit][5];
    }
    /* Native 402ad108/402ad464, ten parameter entries per lane.
     * Configuration only: no memory fetch, compositing or bank activation. */
    if ((off >= 0x2400 && off <= 0x2690) ||
        (off >= 0x3400 && off <= 0x3690)) {
        unsigned lane = off >= 0x3000;
        unsigned field = (off & 0xfff) - 0x400;
        if (field <= 0x24) {
            *mask = UINT32_MAX; /* size and preserved high two flags */
        } else if ((field >= 0x80 && field <= 0xc4) ||
                   (field >= 0x100 && field <= 0x14c)) {
            *mask = (field & 4) ? 0xf : UINT32_MAX;
        } else if ((field >= 0x180 && field <= 0x1a4) ||
                   (field >= 0x1c0 && field <= 0x1e4)) {
            *mask = 0xffff;
        } else if (field >= 0x200 && field <= 0x224) {
            *mask = 0x3fffffff;
        } else if (field == 0x240 || field == 0x244 || field == 0x280) {
            *mask = 0x3ff;
        } else if (field >= 0x260 && field <= 0x270) {
            /* 402ad610/402ad748: paired entries, two 6-bit values each. */
            *mask = 0x3f3f3f3f;
        } else if (field == 0x290) {
            /* Setter passes two bytes, getter reads only bits 0 and 8. */
            *mask = 0xffff;
        } else {
            /* Address slots +2440/+3440 are handled separately below. */
            goto not_layer_field;
        }
        return &s->engine1548_layer_fields[unit][lane][field / 4];
    }
not_layer_field:
    /* Remaining branches of 402aadc0/402ab01c: selector 1 has 14/12-bit
     * modes; selectors 2/4 pack three low bytes into one word per row. */
    if ((off >= 0x528 && off <= 0x53c) || (off >= 0x548 && off <= 0x55c) ||
        (off >= 0x2864 && off <= 0x286c) || (off >= 0x3864 && off <= 0x386c)) {
        unsigned index;
        if (off < 0x1000) {
            bool twelve = off >= 0x548;
            index = (twelve ? 6 : 0) + (off - (twelve ? 0x548 : 0x528)) / 4;
            *mask = twelve ? 0xfff : 0x3fff;
            if (!(index & 1)) {
                *mask |= *mask << 16;
            }
        } else {
            index = 12 + (off >= 0x3000 ? 3 : 0) + ((off & 0xfff) - 0x864) / 4;
            *mask = 0xffffff;
        }
        return &s->engine1548_small_triplets[unit][index];
    }
    /* 402adad0/dbb0 ratio record, 402adc5c/c88 byte flag, and
     * 402ada40/a74 two one-bit controls. No scaling is executed. */
    if ((off >= 0x2810 && off <= 0x281c) || (off >= 0x3810 && off <= 0x381c) ||
        off == 0x2870 || off == 0x3870 || off == 0x28a0 || off == 0x38a0) {
        unsigned lane = off >= 0x3000;
        unsigned field = off & 0xfff;
        static const uint32_t masks[6] = {1, 0x1f001f1f, 0x1f001f1f, 0x3f3f, 0xff, 0x110};
        field = field == 0x870 ? 4 : field == 0x8a0 ? 5 : (field - 0x810) / 4;
        *mask = masks[field];
        return &s->engine1548_ratio_fields[unit][lane][field];
    }
    /* Original 402ab258 / 402ab354: two direct addresses and the first
     * four slots of each indexed table. This is a bounded retention model,
     * not a claim that the physical device has only four slots. */
    if (off == 0x210 || off == 0x214 || off == 0x230 || off == 0x234 ||
        (off >= 0x2440 && off <= 0x245c) ||
        (off >= 0x3440 && off <= 0x345c)) {
        unsigned entry = off < 0x1000 ? (off >= 0x230) :
                         2 + (off >= 0x3000 ? 4 : 0) + ((off & 0xff) - 0x40) / 8;
        unsigned high = !!(off & 4);
        *mask = high ? 0xf : UINT32_MAX;
        return &s->engine1548_addresses[unit][entry][high];
    }
    /* Original 402ad848 / 402ad968: two distinct 26-byte parameter
     * records. +220c/+320c are holes, not part of this four-word set. */
    if ((off >= 0x2200 && off <= 0x2210) ||
        (off >= 0x3200 && off <= 0x3210)) {
        unsigned lane = off >= 0x3000;
        unsigned field = off & 0xff;
        static const uint32_t masks[4] = {
            0xff7f0f37, 0x3fffffff, 0x3fffffff, 0x03030303,
        };
        if (field == 0xc) {
            return NULL;
        }
        field = field == 0x10 ? 3 : field / 4;
        *mask = masks[field];
        return &s->engine1548_pair_parameters[unit][lane][field];
    }
    switch (off) {
    /* 402aac14/60 byte fields and 402aad24/70 bit0 fields, selectors
     * 1/2/4. Separate from command/status; configuration has no event. */
    case 0x560: *mask = 0xff; return &s->engine1548_subunit_fields[unit][0];
    case 0x2890: *mask = 0xff; return &s->engine1548_subunit_fields[unit][1];
    case 0x3890: *mask = 0xff; return &s->engine1548_subunit_fields[unit][2];
    case 0x520: *mask = 1; return &s->engine1548_subunit_fields[unit][3];
    case 0x2860: *mask = 1; return &s->engine1548_subunit_fields[unit][4];
    case 0x3860: *mask = 1; return &s->engine1548_subunit_fields[unit][5];
    case 0x1400: case 0x15c0: *mask = 0x030100ff; break;
    case 0x1204: case 0x1284: *mask = 0x3fff1fff; break;
    case 0x1208: case 0x1288: *mask = 0xff00; break;
    case 0x1300: case 0x1380: *mask = 0x11111; break;
    case 0x1304: case 0x1384: case 0x1330: case 0x13b0:
    case 0x15c4: case 0x15c8: *mask = 1; break;
    case 0x1308: case 0x1388: *mask = 0xbfff3fff; break;
    case 0x130c: case 0x138c: case 0x1318: case 0x1398:
    case 0x132c: case 0x13ac: *mask = 0xffff; break;
    case 0x1310: case 0x1390: *mask = 0x103ff; break;
    case 0x1314: case 0x1394: case 0x131c: case 0x139c: *mask = 0x3ff; break;
    case 0x1320: case 0x13a0: case 0x1324: case 0x13a4:
    case 0x1338: case 0x13b8: *mask = 0xff; break;
    case 0x1328: case 0x13a8: *mask = 0x3fff; break;
    case 0x15d0: case 0x15d4: *mask = UINT32_MAX; break;
    /* 402acc28 packs the next parameter group. The nearby 402ace28
     * is NOT read-only: its latter half writes several coefficient words. */
    case 0x14f0: *mask = 0x333333; break;
    case 0x14f4: *mask = 0x3fffff; break;
    case 0x14f8: *mask = 0x130131; break;
    case 0x155c: *mask = 0x33; break;
    case 0x1590: *mask = 0xff; break;
    case 0x159c: case 0x1424: *mask = 0xffff; break;
    /* 402ae404 stores two full bytes; 402ae420 queries each byte's bit 0. */
    case 0x1530: *mask = 0xffff; break;
    /* 402ac418/440, 402ac494/4b4 and 402acae0/b88 parameter accessors. */
    case 0x1480: *mask = 0x3333; break;
    case 0x148c: *mask = 0xff; break;
    /* 402aadc0 / 402ab01c, selectors 8/16: three halfword triplets.
     * Modes 0/3 store 10-bit fields; mode 1 stores 14-bit fields.
     * The native getter accepts 0/1, not the mode-3 setter alias. */
    case 0x1490: case 0x1498: case 0x14a0: *mask = 0x03ff03ff; break;
    case 0x1494: case 0x149c: case 0x14a4: *mask = 0x3ff; break;
    case 0x1510: case 0x1518: case 0x1520: *mask = 0x3fff3fff; break;
    case 0x1514: case 0x151c: case 0x1524: *mask = 0x3fff; break;
    case 0x14b0: case 0x14b4: case 0x14b8: *mask = 0x1ffff; break;
    case 0x14c0: case 0x14d0: case 0x14e0: *mask = UINT32_MAX; break;
    case 0x14c8: case 0x14d8: *mask = 0xffff; break;
    case 0x14cc: case 0x14dc: *mask = 0x3fff3fff; break;
    case 0x1420: case 0x1500: case 0x1504: case 0x1550: case 0x1554:
    case 0x1560: case 0x1564: case 0x1568: case 0x156c:
    case 0x1570: case 0x1574: case 0x1578: case 0x157c:
    case 0x1580: case 0x1584: case 0x1588: case 0x158c:
    case 0x1598: *mask = UINT32_MAX; break;
    /* Native 402b0968/998 field setter/query; 402b0908/938 mask word. */
    case 0x120c: case 0x128c: *mask = 3; break;
    case 0x1210: case 0x1290: *mask = UINT32_MAX; break;
    default: return NULL;
    }
    return &s->engine1548_fields[unit][(off - 0x1000) / 4];
}


uint32_t *engine1548_control_word(NikonZ9State *s, hwaddr addr, unsigned size)
{
    if (!s->engine1548_control_model || size != 4) {
        return NULL;
    }
    switch (addr) {
    case 0x15480100: return &s->engine1548_direct_control[0];
    case 0x15484100: return &s->engine1548_direct_control[1];
    case 0x15481200: return &s->engine1548_control[0][0];
    case 0x15481280: return &s->engine1548_control[0][1];
    case 0x15485200: return &s->engine1548_control[1][0];
    case 0x15485280: return &s->engine1548_control[1][1];
    case 0x15482100: return &s->engine1548_subunit_control[0][0];
    case 0x15483100: return &s->engine1548_subunit_control[0][1];
    case 0x15486100: return &s->engine1548_subunit_control[1][0];
    case 0x15487100: return &s->engine1548_subunit_control[1][1];
    default: return NULL;
    }
}


/* First native display: unit1/channel0/layer0, INTID64. This functional
 * source fetch deliberately omits scaling, extra layers and physical panel
 * timing. Frame-end bit16 is paired with an actual bounded source read and
 * software conversion; an incomplete descriptor emits only vsync bit0. */
void engine1548_scanout_irq_update(NikonZ9State *s)
{
    if (s->engine1548_irq) {
        qemu_set_irq(s->engine1548_irq, s->engine1548_scanout_model &&
                     (s->engine1548_pending[1][0] &
                      s->engine1548_fields[1][0x210 / 4]));
    }
}


bool engine1548_scanout_active(NikonZ9State *s)
{
    return s->engine1548_scanout_model && s->bootstrap_fixtures &&
           s->engine1548_config_model && s->engine1548_control_model &&
           (s->engine1548_control[1][0] & 3) == 3;
}


void engine1548_scanout_update(NikonZ9State *s)
{
    if (!s->engine1548_scanout_timer) {
        return;
    }
    if (!engine1548_scanout_active(s)) {
        timer_del(s->engine1548_scanout_timer);
    } else if (!timer_pending(s->engine1548_scanout_timer)) {
        timer_mod(s->engine1548_scanout_timer,
                  qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 33333333);
    }
    engine1548_scanout_irq_update(s);
}


bool engine1548_scanout_fetch(NikonZ9State *s)
{
    uint32_t *l = s->engine1548_layer_fields[1][0];
    unsigned width = l[0] & 0x7fff, height = (l[0] >> 16) & 0x7fff;
    uint64_t color = s->engine1548_addresses[1][2][0] |
                     (uint64_t)s->engine1548_addresses[1][2][1] << 32;
    uint64_t alpha = l[0x100 / 4] | (uint64_t)l[0x104 / 4] << 32;
    uint64_t count = (uint64_t)width * height;
    if (!s->engine1548_console || !width || !height || (width & 1) ||
        width > 8192 || height > 8192 || count * 3 > 16 * MiB ||
        l[0x240 / 4] != 1 || l[0x200 / 4] ||
        l[0x180 / 4] != width * 2 || l[0x1c0 / 4] != width ||
        color >> 34 != 3 || alpha >> 34 != 3) {
        return false;
    }
    color -= UINT64_C(0x400000000);
    alpha -= UINT64_C(0x400000000);
    if (color < UINT64_C(0xa00000000) || color + count * 2 > alpha ||
        alpha < UINT64_C(0xa00000000) || alpha + count > UINT64_C(0xa00000000) + s->ram_size) {
        return false;
    }
    g_autofree uint8_t *yyuv = g_malloc(count * 2);
    g_autofree uint8_t *aa = g_malloc(count);
    if (address_space_read(&address_space_memory, color, MEMTXATTRS_UNSPECIFIED,
                           yyuv, count * 2) != MEMTX_OK ||
        address_space_read(&address_space_memory, alpha, MEMTXATTRS_UNSPECIFIED,
                           aa, count) != MEMTX_OK) {
        return false;
    }
    /* Native244: direct format4, two1024-byte strides,1024x682 source,
     * E-addresses matching the RAW model's IMPRSZ B1 ring. Direct input
     * sits behind the original YYUV+A graphics layer. Functional NV12
     * interpretation; no scaler, physical color pipeline or timing claim. */
    g_autofree uint8_t *video = NULL;
    uint64_t video_y = 0, video_uv = 0;
    uint32_t *direct = s->engine1548_direct_fields[1];
    unsigned video_stride = direct[3];
    bool video_nv16 = (direct[0] & 31) == 0;
    unsigned video_width = direct[2] & 0xffff;
    unsigned video_height = (direct[2] >> 16) & 0x3fff;
    /* Z9 402ab478 / ZR 402b38bc pack the two descriptor halfwords
     * at +1a/+1c into +800. Native ZR292 supplies 1200x800 at (40,0)
     * behind a 1280x800 graphics plane. Functional destination placement;
     * no scaling, crop/flip modes or physical-panel claim. */
    unsigned video_left = direct[5] & 0xffff;
    unsigned video_top = (direct[5] >> 16) & 0x3fff;
    /* Native402aa528 independently selects direct input (bit0), layer0
     * (bit1) and layer1 (bit2). MENU transitions stop an optional layer
     * without stopping direct input. A layer's state is not a prerequisite
     * for reading the separately enabled NV12 source. */
    if (s->raw_pipeline_model && (s->engine1548_direct_control[1] & 3) == 3 &&
        ((direct[0] & 31) == 4 || video_nv16) && video_width && video_height &&
        !((video_width | video_height) & 1) && !direct[6] &&
        video_left <= width && video_width <= width - video_left &&
        video_top <= height && video_height <= height - video_top &&
        video_stride >= video_width && video_stride <= 8192 && direct[4] == video_stride) {
        video_y = s->engine1548_addresses[1][0][0] |
                  (uint64_t)s->engine1548_addresses[1][0][1] << 32;
        video_uv = s->engine1548_addresses[1][1][0] |
                   (uint64_t)s->engine1548_addresses[1][1][1] << 32;
        size_t n = (size_t)video_stride * video_height;
        if (video_y >> 34 == 3 && video_uv >> 34 == 3 && n <= 16 * MiB) {
            video_y -= UINT64_C(0x400000000);
            video_uv -= UINT64_C(0x400000000);
            size_t uv_bytes = video_nv16 ? n : n / 2;
            if (dma_ram_range(s, video_y, n) && dma_ram_range(s, video_uv, uv_bytes) &&
                !graphics_spans_overlap(video_y, n, video_uv, uv_bytes)) {
                video = g_malloc(n + uv_bytes);
                if (address_space_read(&address_space_memory, video_y, MEMTXATTRS_UNSPECIFIED, video, n) != MEMTX_OK ||
                    address_space_read(&address_space_memory, video_uv, MEMTXATTRS_UNSPECIFIED, video + n, uv_bytes) != MEMTX_OK) {
                    g_clear_pointer(&video, g_free);
                }
            }
        }
    }
    int matrix[9];
    for (unsigned row = 0; row < 3; row++) {
        uint32_t word = s->engine1548_small_triplets[1][12 + row];
        for (unsigned col = 0; col < 3; col++) {
            matrix[row * 3 + col] = (int8_t)(word >> (col * 8));
        }
    }
    if (s->engine1548_scanout_width != width || s->engine1548_scanout_height != height) {
        qemu_console_resize(s->engine1548_console, width, height);
    }
    DisplaySurface *surface = qemu_console_surface(s->engine1548_console);
    for (unsigned y = 0; y < height; y++) {
        uint32_t *out = (uint32_t *)(surface_data(surface) + y * surface_stride(surface));
        for (unsigned x = 0; x < width; x++) {
            const uint8_t *pair = yyuv + ((uint64_t)y * width + (x & ~1U)) * 2;
            int input[3] = { pair[x & 1], pair[2] - 128, pair[3] - 128 };
            uint32_t pixel = 0xff000000;
            int background[3] = {0};
            if (video && x >= video_left && x - video_left < video_width &&
                y >= video_top && y - video_top < video_height) {
                unsigned vx = x - video_left, vy_row = y - video_top;
                size_t at = (size_t)video_stride * video_height +
                            (video_nv16 ? vy_row : vy_row / 2) * video_stride + (vx & ~1U);
                int vy = video[(size_t)vy_row * video_stride + vx];
                int vu = video[at] - 128, vv = video[at + 1] - 128;
                background[0] = CLAMP(vy + ((359 * vv + 128) >> 8), 0, 255);
                background[1] = CLAMP(vy - ((88 * vu + 183 * vv + 128) >> 8), 0, 255);
                background[2] = CLAMP(vy + ((454 * vu + 128) >> 8), 0, 255);
            }
            for (unsigned row = 0; row < 3; row++) {
                int sum = matrix[row * 3] * input[0] +
                          matrix[row * 3 + 1] * input[1] +
                          matrix[row * 3 + 2] * input[2];
                int value = CLAMP((sum + 32) >> 6, 0, 255);
                unsigned a = aa[(uint64_t)y * width + x];
                value = (value * a + background[row] * (255 - a) + 127) / 255;
                pixel |= value << (16 - row * 8);
            }
            out[x] = pixel;
        }
    }
    s->engine1548_scanout_color = color;
    s->engine1548_scanout_alpha = alpha;
    s->engine1548_scanout_width = width;
    s->engine1548_scanout_height = height;
    s->engine1548_scanout_frames++;
    s->engine1548_last_frame_has_video = video != NULL;
    if (video) {
        s->engine1548_video_frames++;
        s->engine1548_video_y = video_y;
        s->engine1548_video_uv = video_uv;
    }
    s->engine1548_layer_request[1][0] = 0;
    dpy_gfx_update(s->engine1548_console, 0, 0, width, height);
    return true;
}


void engine1548_scanout_tick(void *opaque)
{
    NikonZ9State *s = opaque;
    if (!engine1548_scanout_active(s)) {
        return;
    }
    s->engine1548_scanout_ticks++;
    s->engine1548_pending[1][0] |= 1; /* functional period boundary */
    if (engine1548_scanout_fetch(s)) {
        s->engine1548_pending[1][0] |= 0x10000;
    }
    engine1548_scanout_irq_update(s);
    timer_mod(s->engine1548_scanout_timer,
              qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 33333333);
}


void engine1548_console_update(void *opaque)
{
    /* QMP screendump/host refresh never creates a frame or interrupt. */
}


const GraphicHwOps engine1548_console_ops = {
    .gfx_update = engine1548_console_update,
};


bool engine1548_control_write(NikonZ9State *s, hwaddr addr,
                                     uint64_t value, unsigned size)
{
    uint32_t *control = engine1548_control_word(s, addr, size);
    if (!control) {
        return false;
    }
    uint32_t command = value & 3, flags = value & 0x110;
    /* +100/+2100/+3100 use literal 1/2/0 in the original start/stop/clear
     * routines (402aa5d4/5e4, 402aa6f8/708, 402aa804/810). Unlike
     * +1200/+1280, no flag bits are written by these subunit paths. */
    bool subunit = (addr & 0x3fff) == 0x100 ||
                   (addr & 0x3fff) == 0x2100 ||
                   (addr & 0x3fff) == 0x3100;
    /* 402aa528 starts; 402aa658 stops; 402aa770 clears. 402aa884
     * recognizes low bits 3 as active, and 402ae4b8 requires 2 for
     * stopped bank switching. Immediate transitions with no input are
     * functional assumptions. No DMA, frame or IRQ is generated. */
    if ((value & ~(subunit ? UINT64_C(3) : UINT64_C(0x113))) || command == 3 ||
        (command == 1 && (*control & 3) == 3) ||
        (command != 1 && flags != (*control & 0x110))) {
        unknown_access(s, addr, value, size, true);
        return true;
    }
    if (command == 1) {
        *control = flags | 3;
        s->engine1548_starts++;
    } else if (command == 2) {
        *control = flags | 2;
        s->engine1548_stops++;
    } else {
        *control = flags;
        s->engine1548_clears++;
    }
    fprintf(stderr, "Z9_1548_CONTROL cpu=%d pc=%" PRIx64 " addr=%" HWADDR_PRIx
            " command=%" PRIx64 " state=%x; scanout_model=%d\n",
            current_cpu ? current_cpu->cpu_index : -1,
            current_cpu ? ARM_CPU(current_cpu)->env.pc : 0, addr, value, *control,
            s->engine1548_scanout_model);
    if (!subunit) {
        engine1548_scanout_update(s);
    }
    return true;
}


uint32_t *engine1548_coefficient_word(NikonZ9State *s, hwaddr addr,
                                            unsigned size, uint32_t *mask)
{
    /* 402adde4, 402adf04, 402ae094/134/2cc write packed table coefficients.
     * Descriptor +0x18 selects a distinct 15c8 aperture. Only proved table
     * words are retained; holes and unrelated SRAM accesses stay unknown. */
    static const struct { unsigned start, count, bits; } tables[] = {
        { 0x0000, 33, 14 }, { 0x0200, 31, 12 },
        /* Z9 402adcb8/402add68 and ZR 402b60fc/402b61ac are identical.
         * Configuration retention only; these tables do not process pixels. */
        { 0x0300, 33, 14 }, { 0x0500, 31, 13 },
        { 0x1000, 33, 11 }, { 0x1080, 33, 11 }, { 0x1100, 33, 11 },
        { 0x1400, 33, 11 }, { 0x1480, 33, 11 },
        { 0x2800, 33, 13 }, { 0x29c0, 31, 10 },
        { 0x3800, 33, 13 }, { 0x39c0, 31, 10 },
    };
    if (!s->engine1548_config_model || !s->bootstrap_fixtures || size != 4 ||
        (addr & 3) || addr < 0x15c80000 || addr >= 0x15c88000) {
        return NULL;
    }
    unsigned unit = (addr - 0x15c80000) / 0x4000;
    unsigned off = (addr - 0x15c80000) % 0x4000;
    /* 402ae1d4/402ae288 copy raw words to lane+2000/3000 and
     * alternate bank+400. Four functional 0x400-byte windows; their
     * hardware capacity and effect on pixels are not established. */
    if ((off >= 0x2000 && off < 0x2800) || (off >= 0x3000 && off < 0x3800)) {
        *mask = UINT32_MAX;
        return &s->engine1548_coefficients[unit][off / 4];
    }
    for (unsigned i = 0; i < ARRAY_SIZE(tables); i++) {
        unsigned last = tables[i].start + (tables[i].count / 2) * 4;
        if (off >= tables[i].start && off <= last) {
            *mask = (1U << tables[i].bits) - 1;
            if (off != last) {
                *mask |= *mask << 16;
            }
            return &s->engine1548_coefficients[unit][off / 4];
        }
    }
    return NULL;
}


uint32_t *engine1548_pending_word(NikonZ9State *s, hwaddr addr,
                                        unsigned size)
{
    /* Original 402b0aa4 reads pending and writes it back before callback.
     * W1C is the functional interpretation. No producer exists yet: masks
     * and clears cannot create pending events or assert a GIC input. */
    if (!s->engine1548_config_model || !s->bootstrap_fixtures || size != 4) {
        return NULL;
    }
    switch (addr) {
    case 0x15481214: return &s->engine1548_pending[0][0];
    case 0x15481294: return &s->engine1548_pending[0][1];
    case 0x15485214: return &s->engine1548_pending[1][0];
    case 0x15485294: return &s->engine1548_pending[1][1];
    default: return NULL;
    }
}


uint32_t *engine1548_output_word(NikonZ9State *s, hwaddr addr,
                                       unsigned size, uint32_t *mask)
{
    /* Native 402af300/6f8 flags, 402af398/790 controls,
     * 402af48c/884 ten groups of fifteen 7-bit coefficients. */
    if (!s->engine1548_config_model || !s->bootstrap_fixtures || size != 4 ||
        (addr & 3) || addr < 0x15491000 || addr >= 0x15492500) {
        return NULL;
    }
    unsigned unit = (addr - 0x15491000) / 0x1000;
    unsigned off = (addr - 0x15491000) % 0x1000;
    switch (off) {
    case 0x200: *mask = 0x10101; break;
    case 0x300: *mask = 7; break;
    case 0x304: *mask = 3; break;
    case 0x308: *mask = 0x11; break;
    default:
        if (off < 0x400 || off >= 0x4a0) {
            return NULL;
        }
        *mask = (off & 15) == 12 ? 0x7f7f7f : 0x7f7f7f7f;
    }
    return &s->engine1548_output_fields[unit][off / 4];
}

bool video_raw_packet_blocks_producer(NikonZ9State *s)
{
    return s->video_raw_packet_owned && (!s->video_raw_receiver_banks_model ||
        (s->engine1530_active && video_raw_has_decoder_packet(s)));
}


bool primary_d980_finite_input_owned(NikonZ9State *s)
{
    return !video_raw_descriptor(s) && s->primary_d980_live_single_model && s->primary_d980_single_model &&
           ((s->engine150c_active & 0x4000) ||
            (s->z63_still && !s->z63_still_window_consumed &&
             (s->primary_d980_prepared || s->primary_d980_single_armed ||
              (s->event_control_1508[3] & 0x200))));
}


uint32_t engine150c_stop_causes(uint32_t engines)
{
    /* Original stop40c1fb78 and ISR40c1f758..7d8. Paired subunits
     * produce both causes; the original ISR maps each pair to one reset. */
    return ((engines & 2) << 11) | ((engines & 12) << 12) |
           ((engines & 1) ? 0xc00 : 0) | ((engines & 0x40) << 13) |
           ((engines & 0x1000) ? 0x600000 : 0) |
           ((engines & 0x2000) ? 0x1800000 : 0) |
           ((engines & 0x40000) ? 0x60000 : 0) | ((engines & 0xc000) << 11);
}


uint32_t engine150c_stop_command(uint32_t engines)
{
    return ((engines & 2) >> 1) | (engines & 4) | ((engines & 8) << 3) |
           ((engines & 1) ? 0x18 : 0) | ((engines & 0x40) >> 1) |
           ((engines & 0x1000) ? 0x1800 : 0) |
           ((engines & 0x2000) ? 0x6000 : 0) |
           ((engines & 0x40000) ? 0x300 : 0) | ((engines & 0xc000) << 1);
}


void engine150c_stop_irq_update(NikonZ9State *s)
{
    /* Original 40c20024 sets/clears enable fields; 40c1f6f4 consumes
     * primary status groups. Group 2 produces stop causes 1000/4000
     * and the first-150d opt-in 8000. Group 0 also carries direct stops
     * and separately enabled diagnostic cycle events.
     * Enabled/raw views and immediate empty-pipeline draining are explicit
     * functional assumptions; no pixel or frame completion is synthesized. */
    qemu_set_irq(s->engine150c_irq,
                 !!((s->engine150c_stop_pending & s->engine_150c_init[0x218 / 4]) |
                    ((s->statistics_pending | s->raw_primary_pending | s->raw_source_pending | s->primary_d980_pending | s->engine150c_direct_stop_pending1) & s->engine_150c_init[0x20c / 4]) |
                    ((s->primary_capture_command_pending | s->engine150c_direct_stop_pending | s->primary_empty_end_pending | s->engine150c_bit2_pending |
                      s->engine150c_bit6_pending | s->video_primary_boundaries_pending) &
                     s->engine_150c_init[0x200 / 4])));
    statistics_update(s);
    primary_empty_end_update(s);
}


void primary_empty_end_update(NikonZ9State *s)
{
    if (!s->primary_empty_end_timer) {
        return;
    }
    if (!((s->engine150c_active | s->engine150c_idle_stop_requested) & s->engine150c_stop_requested & 6) ||
        s->primary_empty_end_pending) {
        timer_del(s->primary_empty_end_timer);
    } else if (!timer_pending(s->primary_empty_end_timer)) {
        timer_mod(s->primary_empty_end_timer,
                  qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 33333333);
    }
}


void primary_empty_end_tick(void *opaque)
{
    NikonZ9State *s = opaque;
    uint32_t engines = (s->engine150c_active | s->engine150c_idle_stop_requested) & s->engine150c_stop_requested & 6;
    if (!engines || s->primary_empty_end_pending) {
        return;
    }
    /* Functional empty-pipeline drain after request-only 40c1fb6c.
     * No source/target DMA or pixel jobs exist in these two models yet.
     * Original subscriptions support the event route; 33ms and drain
     * timing are assumptions, not measured hardware or frame completion. */
    s->engine150c_active &= ~engines;
    s->engine150c_stop_requested &= ~engines;
    s->engine150c_idle_stop_requested &= ~engines;
    s->primary_empty_end_pending |= primary_empty_end_causes(engines);
    s->primary_empty_end_events++;
    engine150c_stop_irq_update(s);
    fprintf(stderr, "Z9_PRIMARY_EMPTY_END engines=%x pending=%x; no pixel jobs\n",
            engines, s->primary_empty_end_pending);
}


/* Original Z9 object19d leaves 40c1f130/1e8/2d4/45c/4e0. Masks express
 * instruction outputs only, not physical format/stride/CMOS meaning.
 * +124 is a separate command and +130..+14c are not configuration. */
const nikon_z63_z9lab_anon_primary19d_config_fields_t primary19d_config_fields[] = {
    {0x00, 1}, {0x04, 0x1fff}, {0x08, 0xff}, {0x0c, 0x1ff},
    {0x10, 0x1f}, {0x14, 0x03ff03ff}, {0x18, 0x3ff}, {0x1c, 0xff},
    {0x20, 0xff}, {0x24, 7}, {0x28, 0x33ff003f}, {0x2c, 0x0fff0fff},
    {0x30, 0xff00}, {0x34, 7}, {0x38, 0x7f7f7f}, {0x3c, 0xffffff},
    {0x40, 0x30000}, {0x44, 0xffff000f}, {0x48, 0xff}, {0x4c, 0xffffff},
    {0x50, 0x3ffff}, {0x54, 0x3ffff}, {0x58, 0x3ffff}, {0x5c, 0x3fff},
    {0x60, 0x03ff03ff}, {0x64, 0x03ff03ff}, {0x68, 0xfffff}, {0x6c, 0xff},
    {0x70, 7}, {0x74, 3}, {0x78, 0x3f3f3f3f}, {0x7c, 0x3f3f3f3f},
    {0x80, 0x3f3f3f3f}, {0x84, 0x3f3f3f3f}, {0x88, 0x3f3f3f},
    {0x8c, 0x7ffff}, {0x90, 0xff}, {0xa0, 1},
    {0xb0, UINT32_MAX}, {0xb4, 0xf}, {0xb8, UINT32_MAX}, {0xbc, 0xf},
    {0xc0, UINT32_MAX}, {0xc4, 0xf}, {0xd0, UINT32_MAX}, {0xd4, UINT32_MAX},
    {0xd8, UINT32_MAX}, {0xdc, UINT32_MAX}, {0xe0, 0x3fff},
    {0xf0, UINT32_MAX}, {0xf4, 0xf}, {0xf8, UINT32_MAX},
    {0x100, UINT32_MAX}, {0x104, 0xf}, {0x108, UINT32_MAX}, {0x10c, UINT32_MAX},
    {0x110, UINT32_MAX}, {0x114, 0xf}, {0x118, UINT32_MAX},
    {0x11c, 0x00ff00ff}, {0x120, 3},
};

G_STATIC_ASSERT(ARRAY_SIZE(primary19d_config_fields) == 61);


/* Six original leaves40c1ef98..40c1f064 share actual19b/19c objects,
 * captured native183 at150d4c00/150d4e00. Exact instruction masks only;
 * no +4c flag, +100..12c result or physical image geometry inferred. */
const nikon_z63_z9lab_anon_primary19bc_fields_t primary19bc_fields[] = {
    {0x00, 0x3ff}, {0x04, 0x1fff}, {0x08, 0x1fff}, {0x0c, 0x3fff},
    {0x10, 0xfff}, {0x14, 0x1fff}, {0x18, 0x1fff}, {0x1c, 0x3ff},
    {0x20, 0xff}, {0x24, 0xff}, {0x40, 0xff}, {0x44, 0x7f}, {0x48, 3},
};

G_STATIC_ASSERT(ARRAY_SIZE(primary19bc_fields) == 13);

const hwaddr primary19bc_bases[] = {0x150d4c00, 0x150d4e00};


/* Actual native187 object194/base150d4000. Eleven original parameter
 * methods on40cb1e1c's conditional pointer tree; no control/status reads,
 * +184 extra flag setter, physical format/reset, transfer or IRQ inferred. */
bool primary194_field_mask(unsigned off, uint32_t *mask)
{
    if (off & 3) {
        return false;
    }
    if (off >= 0x20 && off <= 0x7c) {
        *mask = ((off - 0x20) / 4) % 8 == 0 ? 0xff : 0x7f;
        return true;
    }
    if (off >= 0x80 && off <= 0x180) {
        *mask = 0xffff;
        return true;
    }
    if (off >= 0x234 && off <= 0x290) {
        static const uint32_t masks[] = {0x3fff, 0x1fff, 0x7ff, 0x3ff};
        *mask = masks[((off - 0x234) / 4) % 4];
        return true;
    }
    switch (off) {
    case 0x200: case 0x2a0: case 0x2d8:
    case 0x344: case 0x348: case 0x34c: *mask = 0xff; break;
    case 0x204: case 0x2d0: case 0x2d4: *mask = 0x1ff; break;
    case 0x208: case 0x2c4: *mask = 0x3fff; break;
    case 0x20c: case 0x2c8: *mask = 0x1fff; break;
    case 0x210: case 0x2cc: *mask = 0x3ff; break;
    case 0x214: case 0x21c: case 0x224: case 0x2bc: case 0x2c0:
    case 0x354: case 0x374: case 0x454: case 0x474: case 0x554: case 0x574:
        *mask = 0xf; break;
    case 0x218: case 0x220: case 0x228: case 0x230: *mask = 7; break;
    case 0x22c: *mask = 3; break;
    case 0x294: *mask = 0xfff; break;
    case 0x298: case 0x29c: *mask = 0x8fff; break;
    case 0x2a4: case 0x2a8: case 0x2ac: *mask = 0xffff; break;
    case 0x2b0: case 0x2b4: case 0x2b8: *mask = 0x1f; break;
    case 0x318: case 0x33c: *mask = 1; break;
    case 0x324: *mask = 0x7f; break;
    case 0x350: case 0x370: case 0x450: case 0x470: case 0x550: case 0x570:
    case 0x3a8: case 0x4a0: case 0x5a0: *mask = UINT32_MAX; break;
    default: return false;
    }
    return true;
}


bool statistics_active(NikonZ9State *s)
{
    return s->statistics_model && s->statistics_timer && (s->engine150c_active & 8) &&
           !(s->engine150c_stop_requested & 8);
}


void engine150c_bit2_pulse(NikonZ9State *s)
{
    /* 135's original ISR/callback/table evidence identifies only the
     * notification path. Active primary bit1 is the experimental gate,
     * not a measured relationship between a CMOS clock and this event. */
    if (!s->engine150c_bit2_model || !(s->engine150c_active & 2) ||
        (s->engine150c_stop_requested & 2)) {
        return;
    }
    s->engine150c_bit2_inputs++;
    s->engine150c_bit2_pending |= 4;
    engine150c_stop_irq_update(s);
}


void engine150c_bit6_pulse(NikonZ9State *s)
{
    /* 137 proves original bit6 -> 041d0005 subscriber routing. Tying
     * its physical source to this cycle clock and active primary bit1
     * is an explicit diagnostic assumption, not frame/DMA completion. */
    if (!s->engine150c_bit6_model || !(s->engine150c_active & 2) ||
        (s->engine150c_stop_requested & 2)) {
        return;
    }
    /* Original ZR40eb7fbc/7fd4 uses bit6 for an early drain event when
     * its source condition permits. bit2 is a separate subscriber path.
     * Native659: periodic0x44 arrived before finite input and downstream
     * processing cancelled before the next DMA. Keep bit2 timing intact;
     * this opt-in ties only bit6 to an actual same-epoch finite frame.
     * Preview/video and the default diagnostic clock remain unchanged. */
    if (s->primary_reset_queued_start_model && s->primary_d980_single_model &&
        (s->engine150c_active&0x4000) && !video_raw_descriptor(s) &&
        s->primary_d980_input_epoch!=s->primary_d980_single_epoch) { return; }
    s->engine150c_bit6_inputs++;
    s->engine150c_bit6_pending |= 0x40;
    engine150c_stop_irq_update(s);
}


bool engine150c_stop_read(NikonZ9State *s, hwaddr addr,
                                 unsigned size, uint64_t *value)
{
    if (!s->engine150c_stop_model || size != 4) {
        return false;
    }
    switch (addr) {
    case 0x150c014c:
        if (!s->engine150d_control_model) {
            return false;
        }
        /* Original 40c1f7e0 polls bit6 after acknowledging the cause and
         * before selective reset. An empty drain retains readiness until
         * the final +14 acknowledgement; not a frame-done indication. */
        *value = (s->engine150c_stop_done & 8) ? 0x40 : 0;
        return true;
    case 0x150c0204:
        *value = (s->primary_capture_command_pending | s->engine150c_direct_stop_pending | s->primary_empty_end_pending | s->engine150c_bit2_pending |
                  s->engine150c_bit6_pending | s->video_primary_boundaries_pending) &
                 s->engine_150c_init[0x200 / 4];
        return true;
    case 0x150c0208:
        *value = s->primary_capture_command_pending | s->engine150c_direct_stop_pending | s->primary_empty_end_pending | s->engine150c_bit2_pending |
                 s->engine150c_bit6_pending | s->video_primary_boundaries_pending;
        return true;
    case 0x150c0210: case 0x150c0214:
        *value = s->statistics_pending | s->raw_primary_pending | s->raw_source_pending | s->primary_d980_pending | s->engine150c_direct_stop_pending1;
        if (addr == 0x150c0210) {
            *value &= s->engine_150c_init[0x20c / 4];
        }
        return true;
    case 0x150c021c:
        *value = s->engine150c_stop_pending & s->engine_150c_init[0x218 / 4];
        return true;
    case 0x150c0220:
        *value = s->engine150c_stop_pending;
        return true;
    default:
        return false;
    }
}


uint32_t engine1524_parameter(const uint32_t *words, unsigned offset)
{
    for (unsigned i = 0; i < ARRAY_SIZE(config1524_fields); i++) {
        if (config1524_fields[i].offset == offset) {
            return words[i];
        }
    }
    return 0;
}


uint32_t engine1524_luma_sad(const uint8_t *current,
                                    const uint8_t *previous,
                                    unsigned x, unsigned y,
                                    int dx, int dy, unsigned width,
                                    unsigned height, unsigned stride)
{
    if ((int)x + dx < 0 || (int)y + dy < 0 ||
        x + dx + 32 > width || y + dy + 32 > height) {
        return UINT32_MAX;
    }
    uint32_t sad = 0;
    for (unsigned py = 0; py < 32; py++) {
        size_t current_row = (size_t)(y + py) * stride + x;
        size_t previous_row = (size_t)((int)y + (int)py + dy) * stride +
                              (unsigned)((int)x + dx);
        for (unsigned px = 0; px < 32; px++) {
            sad += abs((int)current[current_row + px] -
                       (int)previous[previous_row + px]);
        }
    }
    return sad;
}


void engine1524_irq_update(NikonZ9State *s)
{
    if (s->engine1524_irq) {
        uint32_t mask = engine1524_parameter(s->config1524_words, 0x20);
        qemu_set_irq(s->engine1524_irq,
                     !!(s->engine1524_status & mask & 0x7fff));
    }
}


bool primary_d980_write(NikonZ9State *s, hwaddr addr, uint64_t value, unsigned size)
{
    if (!s->primary_d980_model) { return false; }
    if (addr == 0x150c0060 && value == 0x4000) {
        unsigned bank = s->primary_d980_words[7];
        uint32_t required = 0xfff | (0xffu << (12 + bank * 8));
        if (size != 4 || (s->primary_d980_valid & required) != required) {
            unknown_access(s, addr, value, size, true);
            return true;
        }
        memcpy(s->primary_d980_submitted, s->primary_d980_words,
               sizeof(s->primary_d980_words));
        s->primary_d980_submits++;
        s->engine150c_configured |= 0x4000;
        s->engine_150c_init[0x60 / 4] = value;
        return true;
    }
    if (addr < 0x150d9800 || addr >= 0x150d9a00) { return false; }
    for (unsigned i = 0; i < ARRAY_SIZE(primary_d980_fields); i++) {
        if (addr != 0x150d9800 + primary_d980_fields[i].offset) { continue; }
        if (size != 4 || (value & ~((uint64_t)primary_d980_fields[i].mask)) ||
            (i == 0 && value == 3)) { break; }
        s->primary_d980_words[i] = value;
        s->primary_d980_valid |= 1u << i;
        s->primary_d980_writes++;
        return true;
    }
    unknown_access(s, addr, value, size, true);
    return true;
}

/* Native653 has an entire admitted153->151->NV16 graph waiting for
 * the next input, not an active DMA. Resetting the independent upstream
 * generation must retain these promises, descriptors, buffers and IRQs. */
bool primary_future_capture_graph_owned(NikonZ9State *s)
{
    unsigned bank=s->engine151_capture_wait_bank;
    bool receiver=s->primary_reset_queued_start_model &&
        !s->engine151_active[1] && !s->engine151_capture_pending &&
        !s->engine151_pending[0] && !s->engine151_pending[1] &&
        s->capture_nv16_requested && !s->capture_nv16_failed &&
        s->capture_nv16_consumed151==s->engine151_capture_jobs &&
        s->engine1543_active[1] && !s->engine1543_held[1] &&
        !s->engine1542_pending[1] && !s->engine1542_pending[11] && !s->engine1518[0].pending;
    if (!receiver) { return false; }
    /* Native657: original151 cancellation leaves the admitted C1 receiver
     * waiting independently. Upstream reset neither cancels nor completes
     * it; only a later actual151 producer may satisfy that receiver. */
    if (!s->engine151_active[0]) { return !s->engine151_capture_waiting; }
    return bank<2 && s->engine151_capture_waiting && !s->engine151_capture_wait_failed &&
        s->engine151_capture_wait_after==s->primary_d980_frames &&
        s->engine153_waiting[bank] && !s->engine153_wait_failed[bank] &&
        s->engine153_wait_after[bank]==s->primary_d980_frames && !s->engine153_pending[bank];
}


bool primary_idle_pulse_quiescent(NikonZ9State *s)
{
    /* Native50340e20198 omits the c7ff7f prefix. Only reset an already
     * retired idle generation, with exact mapped causes and no fresh
     * source/latch/request/data owner. Hardware reset cancels its masked
     * END causes; it does not execute an ISR ACK or complete a pixel job. */
    /* Native597: another CPU enables401e before this original cleanup
     * assertion. That new epoch has never armed or received external input.
     * Cancel its enable/latch along with the old idle causes. An armed,
     * completed or pending capture still cannot use this prefix-free path. */
    bool unarmed_capture = s->primary_reset_parameter_retention_model &&
        s->primary_d980_single_model &&
        s->engine150c_active == 0x401e && s->engine150c_latched == 0x401e &&
        (s->engine150c_configured & 0x401e) == 0x401e &&
        s->primary_d980_input_epoch > s->primary_d980_single_epoch &&
        !s->primary_d980_single_armed && !s->primary_d980_prepared &&
        !s->primary_capture_deferred;
    return s->primary_reset_idle_stop_model && s->primary_stopped_source_reset_model &&
        s->primary_reset_count && !s->primary_reset_stage && !s->event_timing_active &&
        s->primary_idle_direct_done && s->primary_idle_direct_done==s->engine150c_direct_stop_done &&
        s->engine150c_direct_stop_pending==primary_direct_map(s->primary_idle_direct_done,0,false) &&
        s->engine150c_direct_stop_pending1==primary_direct_map(s->primary_idle_direct_done,1,false) &&
        ((!s->engine150c_active && !s->engine150c_latched) || unarmed_capture) &&
        !s->engine150c_stop_requested && !s->engine150c_stop_done && !s->engine150c_stop_pending &&
        !s->engine150c_stop_reset_asserted && !s->engine150c_stop_reset_released &&
        !video_raw_packet_blocks_producer(s) && !s->video_raw_frame_ready && !s->wave5_busy &&
        !s->engine152c_stream_requested && !s->engine152c_stream_pending && !s->engine1530_active &&
        !(s->engine1530_config[0x1c/4]&12) &&
        /* Native604 retains a held C1 from the preceding capture while a
         * different CPU cleans the primary units. Reuse the existing full
         * receiver ownership check; this reset changes neither its header,
         * output surfaces nor pending JPEG consumption. */
        (!s->engine1543_active[1] ||
         (unarmed_capture && !s->engine151_capture_pending &&
          ((!s->engine151_active[0] && !s->engine151_active[1] && capture_stream_can_rearm(s,1)) ||
           primary_future_capture_graph_owned(s)))) &&
        !s->raw_primary_pending && !s->raw_source_pending && !s->statistics_pending && !s->primary_d980_pending &&
        !s->engine1542_pending[0] && !s->engine1542_pending[1] &&
        !s->engine1542_pending[10] && !s->engine1542_pending[11] &&
        !(s->engine151_pending[0]&8) && !(s->engine151_pending[1]&8) &&
        !(s->engine1518[0].pending&0x08100000) && !(s->engine1518[2].pending&0x08100000) &&
        !(s->event_global1_pending&0x10);
}


bool primary_bounded_reset_write(NikonZ9State *s, hwaddr addr,
                                        uint64_t value, unsigned size)
{
    /* Live cleanup is admitted only with both new opt-ins. The old default
     * retains its quiescent-only contract. No unimplemented engine reset
     * is inferred from the broad masks used by 40caf7c4/40c1fae4. */
    if (!s->statistics_model || !s->primary_empty_end_model ||
        !((addr == 0x150c0014 && (value == 0xc7ff7f || value == 0x4f04f)) ||
          ((addr == 0x150c0000 || addr == 0x150c0004) && value == 0x17ff7f)) ||
        (!s->primary_reset_stage && !(s->engine150c_active | s->engine150c_latched |
            s->primary_capture_command_pending | s->engine150c_direct_stop_done | s->engine150c_direct_stop_pending |
            s->engine150c_direct_stop_pending1 | s->primary_d980_prepared))) {
        return false;
    }
    /* The native final cleanup also resets the modeled parameter/direct
     * units after the source and processor have stopped. Direct-drain IRQs
     * may already be masked by that cleanup; reset cancels them rather than
     * requiring an ISR acknowledgement which hardware reset does not need.
     * Admit this only for the functional RAW profile with both input gates
     * off. No unimplemented unit, live pixel DMA or OS state is completed. */
    bool raw_quiescent = s->raw_pipeline_model && s->primary_parameter_control_model &&
        !s->engine1518[2].config[0x30 / 4] && !s->engine151_active[1];
    /* ZR245 original40eb91f0 requests this reset with both downstream
     * configuration gates still enabled, after stopping source timing.
     * The opt-in also gates functional pixel DMA on that timing source;
     * no asynchronous transfer remains in flight. Reset keeps unrelated
     * IMPRSZ pending causes and RAM intact. No native state is patched. */
    raw_quiescent |= s->primary_stopped_source_reset_model &&
                     !s->event_timing_active;
    raw_quiescent |= s->z63_still;      /* z63-still-capture */
    /* Original ZR40eb91f0/40e20244 stops primary work with the external
     * timing source still running. Accept only an acknowledged real preview
     * boundary, or continuation of that ordered reset. All issued writes
     * are synchronous. The prefix gates future DMA via primary_reset_stage;
     * unrelated channel/downstream pending causes and RAM retain ownership.
     * No status injection, forced callback, or guest state edit is involved. */
    bool preview_boundary = s->primary_preview_reset_model &&
        (s->primary_reset_stage || (s->raw_pipeline_frames &&
         !s->raw_primary_pending && !s->raw_source_pending &&
         !s->statistics_pending && !s->primary_d980_pending &&
         !s->primary_d980_single_armed && !s->engine1542_pending[0] &&
         !s->engine1542_pending[10] && !(s->engine151_pending[1] & 8) &&
         !(s->engine1518[2].pending & 0x08100000) &&
         !(s->event_global1_pending & 0x10)));
    raw_quiescent |= preview_boundary;
    uint32_t allowed = raw_quiescent ? (0x73f7f | (s->primary_d980_stream_model ? 0x4000 : 0) | (s->config150d_model ? 0x8000 : 0)) : 14;
    uint32_t live = s->engine150c_active | s->engine150c_latched |
                    s->engine150c_stop_requested | s->engine150c_stop_done |
                    s->engine150c_direct_stop_done;
    if (size != 4 || (live & ~allowed) || (!raw_quiescent &&
        (s->primary_capture_command_pending | s->engine150c_direct_stop_done | s->engine150c_direct_stop_pending |
         s->engine150c_direct_stop_pending1))) {
        goto invalid;
    }
    if (size==4 && addr==0x150c0000 && value==0x17ff7f &&
        (s->engine_150c_init[0x10/4]&0x4f04f)==0x4f04f &&
        (s->engine_150c_init[0x18/4]&0x4f04f)==0x4f04f && primary_idle_pulse_quiescent(s)) {
        /* Explicit candidate: native646 has a newly enabled, never armed
         * capture while the preceding generation still owns idle END causes.
         * Keep that new enable/descriptor across the old prefix-free reset.
         * Reset still cancels old causes and all activity while asserted.
         * This inference is not a measured silicon reset specification. */
        if (s->primary_reset_queued_start_model && s->engine150c_active==0x401e) {
            s->primary_reset_queued_units=0x401e;
            memcpy(s->primary_reset_queued_d980,s->primary_d980_latched,
                   sizeof(s->primary_reset_queued_d980));
            s->primary_reset_queued_starts++;
        }
        s->primary_reset_stage=1;s->primary_idle_pulse_resets++;
    }
    if (!s->primary_reset_stage && addr == 0x150c0014 && value == 0xc7ff7f) {
        s->primary_reset_stage = 1;
        s->primary_preview_resets += preview_boundary && s->event_timing_active;
    } else if (s->primary_reset_stage == 1 && addr == 0x150c0000 &&
               (s->engine_150c_init[0x18 / 4] & 0x4f04f) == 0x4f04f) {
        /* Original sequence asserts reset only after hold. DMA jobs write
         * synchronously before IRQ; assertion cancels future ticks and
         * pending notifications without fabricating an ISR acknowledgement.
         * Shadow tables/RAM stay intact, activity/latch/events clear. The
         * optional retention model preserves previously configured capture
         * parameter validity: native495 reuses6 and native594 reuses401e
         * after reset without resubmitting the retained shadow tables.
         * No other unit becomes configured, no start/ready/IRQ is implied;
         * physical register/reset semantics remain a functional hypothesis. */
        if (s->primary_reset_idle_stop_model) {
            /* Each bit records one unconsumed, quiescent unit. A later
             * reset of a subset (native591: 3f5f then2) must not erase the
             * other units awaiting their original STOP. Fresh START and
             * accepted idle STOP consume only their selected bits below.
             * Empty resets cannot recreate already-consumed provenance. */
            s->primary_reset_previous_units |= s->engine150c_active | s->engine150c_latched;
        }
        s->engine150c_idle_stop_requested = 0;
        s->primary_idle_direct_done = 0;
        /* z63-still-capture: every submitted unit keeps its parameters
         * across the reset; this image may submit the still's units before
         * its bounded reset and commit them after it. */
        s->primary_reset_parameter_retained = s->primary_reset_parameter_retention_model ?
            (s->engine150c_configured & (s->z63_still ? ~0u : 0x401e)) : 0;
        if (s->primary_reset_parameter_retained) { s->primary_reset_parameter_retention_events++; }
        s->engine150c_active = s->engine150c_latched = 0;
        s->engine150c_configured = s->primary_reset_parameter_retained;
        s->engine150c_stop_requested = s->engine150c_stop_done = s->engine150c_stop_pending = 0;
        s->engine150c_stop_reset_asserted = s->engine150c_stop_reset_released = 0;
        s->engine150c_direct_stop_done = s->engine150c_direct_stop_pending =
            s->engine150c_direct_stop_pending1 = 0;
        s->primary_empty_end_pending = s->engine150c_bit2_pending = s->engine150c_bit6_pending = 0;
        s->primary_capture_command_pending = 0;
        s->statistics_cancelled += !!s->statistics_pending;
        s->statistics_pending = 0;
        if (s->raw_pipeline_input_pair_model && (s->raw_primary_pending & 0x80000000)) {
            s->raw_pipeline_input_pair_cancelled++;
        }
        s->video_primary_boundaries_cancels += !!s->video_primary_boundaries_pending;
        s->video_primary_boundaries_pending = 0;
        s->raw_primary_pending = 0;
        if (s->z63_still && !s->primary_d980_single_armed &&
            s->primary_d980_prepared && s->z63_still_source200_seen &&
            !s->z63_still_window_consumed) {
            s->primary_capture_deferred = false;
        } else {
            primary_d980_single_cancel(s);
        }
        s->primary_d980_cancelled += !!s->primary_d980_pending;
        s->primary_d980_pending = 0;
        s->primary_d980_slot = 0;
        memset(s->primary_d980_latched, 0, sizeof(s->primary_d980_latched));
        s->raw_source_cancelled += !!s->raw_source_pending;
        s->raw_source_pending = 0;
        s->primary_reset_stage = 2;
        if (s->z63_still && (s->event_control_1508[0] & 1)) {
            s->event_control_1508[0] &= ~1u;
            event_timing_update(s);
        }
        engine150c_stop_irq_update(s);
    } else if (s->primary_reset_stage == 2 && addr == 0x150c0004) {
        s->primary_reset_stage = 3;
    } else if (s->primary_reset_stage == 3 && addr == 0x150c0014 &&
               value == 0x4f04f && !(s->engine_150c_init[0x18 / 4] & 0x4f04f)) {
        s->primary_reset_stage = 0;
        s->primary_reset_count++;
        if (s->primary_reset_queued_units) {
            /* No new epoch, frame, ACK or IRQ. A later actual front/input
             * transaction still has to arm and DMA the retained request. */
            s->engine150c_active=s->engine150c_latched=s->primary_reset_queued_units;
            s->primary_reset_previous_units &= ~s->primary_reset_queued_units;
            memcpy(s->primary_d980_latched,s->primary_reset_queued_d980,
                   sizeof(s->primary_d980_latched));
            s->primary_reset_queued_units=0;
            s->primary_reset_resumed_starts++;
        }
        fprintf(stderr, "Z9_PRIMARY_BOUNDED_RESET count=%" PRIu64 "; modeled units; zero new pixels\n",
                s->primary_reset_count);
    } else {
        goto invalid;
    }
    s->engine_150c_init[(addr & 0xffff) / 4] = value;
    return true;
invalid:
    unknown_access(s, addr, value, size, true);
    return true;
}


/* Native392:40e202d8 requests f04f, holds those units, then
 * issues the +34 kick. Z9 ISR40c1f7bc/c4 maps group2 causes>>11
 * to c000; this is forced reset, distinct from group1 direct/frame ends.
 * Admit only the stopped C1 stream with every produced downstream owner
 * already retired. One decoded-but-unused frame can be cancelled at kick. */
bool video_forced_stop_quiescent(NikonZ9State *s)
{
    return s->video_forced_stop_model && s->video_raw_transport_model &&
        /* A requested, held and quiescent source may be cancelled before
         * its first ISP output. Historical frame counts do not own DMA. */
        !s->primary_reset_stage &&
        !s->engine1543_active[1] && !video_raw_packet_blocks_producer(s) &&
        !s->engine152c_stream_pending && !(s->engine1530_config[0x1c/4]&4) &&
        !s->engine1542_pending[1] && !s->engine1542_pending[10] && !s->engine1542_pending[11] &&
        !s->raw_primary_pending && !s->raw_source_pending && !s->statistics_pending &&
        !s->primary_d980_pending && !(s->engine151_pending[0]&8) &&
        !(s->engine1518[0].pending&0x08100000) && !(s->event_global1_pending&0x10);
}


bool engine150c_stop_write(NikonZ9State *s, hwaddr addr,
                                  uint64_t value, unsigned size)
{
    if (!s->engine150c_stop_model) {
        return false;
    }
    if (primary_bounded_reset_write(s, addr, value, size)) {
        return true;
    }
    uint32_t allowed_engines = s->engine150d_control_model ? 14 : 6;
    if (s->raw_pipeline_model && s->primary_parameter_control_model) {
        /* Native265 MENU teardown selects43041 after C0 stops. The
         * additional parameter units already have real config/start models. */
        allowed_engines |= 0x43041;
    }
    if (s->video_forced_stop_model && s->video_raw_transport_model) { allowed_engines |= 0xc000; }
    uint32_t direct_engines = 0x30000 |
        ((s->raw_pipeline_model && s->primary_parameter_control_model) ? 0xf30 : 0) |
        (s->primary_d980_stream_model ? 0x4000 : 0) |
        (s->config150d_model ? 0x8000 : 0);
    if (((addr == 0x150c0000 || addr == 0x150c0004) && value == 0x17ff7f) ||
        (addr == 0x150c0014 && (value == 0xc7ff7f || value == 0x4f04f))) {
        /* 40caf7c4 first calls 40c1fad8(c7ff7f), then 40c1fae4:
         * hold 4f04f, assert/release 17ff7f, unhold, acknowledge 4f04f.
         * Only the observed quiescent cleanup is admitted. Other engines
         * remain unimplemented; this must not bypass a live stop/ISR or
         * invalidate a pending configuration commit. */
        if (size != 4 || s->engine150c_active || s->engine150c_latched ||
            s->engine150c_stop_requested || s->engine150c_stop_done ||
            s->engine150c_stop_pending || s->engine150c_stop_reset_asserted ||
            s->engine150c_stop_reset_released || s->engine150c_direct_stop_done ||
            (s->engine150c_direct_stop_pending | s->engine150c_direct_stop_pending1)) {
            goto invalid;
        }
        s->engine_150c_init[(addr & 0xffff) / 4] = value;
    } else if (addr == 0x150c000c) {
        bool forced_video = s->video_forced_stop_model && s->video_raw_transport_model && (value&0xc000);
        if (forced_video) {
            /* Request registers accept drain intent while upstream owns
             * data. The producer already fences new packets on requested.
             * Keep all buffers/IRQs/active units intact until the original
             * hold/kick, whose quiescent ownership checks remain mandatory. */
            uint32_t inactive = value & ~s->engine150c_active;
            /* Native499: completed bounded reset records ff5f, then the
             * driver requests f04f with active=0. Reuse the existing idle
             * generation contract: covered units only, one consumption,
             * no start/latch/DMA. Hold/kick still checks every real owner. */
            bool idle_ok = s->primary_reset_idle_stop_model && s->primary_reset_count &&
                !s->primary_reset_stage &&
                (!s->event_timing_active || s->primary_preview_reset_model) &&
                !(inactive & ~s->primary_reset_previous_units);
            if (size!=4 || (value&~allowed_engines) ||
                (inactive && !idle_ok) ||
                (value&(s->engine150c_stop_requested|s->engine150c_stop_done|s->engine150c_direct_stop_done))) { goto invalid; }
            if (inactive) {
                s->engine150c_idle_stop_requested |= inactive;
                s->primary_reset_previous_units &= ~inactive;
                s->primary_reset_idle_stop_requests++;
            }
            s->engine150c_stop_requested|=value;s->engine150c_stop_requests++;
            s->video_forced_stop_requests++;
            /* This driver always follows with hold/kick. Request alone
             * does not invoke the old empty/direct completion timer. */
            return true;
        }
        if (value & direct_engines) {
            /* 40caf748 calls 40c1fb6c directly. Unlike 40c1fb78 this
             * path has no +34 kick/hold/reset. Original 40caf270 enables
             * group0 causes 20000/400000 for logical 10000/20000;
             * primary ISR 40c1f6f4 acknowledges them at +204.
             * Immediate drain is only a functional empty-pipeline model. */
            bool capture_command = s->primary_capture_direct_stop_model && value == 0x401e;
            bool capture_drained = capture_command && !s->primary_reset_stage &&
                (s->engine150c_active & value) == value &&
                !(s->engine_150c_init[0x18 / 4] & value) &&
                s->primary_d980_single_epoch &&
                s->primary_d980_single_epoch == s->primary_d980_input_epoch &&
                !s->primary_d980_single_armed && s->primary_d980_frames &&
                !(s->event_pending_1508 & 1);
            /* Native650: the original drain worker can stop a newly enabled
             * but never triggered input. Complete control cancellation only;
             * no image, source/channel notification, pixel job or W1C ACK.
             * Armed/prepared/pending inputs keep the existing deferred path. */
            bool capture_empty = capture_command && s->primary_reset_queued_start_model &&
                s->primary_d980_single_model && !s->primary_reset_stage &&
                s->engine150c_active == value && s->engine150c_latched == value &&
                !(s->engine_150c_init[0x18/4] & value) &&
                s->primary_d980_input_epoch > s->primary_d980_single_epoch &&
                !s->primary_d980_single_armed && !s->primary_d980_prepared &&
                !s->primary_d980_pending && !s->raw_primary_pending && !s->raw_source_pending &&
                !(s->event_pending_1508 & 1) && !s->primary_capture_deferred &&
                !s->primary_capture_command_pending && !s->primary_idle_direct_done;
            /* Native579 short exposure requests STOP before the armed input
             * timer fires. Accept drain intent, preserving that one transfer
             * and every pending cause until actual frame/channel completion. */
            bool capture_wait = capture_command && !capture_drained &&
                !s->primary_capture_deferred && !s->primary_reset_stage &&
                (s->engine150c_active & value) == value &&
                !(s->engine_150c_init[0x18 / 4] & value) &&
                s->primary_d980_input_epoch &&
                (s->primary_d980_single_armed ||
                 (s->primary_d980_single_epoch == s->primary_d980_input_epoch &&
                  (s->event_pending_1508 & 1)));
            uint32_t command_engines = direct_engines | (capture_command ? 0xe : 0);
            uint32_t inactive = value & ~s->engine150c_active;
            bool idle_ok = s->z63_still ||    /* z63-still-capture */
                (s->primary_reset_idle_stop_model && s->primary_reset_count &&
                !s->primary_reset_stage &&
                (!s->event_timing_active || s->primary_preview_reset_model) &&
                !(inactive & ~s->primary_reset_previous_units));
            if (size != 4 || (value & ~command_engines) ||
                (!s->z63_still && capture_command &&
                 ((!capture_drained && !capture_wait && !capture_empty) || s->primary_capture_deferred)) ||
                (inactive && !idle_ok) ||
                (!s->z63_still && (value & (s->engine150c_direct_stop_done &
                    ~((capture_drained || capture_wait) ? s->primary_idle_direct_done : 0))))) {
                goto invalid;
            }
            if (capture_wait) {
                s->primary_capture_deferred = true;
                s->primary_capture_deferred_epoch = s->primary_d980_input_epoch;
                s->primary_capture_deferred_requests++;
                return true;
            }
            if (inactive) {
                s->primary_reset_previous_units &= ~inactive;
                s->primary_idle_direct_done |= inactive;
                s->primary_reset_idle_stop_requests++;
            }
            if (value & 0x4000) {
                primary_d980_single_cancel(s);
                s->primary_d980_cancelled += !!s->primary_d980_pending;
                s->primary_d980_pending = 0;
            }
            /* All issued Bayer writes are synchronous. This opt-in only
             * drains the observed complete-frame 401e command, after the
             * channel input has been acknowledged. It never fabricates a
             * processing result or acknowledges the resulting stop causes. */
            if (capture_drained) {
                /* The old reset-idle and newly drained generation of the
                 * same unit now both own this shared pending cause. Retain
                 * it until original W1C, which may retire the new latch.
                 * Unrelated old idle units preserve their prior ownership. */
                s->primary_capture_direct_coalesced_units |= value & s->primary_idle_direct_done;
                s->primary_idle_direct_done &= ~value;
            }
            /* Native ZR624 waits for event4000 after the 401e drain:
             * ZR40eb9f1c/40eb8168, independently Z9 40cb03ec/40cae7f0.
             * Group0 bit10 is command-end, distinct from unit stop bits.
             * Only the existing same-epoch DMA + channel-ACK contract can
             * reach capture_drained. Early requests still wait above.
             * Retain this cause while masked until original W1C or reset. */
            if (capture_empty) {
                s->primary_empty_capture_stops++;
                s->primary_empty_capture_epoch = s->primary_d980_input_epoch;
            }
            if (capture_drained || capture_empty) {
                s->primary_capture_command_pending |= 0x400;
                s->primary_capture_command_events++;
            }
            s->primary_capture_direct_stops += capture_command;
            s->engine150c_active &= ~value;
            s->engine150c_direct_stop_done |= value;
            s->engine150c_direct_stop_pending |= primary_direct_map(value, 0, false);
            s->engine150c_direct_stop_pending1 |= primary_direct_map(value, 1, false);
            s->engine150c_direct_stop_requests++;
            s->engine150c_direct_stop_events++;
            engine150c_stop_irq_update(s);
            fprintf(stderr, "Z9_150C_DIRECT_STOP cpu=%d pc=%" PRIx64
                    " engines=%" PRIx64 " pending=%x active=%x; empty pipeline\n",
                    current_cpu ? current_cpu->cpu_index : -1,
                    current_cpu ? ARM_CPU(current_cpu)->env.pc : 0, value,
                    s->engine150c_direct_stop_pending, s->engine150c_active);
            return true;
        }
        uint32_t inactive = value & ~s->engine150c_active;
        bool idle_ok = s->z63_still ||        /* z63-still-capture */
            (s->primary_reset_idle_stop_model && s->primary_reset_count &&
            !s->primary_reset_stage &&
                (!s->event_timing_active || s->primary_preview_reset_model) &&
            !(inactive & ~s->primary_reset_previous_units));
        if (size != 4 || !value || (value & ~allowed_engines) ||
            (inactive && !idle_ok) ||
            (value & (s->engine150c_stop_requested | s->engine150c_stop_done))) {
            goto invalid;
        }
        if (inactive) {
            s->engine150c_idle_stop_requested |= inactive;
            s->primary_reset_previous_units &= ~inactive;
            s->primary_reset_idle_stop_requests++;
        }
        s->engine150c_stop_requested |= value;
        s->engine150c_stop_requests++;
        primary_empty_end_update(s);
    } else if (addr == 0x150c0034) {
        uint32_t engines = ((value & 1) << 1) | (value & 4) | ((value & 0x40) >> 3) |
                           ((value & 0x18) ? 1 : 0) | ((value & 0x20) << 1) |
                           ((value & 0x1800) ? 0x1000 : 0) |
                           ((value & 0x6000) ? 0x2000 : 0) |
                           ((value & 0x300) ? 0x40000 : 0) |
                           ((s->video_forced_stop_model && s->video_raw_transport_model) ? ((value&0x18000)>>1) : 0);
        if (size != 4 || !value || (engines & ~allowed_engines) ||
            value != engine150c_stop_command(engines) ||
            (engines & ~s->engine150c_stop_requested) ||
            (engines & ~s->engine_150c_init[0x18 / 4])) {
            goto invalid;
        }
        if (s->video_forced_stop_model && (engines&0xc000)) {
            if (!video_forced_stop_quiescent(s)) { goto invalid; }
            s->video_forced_stop_commands++;
            if ((engines&0x4000) && s->video_raw_frame_ready) {
                s->video_raw_frame_ready=false;s->video_forced_stop_cancelled_frames++;
            }
            s->video_raw_ring_latched=false;
        }
        s->engine150c_stop_requested &= ~engines;
        s->engine150c_idle_stop_requested &= ~engines;
        s->engine150c_active &= ~engines;
        s->engine150c_stop_done |= engines;
        s->engine150c_stop_pending |= engine150c_stop_causes(engines);
        s->engine150c_stop_events++;
        engine150c_stop_irq_update(s);
    } else if (addr == 0x150c0204 || addr == 0x150c0210 || addr == 0x150c021c) {
        uint32_t allowed = addr == 0x150c021c ? engine150c_stop_causes(allowed_engines) :
                           addr == 0x150c0204 ? (primary_direct_map(direct_engines, 0, false) | (s->primary_empty_end_model ? 0x108000 : 0) |
                                                (s->primary_capture_direct_stop_model ? 0x400 : 0) |
                                                (s->engine150c_bit2_model ? 4 : 0) |
                                                ((s->engine150c_bit6_model || s->z63_still) ? 0x40 : 0) |
                                                (s->video_primary_boundaries_model ? 0x18 : 0)) :
                           (primary_direct_map(direct_engines, 1, false) | (s->statistics_model ? 0x20 : 0) |
                            (s->raw_pipeline_model ? 0x60000000 : 0) |
                            (s->raw_pipeline_input_pair_model ? 0x80000000 : 0) |
                             (s->primary_d980_stream_model ? 0x4000000 : 0) |
                             (s->config150d_model ? 0x10000000 : 0) |
                             (s->z63_path2_end ? 0x80000000u : 0));
        if (size != 4 || (value & ~allowed)) {
            goto invalid;
        }
        if (addr == 0x150c0210) {
            uint32_t cleared = s->engine150c_direct_stop_pending1 & value;
            uint32_t engines = primary_direct_map(cleared, 1, true);
            s->engine150c_direct_stop_pending1 &= ~value;
            s->engine150c_direct_stop_done &= ~engines;
            /* Old reset-idle causes own no newly committed latch. Keep
             * pending until original W1C, without cancelling a new stream. */
            s->engine150c_latched &= ~(engines & ~s->primary_idle_direct_done);
            s->primary_idle_direct_done &= ~engines;
            s->engine150c_direct_stop_acks += !!cleared;
            s->primary_d980_acks += !!(s->primary_d980_pending & value);
            s->primary_d980_pending &= ~value;
            if (s->raw_pipeline_input_pair_model &&
                (s->raw_primary_pending & value & 0x80000000)) {
                s->raw_pipeline_input_pair_acks++;
            }
            s->raw_primary_acks += !!(s->raw_primary_pending & value);
            s->raw_primary_pending &= ~value;
            s->raw_source_acks += !!(s->raw_source_pending & value);
            s->raw_source_pending &= ~value;
            s->statistics_acks += !!(s->statistics_pending & value);
            s->statistics_pending &= ~value;
            engine150c_stop_irq_update(s);
        } else if (addr == 0x150c021c) {
            s->engine150c_stop_pending &= ~value;
            engine150c_stop_irq_update(s);
        } else if (addr == 0x150c0204) {
            s->primary_capture_command_acks += !!(s->primary_capture_command_pending & value);
            s->primary_capture_command_pending &= ~value;
            uint32_t ended = s->primary_empty_end_pending & value;
            uint32_t engines_ended = ((ended & 0x8000) >> 14) | ((ended & 0x100000) >> 18);
            s->primary_empty_end_pending &= ~value;
            s->primary_empty_end_acks += !!ended;
            s->engine150c_latched &= ~engines_ended;
            s->engine150c_bit2_acks += !!(s->engine150c_bit2_pending & value);
            s->engine150c_bit2_pending &= ~value;
            s->engine150c_bit6_acks += !!(s->engine150c_bit6_pending & value);
            s->engine150c_bit6_pending &= ~value;
            uint32_t boundaries=s->video_primary_boundaries_pending & value;
            s->video_primary_input_acks += !!(boundaries&8);
            s->video_primary_output_acks += !!(boundaries&16);
            s->video_primary_boundaries_pending &= ~value;
            uint32_t cleared = s->engine150c_direct_stop_pending & value;
            uint32_t engines = primary_direct_map(cleared, 0, true);
            s->engine150c_direct_stop_pending &= ~value;
            s->engine150c_direct_stop_done &= ~engines;
            /* Old reset-idle causes own no newly committed latch. Keep
             * pending until original W1C, without cancelling a new stream. */
            s->engine150c_latched &= ~(engines & ~s->primary_idle_direct_done);
            s->primary_idle_direct_done &= ~engines;
            s->engine150c_direct_stop_acks += !!cleared;
            engine150c_stop_irq_update(s);
        }
    } else if ((addr == 0x150c0000 || addr == 0x150c0004 || addr == 0x150c0014) &&
               value && !(value & ~allowed_engines)) {
        /* Selective reset/release/ack from original ISR. Broad initialization
         * pulses still use the preexisting configuration contract. */
        if (size != 4 || (value & ~s->engine150c_stop_done)) {
            goto invalid;
        }
        if (addr == 0x150c0000) {
            s->engine150c_stop_reset_asserted |= value;
            if (value & 2) {
                s->engine150c_bit2_pending = 0;
                s->engine150c_bit6_pending = 0;
                engine150c_stop_irq_update(s);
            }
        } else if (addr == 0x150c0004) {
            if (value & ~s->engine150c_stop_reset_asserted) {
                goto invalid;
            }
            s->engine150c_stop_reset_released |= value;
        } else {
            uint32_t pending = engine150c_stop_causes(value);
            if ((value & ~s->engine150c_stop_reset_released) ||
                (value & s->engine_150c_init[0x18 / 4]) ||
                (pending & s->engine150c_stop_pending)) {
                goto invalid;
            }
            s->engine150c_stop_done &= ~value;
            s->engine150c_stop_reset_asserted &= ~value;
            s->engine150c_stop_reset_released &= ~value;
            s->engine150c_latched &= ~value;
            s->engine150c_stop_acks++;
        }
        s->engine_150c_init[(addr & 0xffff) / 4] = value;
    } else {
        return false;
    }
    fprintf(stderr, "Z9_150C_STOP cpu=%d pc=%" PRIx64 " addr=%" HWADDR_PRIx " value=%" PRIx64
            " requested=%x stopped=%x pending=%x active=%x; no pixel work\n",
            current_cpu ? current_cpu->cpu_index : -1,
            current_cpu ? ARM_CPU(current_cpu)->env.pc : 0,
            addr, value, s->engine150c_stop_requested, s->engine150c_stop_done,
            s->engine150c_stop_pending, s->engine150c_active);
    return true;
invalid:
    if (addr==0x150c000c && s->video_forced_stop_model && (value&0xc000)) {
        s->video_stop_reject_valid=true;s->video_stop_reject_value=value;
        s->video_stop_reject_size=size;s->video_stop_reject_descriptor=video_raw_descriptor(s);
        s->video_stop_reject_route=s->video_raw_transport_model;
        s->video_stop_reject_active=s->engine150c_active;
        s->video_stop_reject_requested=s->engine150c_stop_requested;
        s->video_stop_reject_done=s->engine150c_stop_done;
        s->video_stop_reject_direct_done=s->engine150c_direct_stop_done;
        s->video_stop_reject_allowed=allowed_engines;
        fprintf(stderr,"Z9_VIDEO_STOP_REJECT value=%" PRIx64 " size=%u descriptor=%u route=%u active=%x requested=%x done=%x direct=%x allowed=%x\n",
            value,size,s->video_stop_reject_descriptor,s->video_stop_reject_route,
            s->video_stop_reject_active,s->video_stop_reject_requested,s->video_stop_reject_done,
            s->video_stop_reject_direct_done,s->video_stop_reject_allowed);
    }
    unknown_access(s, addr, value, size, true);
    return true;
}


/* Native647: frame3 really completed and was stopped; its END causes
 * remain masked when the original driver commits/starts frame4. An old
 * masked notification does not own the idle input engine. Preserve W1C
 * causes and ACK counts; only a real next input can create another frame. */
uint32_t primary_masked_capture_end_restart(NikonZ9State *s, uint64_t value)
{
    /* Idle-generation END remains owned by its original cleanup pulse.
     * Native649 proved that consuming its overlapping unit4 here breaks
     * the queued-start reset invariant after a real earlier exposure. */
    uint32_t done=s->engine150c_direct_stop_done & value & ~s->primary_idle_direct_done;
    if (!s->primary_reset_queued_start_model || !value || (value&~UINT64_C(0x401e)) || !done ||
        s->primary_reset_stage ||
        s->engine150c_stop_requested || s->engine150c_stop_done ||
        s->primary_d980_single_armed || s->primary_d980_pending ||
        s->raw_primary_pending || s->raw_source_pending ||
        !s->primary_d980_single_frames ||
        (s->primary_d980_input_epoch!=s->primary_d980_single_epoch &&
         s->primary_d980_input_epoch!=s->primary_empty_capture_epoch)) { return 0; }
    uint32_t p0=primary_direct_map(done,0,false),p1=primary_direct_map(done,1,false);
    if ((s->engine150c_direct_stop_pending&p0)!=p0 ||
        (s->engine150c_direct_stop_pending1&p1)!=p1 ||
        (s->engine_150c_init[0x200/4]&p0) || (s->engine_150c_init[0x20c/4]&p1)) { return 0; }
    return done;
}


bool engine150c_control_write(NikonZ9State *s, hwaddr addr,
                                     uint64_t value, unsigned size)
{
    if (!s->engine150c_control_model || !s->bootstrap_fixtures ||
        (addr != 0x150c0064 && addr != 0x150c0008)) {
        return false;
    }
    /* Native 40c1fb40 writes request&7ff7f at +64, then request at +8.
     * Model the observed initial upper/e pair (bits 1/2), its second
     * instances (bits16/17; checkpoint126/trial003), and with a separate
     * opt-in, the first 150d bank (bit3). A commit
     * takes a configuration snapshot; enable waits for external work.
     * No data has arrived here: there is no DMA, status or completion IRQ.
     * The latch timing is a functional assumption, not hardware timing. */
    /* Native 40c1fb40 skips +64 for an empty mask, but still writes +8=0.
     * Native 149/on002 reaches this at 40c1fb58 from 40caf478. Selecting no
     * engines is a functional no-op: retain configuration, active/stop state,
     * counters and IRQs. Zero standalone commits at +64 remain unsupported. */
    if (size == 4 && addr == 0x150c0008 && value == 0) {
        fprintf(stderr, "Z9_150C_EMPTY_ENABLE cpu=%d pc=%" PRIx64
                " addr=%" HWADDR_PRIx "; no state/data/event change\n",
                current_cpu ? current_cpu->cpu_index : -1,
                current_cpu ? ARM_CPU(current_cpu)->env.pc : 0, addr);
        return true;
    }
    uint32_t retired=primary_masked_capture_end_restart(s,value);
    uint32_t allowed = s->engine150d_control_model ? 0x33f0e : 0x33f06;
    if (s->primary_parameter_control_model) {
        allowed |= 0x40071;
    }
    if (s->primary_d980_stream_model) { allowed |= 0x4000; }
    if (s->config150d_model) { allowed |= 0x8000; }
    /* z63-still-capture: a unit whose direct stop is unacknowledged may
     * be committed and enabled again; its old cause owns no new latch. The
     * newer source admits one narrow case of this itself (retired, from
     * primary_masked_capture_end_restart: units 0x401e of a queued-start
     * reset after a real frame); that case keeps its own ownership rules
     * and only the rest is this tree's. */
    uint32_t z63_redone = s->z63_still ?
        (value & s->engine150c_direct_stop_done & ~retired) : 0;
    if (size != 4 || !value || (value & ~allowed) ||
        s->primary_reset_stage ||
        (primary_empty_end_causes(value) & s->primary_empty_end_pending) ||
        (addr == 0x150c0008 && (value & s->engine150c_active)) ||
        (s->engine150c_stop_model &&
         (value & (s->engine150c_stop_requested | s->engine150c_stop_done |
                   (s->engine150c_direct_stop_done &
                    ~(s->primary_idle_direct_done | retired | z63_redone)))))) {
        unknown_access(s, addr, value, size, true);
        return true;
    }
    s->primary_idle_direct_done |= z63_redone;
    if (addr == 0x150c0064) {
        /* Native 40c1fb60 also submits shadow
         * tables while the engine is active. Functional immediate latch;
         * no extra start, input, frame boundary or completion inferred. */
        if (value & ~s->engine150c_configured) {
            unknown_access(s, addr, value, size, true);
            return true;
        }
        if ((value & 0x4000) && !s->primary_d980_submits) {
            unknown_access(s, addr, value, size, true);
            return true;
        }
        if (value & 0x40071) {
            /* Native200's exact40061 request selects19d,19c,194 and
             * second150d. First19b is supported only as a diagnostic
             * independently configured/submitted bank. Validate all
             * selected submissions before mutating ANY legacy latch. */
            if (((value & 1) && !s->primary19d_submits) ||
                ((value & 0x10) && !s->primary19bc_submits[0]) ||
                ((value & 0x20) && !s->primary19bc_submits[1]) ||
                ((value & 0x40) && !s->primary194_submits) ||
                ((value & 0x40000) && !s->secondary150d_submits)) {
                unknown_access(s, addr, value, size, true);
                return true;
            }
        }
        if (value & 2) {
            memcpy(s->engine150c_upper_latched, s->engine_150c_upper_fields,
                   sizeof(s->engine150c_upper_latched));
            memcpy(s->engine150c_table_latched, s->engine_150c_upper_table,
                   sizeof(s->engine150c_table_latched));
            memcpy(s->engine150c_lut_latched, s->engine_150c_upper_lut,
                   sizeof(s->engine150c_lut_latched));
            memcpy(s->engine150c_primary_latched, s->engine_150c_primary,
                   sizeof(s->engine150c_primary_latched));
            for (unsigned ch = 0; ch < 6; ch++) {
                unsigned bank = s->engine_150c_upper_bank[ch] * 2;
                s->engine150c_upper_targets[ch] = s->engine_150c_upper_addresses[ch][bank] |
                    ((uint64_t)s->engine_150c_upper_addresses[ch][bank + 1] << 32);
            }
        }
        if (value & 4) {
            memcpy(s->engine150c_e_latched, s->engine_150ce_config,
                   sizeof(s->engine150c_e_latched));
            memcpy(s->engine150ce_parameters_latched[0], s->engine150ce_parameters[0],
                   sizeof(s->engine150ce_parameters[0]));
            unsigned bank = s->engine_150ce_config[1];
            for (unsigned ch = 0; ch < 4; ch++) {
                unsigned index = 6 + bank * 8 + ch * 2;
                s->engine150c_e_targets[ch] = s->engine_150ce_config[index] |
                    ((uint64_t)s->engine_150ce_config[index + 1] << 32);
            }
        }
        if (value & 0x10000) {
            /* 40cad458 selects the second configuration object for
             * request10000. 40caf4bc -> 40c1fb40 submits/starts30000.
             * Same functional immediate latch assumption as first pair. */
            memcpy(s->engine150c_second_latched, s->engine_150c_second_fields,
                   sizeof(s->engine150c_second_latched));
            memcpy(s->engine150c_second_table_latched, s->engine_150c_second_table,
                   sizeof(s->engine150c_second_table_latched));
            memcpy(s->engine150c_second_lut_latched, s->engine_150c_second_lut,
                   sizeof(s->engine150c_second_lut_latched));
            memcpy(s->engine150c_second_primary_latched, s->engine_150c_second_primary,
                   sizeof(s->engine150c_second_primary_latched));
            for (unsigned ch = 0; ch < 6; ch++) {
                unsigned bank = s->engine_150c_second_bank[ch] * 2;
                s->engine150c_second_targets[ch] = s->engine_150c_second_addresses[ch][bank] |
                    ((uint64_t)s->engine_150c_second_addresses[ch][bank + 1] << 32);
            }
        }
        if (value & 0x20000) {
            /* 40cac4f0 selects the 150ce400 object for request20000. */
            memcpy(s->engine150c_second_e_latched, s->engine_150ce_second_config,
                   sizeof(s->engine150c_second_e_latched));
            memcpy(s->engine150ce_parameters_latched[1], s->engine150ce_parameters[1],
                   sizeof(s->engine150ce_parameters[1]));
            unsigned bank = s->engine_150ce_second_config[1];
            for (unsigned ch = 0; ch < 4; ch++) {
                unsigned index = 6 + bank * 8 + ch * 2;
                s->engine150c_second_e_targets[ch] = s->engine_150ce_second_config[index] |
                    ((uint64_t)s->engine_150ce_second_config[index + 1] << 32);
            }
        }
        if (value & 0x100) {
            /* 40cac944 configures the 150ce800 object using request100;
             * 40cac908 tail-calls original submit/start with bit8.
             * Six packing functions plus two flags; no image processing. */
            memcpy(s->engine150cea_latched, s->engine_150cea_flags,
                   sizeof(s->engine150cea_latched));
            memcpy(s->engine150cea_config_latched, s->engine150cea_config,
                   sizeof(s->engine150cea_config_latched));
        }
        if (value & 0x200) {
            /* Original 40cac74c configures D5 and requests bit9;
             * 40cac714 starts via 40c1fb40. Configuration latch only. */
            memcpy(s->engine150d5_config_latched, s->engine150d5_config,
                   sizeof(s->engine150d5_config_latched));
        }
        if (value & 0x400) {
            /* Original 40cacb60/40cacb28: D51 configuration/start. */
            memcpy(s->engine150d51_config_latched, s->engine150d51_config,
                   sizeof(s->engine150d51_config_latched));
        }
        if (value & 0x800) {
            /* Original 40cace38/40cace00: D52 configuration/start. */
            memcpy(s->engine150d52_config_latched, s->engine150d52_config,
                   sizeof(s->engine150d52_config_latched));
        }
        if (value & 0x1000) {
            /* 40cb08cc configures object1a1, 40cb0878 starts bit12.
             * Include the separately based LUT and both address banks.
             * Snapshot only: status/result reads remain unimplemented. */
            memcpy(s->engine150d6_config_latched, s->engine150d6_config,
                   sizeof(s->engine150d6_config_latched));
        }
        if (value & 0x2000) {
            /* 40cb0d78/40cb0d24: independent object1a2, request bit13. */
            memcpy(s->engine150d8_config_latched, s->engine150d8_config,
                   sizeof(s->engine150d8_config_latched));
        }
        if (value & 8) {
            /* 40cb11d8(selector=8) configures 150d0000, then 40caf478
             * invokes original 40c1fb40 with bit3. Snapshot only this bank;
             * 150d2000 and other parent request bits remain unsupported.
             * The latch timing is functional, not a recovered frame edge. */
            memcpy(s->config150d_latched, s->config150d_words[0],
                   sizeof(s->config150d_latched));
            s->config150d_commits++;
        }
        if (value & 0x40071) {
            if (value & 1) {
                memcpy(s->primary_parameter19d_latched, s->primary19d_submitted_words,
                       sizeof(s->primary_parameter19d_latched));
            }
            for (unsigned bank = 0; bank < 2; bank++) {
                if (value & (bank ? 0x20 : 0x10)) {
                    memcpy(s->primary_parameter19bc_latched[bank], s->primary19bc_submitted_words[bank],
                           sizeof(s->primary_parameter19bc_latched[bank]));
                }
            }
            if (value & 0x40) {
                memcpy(s->primary_parameter194_latched, s->primary194_submitted_words,
                       sizeof(s->primary_parameter194_latched));
            }
            if (value & 0x40000) {
                memcpy(s->primary_parameter150d_latched, s->secondary150d_submitted,
                       sizeof(s->primary_parameter150d_latched));
            }
            s->primary_parameter_commits++;
        }
        if (value & 0x8000) {
            memcpy(s->engine150d9a_latched, s->engine150d9a_config,
                   sizeof(s->engine150d9a_latched));
        }
        if (value & 0x4000) {
            memcpy(s->primary_d980_latched, s->primary_d980_submitted,
                   sizeof(s->primary_d980_latched));
            s->primary_d980_slot = 0;
        }
        s->engine150c_latched |= value;
        s->engine150c_commits++;
    } else {
        if ((value & ~s->engine150c_latched) ||
            ((value & 0x4000) && !primary_d980_ready(s) && !video_raw_descriptor(s))) {
            unknown_access(s, addr, value, size, true);
            return true;
        }
        if (retired) {
            s->engine150c_direct_stop_done &= ~retired;
            s->primary_masked_end_restarts++;
        }
        s->primary_reset_previous_units &= ~value;
        s->engine150c_active |= value;
        if (s->z63_still && (value & 0x4000)) {
            /* z63-still-capture: each still re-arms the writer's done
             * status; this image never acknowledges group1 bit 26. */
            s->primary_d980_pending = 0;
            engine150c_stop_irq_update(s);
        }
        if (s->primary_d980_single_model && (value & 0x4000) && !video_raw_descriptor(s)) {
            bool prepared = s->primary_d980_prepared;
            bool source200_seen = s->z63_still && s->z63_still_source200_seen &&
                                  !s->z63_still_window_consumed;
            s->primary_d980_prepared = false;
            s->z63_still_source200_seen = false;
            if (s->z63_still) {
                s->z63_still_window_consumed = true;
            }
            primary_d980_single_cancel(s);
            s->primary_d980_input_epoch++;
            if (s->primary_d980_prepared_start_model && prepared &&
                (!s->event_timing_active || s->primary_d980_live_single_model)) {
                s->primary_d980_prepared_starts++;
                s->primary_d980_single_source200_latched = source200_seen;
                primary_d980_single_arm(s);
            }
        }
        s->engine150c_starts++;
        if (value & 0x40071) {
            s->primary_parameter_starts++;
        }
    }
    fprintf(stderr, "Z9_150C_CONTROL addr=%" HWADDR_PRIx " value=%" PRIx64
            " latched=%x active=%x; waiting for input, no DMA/completion\n",
            addr, value, s->engine150c_latched, s->engine150c_active);
    statistics_update(s);
    return true;
}


void primary_capture_deferred_try(NikonZ9State *s)
{
    if (!s->primary_capture_deferred || s->primary_reset_stage ||
        s->primary_d980_single_armed || !s->primary_d980_single_epoch ||
        s->primary_capture_deferred_epoch != s->primary_d980_input_epoch ||
        s->primary_d980_single_epoch != s->primary_d980_input_epoch ||
        !s->primary_d980_frames || (s->event_pending_1508 & 1)) { return; }
    /* Original channel W1C reaches this point only after the DMA. Reuse the
     * existing complete-frame drain and its shared-cause ownership checks. */
    s->primary_capture_deferred = false;
    engine150c_stop_write(s, 0x150c000c, 0x401e, 4);
}


uint32_t engine150c_primary_mask(unsigned off)
{
    /* Eleven original leaf setters, 40c1d73c..40c1ebdc, reached through
     * non-NULL slots of 40cad458. Sparse configuration retention only.
     * Masks describe bits these pinned instructions can produce, NOT
     * a recovered hardware register specification or pixel operation.
     * Independent layouts and relocated original execution are in
     * engine150c_primary_reference.py / check_engine150c_primary.py. */
    static const uint32_t first[] = {
        0x7fffff, 0, 0x1ff00ff, 0x3fff3fff, 1, 1,
        0x3fff3fff, 0x3fff3fff, 0x3fff3fff, 0x07070707,
        0x1fff1fff, 0x1fff1fff, 0x1fff1fff, 0x1fff1fff,
        0x3fff3fff, 0x3fff3fff, 0x3fff3fff, 0x3fff3fff,
        0x07ff07ff, 0x07ff07ff, 0x07070707,
        0x1fff1fff, 0x1fff1fff, 0x1fff1fff, 0x1fff1fff,
        0x3fff3fff, 0x3fff3fff, 0x3fff3fff, 0x3fff3fff,
        0x07ff07ff, 0x07ff07ff,
        0xff3fff, 0x1fff01ff, 0x3fff3fff, 0x1fff01ff, 0x3fff3fff,
        0xf, 0x1ff01ff, 0xff0001, 0xf, 0x7fff7fff, 0x7fff7fff,
        0x1fff1fff, 0x1fff1fff, 0xff, 0x31fff,
    };
    static const uint32_t field708[] = {
        7, 0xff, 0x1fff1fff, 0x1fff, 0x3fff, 0xffff, 0x1ffff, 0x30003,
    };
    /* Native-152-003 populated caller slot +30 for the first time.
     * 40c1dd28..40c1df08 writes these 22 packed configuration words.
     * Input bit bounds only; no data processing or completion inferred. */
    static const uint32_t field728[] = {
        0x3fff3fff, 7, 0x1ff01ff, 3, 3, 0x3fff, 0xff, 0x3fff,
        0x7fff7fff, 0x7fff7fff, 0x7fff7fff, 0x7fff7fff,
        0x7fff7fff, 0x7fff7fff, 0x7fff7fff, 0x7fff7fff,
        0x1ff, 0x3ff03ff, 0x3ff03ff, 0x3ff03ff, 0x3ff03ff, 0x3fff7fff,
    };
    static const uint32_t field780[] = {
        0x3fffff, 0x3fffff, 0x3fffff, 0x3fffff, 0x1fff1fff, 0x1fff1fff,
        7, 0x70007, 0x70007, 0x1fff1fff, 0x1fff1fff, 0x1fff1fff, 0x1fff1fff,
        0x3fff3fff, 0x3fff3fff, 0x3fff3fff, 0x3fff3fff,
        0x3fffff, 0x3fffff, 0x3fffff, 0x3fffff, 0x1fff1fff, 0x1fff1fff,
    };
    static const uint32_t field900[] = {
        0x3fff3fff, 0x3fff7fff, 0x3001f, 0x3ff001f, 0x3ff, 0x1fff,
        0x30007, 0x30007, 0x30101, 0x7fff, 0x1ff01ff, 0x1ff01ff,
        0x1ff01ff, 0x1ff01ff, 0x1ff01ff, 0x1ff01ff, 0x1ff,
    };
    if (off & 3) {
        return 0;
    }
    if (off < sizeof(first)) {
        return first[off / 4];
    }
    /* Native-152-004 reached root slots +80/+88: 40c1e5f0 and
     * 40c1e750. Eleven nine-word blocks in each of four channels;
     * the final word of each block contains one unsigned halfword. */
    if (off == 0xb8) {
        return 0x1fff3fff;
    }
    if (off >= 0xbc && off <= 0xd4) {
        return UINT32_MAX;
    }
    if (off >= 0xd8 && off <= 0x704) {
        return ((off - 0xd8) / 4) % 9 == 8 ? 0xffff : UINT32_MAX;
    }
    /* Original Z9 40c1df0c / ZR40e1e654: three bounded12-bit
     * halfwords plus one unmasked byte at caller slot+38. Retention
     * only, with independent first/second instance latch storage. */
    if (off == 0x7dc) { return 0x0fff0fff; }
    if (off == 0x7e0) { return 0x0fff00ff; }
    if (off == 0x7e4) {
        return 7;
    }
    if (off >= 0x7e8 && off <= 0x80c) {
        return UINT32_MAX;
    }
    if (off == 0x810) {
        return 0x3fff7fff;
    }
    if (off == 0x814) {
        return 0xff;
    }
    if (off >= 0x708 && off < 0x708 + sizeof(field708)) {
        return field708[(off - 0x708) / 4];
    }
    if (off >= 0x728 && off < 0x728 + sizeof(field728)) {
        return field728[(off - 0x728) / 4];
    }
    if (off >= 0x780 && off < 0x780 + sizeof(field780)) {
        return field780[(off - 0x780) / 4];
    }
    if (off >= 0x900 && off < 0x900 + sizeof(field900)) {
        return field900[(off - 0x900) / 4];
    }
    if ((off >= 0x944 && off <= 0x1318) ||
        (off >= 0x1a00 && off <= 0x1afc)) {
        /* Seven 90-word coefficient banks and four 16-word banks. */
        return UINT32_MAX;
    }
    /* Original Z9 40c1e4f4 / ZR40e1ec3c packs two arrays of
     * 144 uint16 values into 72 words each. Sparse retention only. */
    if (off >= 0x1b00 && off < 0x1d40) { return UINT32_MAX; }
    if (off == 0x131c) {
        return 0xf9f1f;
    }
    if (off == 0x1320) {
        return 0x70007;
    }
    if (off == 0x1438) {
        return 0x3fff3fff;
    }
    if (off >= 0x143c && off <= 0x14e0) {
        /* Six seven-word banks. Word 4 is sign-extended int16;
         * word 5 combines a 17-bit field and an unmasked byte. */
        return ((off - 0x143c) / 4) % 7 == 5 ? 0xff01ffff : UINT32_MAX;
    }
    if (off >= 0x14e4 && off <= 0x14f0) {
        return UINT32_MAX;
    }
    switch (off) {
    case 0x14f4: return 0x3fff7fff;
    case 0x14f8: return 0x3fff03ff;
    case 0x14fc: return 1;
    case 0x1500: return 0xff01ff;
    case 0x1504: case 0x1508: case 0x1700: return 0xff;
    default: return 0;
    }
}


uint32_t engine150cea_mask(unsigned off)
{
    /* Six original straight-line writers 40c1c388..40c1d194. These
     * masks bound bits produced by those instructions, not documented
     * physical register capabilities. Independent monotone dataflow and
     * original RAM/MMIO tests are in engine150cea_reference.py. The
     * all-one input bound is valid because arithmetic is constant-only;
     * data-dependent operations are unsigned loads and monotone packing.
     * +1f8/+1fc are holes, +200/+204 have separate flag storage. */
    static const uint32_t masks[0x200 / 4] = {
        0x1fff1fff, 0x3fff3fff, 0x13ff, 0x3ff, 0x3ff, 0x3ff, 0x7fff, 0x7fff,
        0x7fff, 0xf3fff, 0xffffff, 0xffffff, 0xffffff, 0xffffff, 0xffffff, 0xffffff,
        0xffffff, 0xffffff, 0xffffff, 0xffffff, 0xffffff, 0xffffff, 0xffffff, 0xffffff,
        0x7f7f7f7f, 0x7f7f7f7f, 0x7f7f7f7f, 0x7f7f7f7f, 0x7f7f7f7f, 0x7f7f7f7f, 0xffffff, 0xffffff,
        0xffffff, 0xffffff, 0xffffff, 0xffffff, 0xffffff, 0xffffff, 0xffffff, 0xffffff,
        0xffffff, 0xffffff, 0xffffff, 0xffffff, 0x7f7f7f7f, 0x7f7f7f7f, 0x7f7f7f7f, 0x7f7f7f7f,
        0x7f7f7f7f, 0x7f7f7f7f, 0x3fff3fff, 0x1f1f1f, 0xffffff, 0xffffff, 0xffffff, 0xffffff,
        0xffffff, 0xffffff, 0xffffff, 0xffffff, 0xffffff, 0xffffff, 0xffffff, 0xffffff,
        0xffffff, 0xffffff, 0x7f7f7f7f, 0x7f7f7f7f, 0x7f7f7f7f, 0x7f7f7f7f, 0x7f7f7f7f, 0x7f7f7f7f,
        0xffffff, 0xffffff, 0xffffff, 0xffffff, 0xffffff, 0xffffff, 0xffffff, 0xffffff,
        0xffffff, 0xffffff, 0xffffff, 0xffffff, 0xffffff, 0xffffff, 0x7f7f7f7f, 0x7f7f7f7f,
        0x7f7f7f7f, 0x7f7f7f7f, 0x7f7f7f7f, 0x7f7f7f7f, 0x3fff3fff, 0x1f1f1f, 0x1fff1fff, 0x3fff1fff,
        0x7fffff, 0x1f1f1f1f, 0x1f1f1f1f, 0x1f1f1f1f, 0x1f1f1f1f, 0x7f7f7f7f, 0x7f7f7f7f, 0x7f7f7f7f,
        0x7f7f7f7f, 0x7f7f7f7f, 0x7f7f7f7f, 0x1f1f1f1f, 0x1f1f1f1f, 0x1f1f1f1f, 0x1f1f1f1f, 0x7f7f7f7f,
        0x7f7f7f7f, 0x7f7f7f7f, 0x7f7f7f7f, 0x7f7f7f7f, 0x7f7f7f7f, 0x1fff, 0x13ff, 0x7fff,
        0x7fff, 0x7fff, 0x777771f, 0x3ff03ff, 0x3ff001f, 0xff, 0, 0,
    };
    return off < sizeof(masks) && !(off & 3) ? masks[off / 4] : 0;
}


uint32_t engine150ce_parameter_mask(unsigned off)
{
    /* Original 40c1b694..40c1b92c and 40c1b960. Object192/193
     * use bases150ce000/150ce400. Configuration retention only;
     * +100/+104/+108 are result getters and remain unsupported.
     * RMW +10 preserves earlier demonstrated low20 bits; no
     * physical meaning is assigned to these packed coefficients. */
    static const uint32_t masks[] = {
        0x3fff, 0x1ff, 1, 0xff, 0xfffff, 0x1f1f, 0x1f, 0x3fff,
        0xffffff, 0x3fff3fff, 0x3fff3fff, 0x3fff3fff, 0x3fff,
        0xffff, 0xfff, 0x3ff03ff, 0x3ff03ff, 0x3ff03ff, 0x3ff,
        0xffff, 0x1f1f1f1f, 0x1f, 0xff, 0xf, 0xf, 0xff, 7, 7,
    };
    if (off & 3) {
        return 0;
    }
    if (off < sizeof(masks)) {
        return masks[off / 4];
    }
    return off == 0x10c ? 1 : 0;
}


uint32_t engine150d6_mask(unsigned off)
{
    /* Original object1a1: +8 base150d6000, +10 base150d6800.
     * 40c2086c..40c20d4c plus 40c20df4; original writer bounds,
     * not a claim about physical reserved-bit behavior. */
    static const uint32_t low_masks[] = {
        1, 0xffffff, 0xffffff, 0x1ffffff, 0x1ffffff, 0x3fff, 0x1fff, 0x3fff,
        0xfffff, 0x1fff, 0xfffff, 0x3fff, 0x1fff, 0x7fff, 0x7fff, 0x7fff,
        0x1fff, 0x1fff, 0x1fff, 0xffff, 0, 0x3fff, 0x7ffffff, 0xff,
        0x1fff, 0x1fff, 0x3ff, 0x3ff, 0x1fff3fff, 0xf, 0xff,
    };
    if (off & 3) {
        return 0;
    }
    if (off < sizeof(low_masks)) {
        return low_masks[off / 4];
    }
    if ((off >= 0x150 && off <= 0x18c) ||
        (off >= 0x250 && off <= 0x28c)) {
        /* Pretranslated addresses, copied without 4118a83c call. */
        return off & 4 ? 0xf : UINT32_MAX;
    }
    if ((off >= 0x800 && off <= 0xa44) ||
        (off >= 0xc00 && off <= 0xe3c)) {
        return 0x3ff03ff;
    }
    if ((off >= 0x1000 && off <= 0x11fc) ||
        (off >= 0x1400 && off <= 0x15fc)) {
        return 0x1fff1fff;
    }
    switch (off) {
    case 0x108: case 0x208: return 0xffff;
    case 0x114: case 0x140: case 0x144: case 0x148: case 0x14c: return 0xff;
    case 0x118: case 0x13c: return 1;
    case 0x124: return 0x7f;
    case 0xe40: return 0x3ff;
    case 0x1200: case 0x1600: return 0x1fff;
    default: return 0;
    }
}


uint32_t engine150d8_mask(unsigned off)
{
    /* Object1a2, original 40c20e68..40c21584. The lookup base is +800;
     * control0 RMW preserves bits not supplied by these writers, while
     * zero-reset model admits only the demonstrated bits0/2/3/4. */
    static const uint32_t low_masks[] = {
        0x1d, 0x7ff, 0x7ff, 0x3fff, 0x1fff, 0x3fff, 0x3fff, 0x3fff,
        0x3fff, 0x1fff, 0x1fff, 0x1fff, 0x1fff, 0xfff, 0xfff, 0xfff,
        0xfff, 0xffff, 0xffff, 0x7ff, 0x7ff, 0x7ff, 0xffff, 0x1fff3fff,
        0x3fff, 0x1fff, 0x3fff, 0x3fff, 0x1fff, 0x3fff, 0x3fff, 0x3fff,
        0xfff, 0xfff, 0xfff, 0xfff, 0x7ffffff, 0xfffff, 0xff, 0x7fff,
        0x3fff, 0x7ff, 0x7ff, 0xfff, 0xfff, 0xff,
    };
    if (off & 3) {
        return 0;
    }
    if (off < sizeof(low_masks)) {
        return low_masks[off / 4];
    }
    if ((off >= 0x150 && off <= 0x18c) ||
        (off >= 0x250 && off <= 0x28c)) {
        return off & 4 ? 0xf : UINT32_MAX;
    }
    if (off >= 0x800 && off <= 0x9c4) {
        return 0xfff0fff;
    }
    if ((off >= 0xa00 && off <= 0xc44) ||
        (off >= 0xd00 && off <= 0xf3c)) {
        return 0x3ff03ff;
    }
    if ((off >= 0x1000 && off <= 0x11fc) ||
        (off >= 0x1300 && off <= 0x14fc)) {
        return 0x1fff1fff;
    }
    switch (off) {
    case 0x108: return 0x3fff;
    case 0x114: case 0x140: case 0x144: case 0x148: case 0x14c: return 0xff;
    case 0x118: case 0x13c: return 1;
    case 0x124: return 0x7f;
    case 0x9c8: return 0xfff;
    case 0xf40: return 0x3ff;
    case 0x1200: case 0x1500: return 0x1fff;
    default: return 0;
    }
}


int engine1518_instance(NikonZ9State *s, hwaddr addr, unsigned size,
                               unsigned *off)
{
    static const hwaddr bases[] = { 0x15180000, 0x15182000, 0x151c0000 };
    if (!s->bootstrap_fixtures || size != 4 || (addr & 3)) {
        return -1;
    }
    for (unsigned i = 0; i < ARRAY_SIZE(bases); i++) {
        if (addr >= bases[i] && addr < bases[i] + 0x2000) {
            *off = addr - bases[i];
            return i;
        }
    }
    return -1;
}


uint32_t engine1518_mask(unsigned off)
{
    if (off < 0x100) {
        switch (off) {
        case 0x08: return UINT32_MAX; /* event selection; not a DMA address */
        case 0x1c: case 0x34: case 0x40: case 0x50: case 0x58:
        case 0x5c: case 0x6c: return 1;
        case 0x28: case 0x2c: case 0x4c: case 0xc0: return 0xff;
        case 0x44: case 0x48: case 0x54: case 0xbc: return 3;
        case 0x60: case 0x64: case 0x70: case 0x74: return 15;
        case 0x68: case 0x78: return 7;
        case 0x7c: case 0x98: case 0xa0: case 0xa8: return 0x3fff;
        case 0x80: return 0x7fff7fff;
        case 0x88: case 0x8c: case 0xb0: case 0xb4: case 0xb8: return 0xffff;
        case 0x9c: case 0xa4: case 0xac: return 0x3fff3fff;
        case 0xc4: case 0xd4: return 0x33;
        case 0xd8: return 0x7ff;
        default: return 0;
        }
    }
    switch (off & 0x3ff) {
    case 0x100: case 0x108: case 0x110: case 0x118: case 0x120:
    case 0x148: case 0x154: case 0x158: case 0x15c: case 0x160:
    case 0x164: case 0x168: case 0x16c: case 0x170: case 0x174:
    case 0x178: case 0x17c: case 0x198: case 0x19c: case 0x1a4:
    case 0x1a8: case 0x1b0: case 0x1b4: case 0x1b8: case 0x1bc:
    case 0x1c0: case 0x1c4: case 0x1c8: case 0x1cc: case 0x1d0:
    case 0x1d4: case 0x1d8: case 0x1dc: case 0x1e0: return UINT32_MAX;
    case 0x104: return 0x3000000f;
    case 0x10c: case 0x114: case 0x11c: case 0x124: case 0x14c: return 15;
    case 0x144: return 0x7ff;
    case 0x150: case 0x180: case 0x184: return 0x0fff0fff;
    case 0x188: case 0x18c: return 0x07ff07ff;
    case 0x190: return 0x03ff03ff;
    case 0x1a0: case 0x1ac: return 0x01ff01ff;
    case 0x200: case 0x204: return 0x3ffff;
    case 0x208: return 0x3fffffff;
    case 0x20c: return 15;
    case 0x210: case 0x214: case 0x218: case 0x21c: return 0x1fffff;
    default: return 0;
    }
}


void engine1518_update_irq(Z9Engine1518 *e)
{
    /* 40c95878/f8 explicitly enables the five internal event bits. */
    e->irq_level = e->irq && (e->pending & e->config[8 / 4]);
    if (e->irq) {
        qemu_set_irq(e->irq, e->irq_level);
    }
}


bool engine1518_read(NikonZ9State *s, hwaddr addr, unsigned size,
                            uint64_t *value)
{
    unsigned off;
    int i = engine1518_instance(s, addr, size, &off);
    if (i < 0) {
        return false;
    }
    if (off == 0x10) {
        *value = s->engine1518[i].pending;
        return true;
    }
    if (engine1518_mask(off)) {
        *value = s->engine1518[i].config[off / 4];
        return true;
    }
    return false;
}


bool engine1518_write(NikonZ9State *s, hwaddr addr, uint64_t value,
                             unsigned size)
{
    static const uint8_t selectors[] = { 0, 8, 1, 9, 2, 10, 3, 11 };
    unsigned off;
    int i = engine1518_instance(s, addr, size, &off);
    if (i < 0) {
        return false;
    }
    Z9Engine1518 *e = &s->engine1518[i];
    if (s->raw_pipeline_model && off == 0x18 && i != 1) {
        /* Original 40c0acf0 requests drain; ISR40c0a978 passes raw status
         * to40c967d8, whose bit22 branch reports the driver's stop event.
         * All modeled pixel writes finish before control returns to QEMU. */
        if (value != 1 || !e->reset_pulses) {
            goto invalid;
        }
        if (s->capture_nv16_model && i == 0) { capture_nv16_cancel(s); }
        e->config[0x30 / 4] = 0;
        if (!(e->pending & (1u << 22))) {
            e->drains++;
        }
        e->pending |= 1u << 22;
        engine1518_update_irq(e);
        fprintf(stderr, "Z9_1518_DRAIN instance=%d pending=%x mask=%x\n",
                i, e->pending, e->config[8 / 4]);
        return true;
    }
    if (s->raw_pipeline_model && off == 0x30) {
        /* Original 40c0acd4/ace4 enable/disable the source gate. */
        if (value > 1 || !e->reset_pulses) {
            goto invalid;
        }
        if (!value && e->config[off / 4] && i != 1) {
            /* 40c9657c closes the gate and waits for OS flag4. The
             * original40c9688c callback maps raw bit21 to that flag.
             * Pixel transfers are synchronous, so none remain in flight.
             * This normal completion is distinct from forced drain bit22. */
            e->pending |= 1u << 21;
        }
        if (value && !e->config[off / 4]) {
            e->z63_frames = 0;          /* z63-lv-frame-done */
        }
        e->config[off / 4] = value;
        if (s->capture_nv16_model && i == 0) {
            if (value) { capture_nv16_try(s); }
            else { capture_nv16_cancel(s); }
        }
        engine1518_update_irq(e);
        fprintf(stderr, "Z9_1518_GATE instance=%d value=%" PRIu64 "\n", i, value);
        return true;
    }
    if (off == 0xc) {
        /* Original ISR 40c0a978 reads +10 then echoes it to +c. */
        if (e->pending & value & (1u << 22)) {
            e->drain_acks++;
        }
        uint32_t completed = e->pending & 0x08100000;
        if (i==2 && s->video_secondary_source_end_model && (e->pending&value&0x20000000)) {
            s->video_secondary_source_acks++;s->video_secondary_source_group=0;
        }
        if (i==0 && s->video_source_end_model && (e->pending&value&0x20000000)) {
            s->video_source_group_acks++;s->video_source_group_transfers=0;
        }
        e->pending &= ~value;
        if (s->raw_pipeline_151c_completion_model &&
            (i == 2 || (i == 0 && s->engine151_video_stream_model)) && completed &&
            !(e->pending & 0x08100000)) {
            e->stream_acks++;
        }
        engine1518_update_irq(e);
        return true;
    }
    if (off == 0x14 && value <= 1) {
        if (value) {
            if (s->capture_nv16_model && i == 0) { capture_nv16_cancel(s); }
            if (s->video_source_ram_model && i == 2) { s->video_source_ram_row = 0; }
            if (s->raw_pipeline_151c_completion_model && i == 2 &&
                (e->pending & 0x08100000)) {
                e->stream_cancelled++;
            }
            if (i==0 && s->video_source_end_model) {
                if (e->pending&0x20000000 || s->video_source_group_transfers) { s->video_source_group_cancels++; }
                s->video_source_group_transfers=0;
            }
            if (i==2 && s->video_secondary_source_end_model) {
                if (e->pending&0x20000000 || s->video_secondary_source_group) { s->video_secondary_source_cancels++; }
                s->video_secondary_source_group=0;
            }
            e->pending = 0;
            e->config[0x30 / 4] = 0;
            engine1518_update_irq(e);
            e->lut_selected = e->lut_low_pending = false;
            e->lut_cursor = 0;
            e->reset_pulses++;
        }
        /* Parameters survive this pulse: the original initialization sets
         * +8/+1c/+58 before calling 40c0aac0. No active work is modeled. */
        return true;
    }
    if (off == 0xf4) {
        if (e->lut_low_pending ||
            (e->lut_selected && e->lut_cursor && e->lut_cursor != 128)) {
            goto invalid;
        }
        for (unsigned bank = 0; bank < ARRAY_SIZE(selectors); bank++) {
            if (value == (unsigned)selectors[bank] << 8) {
                e->lut_bank = bank;
                e->lut_cursor = 0;
                e->lut_selected = true;
                e->config[off / 4] = value;
                return true;
            }
        }
        goto invalid;
    }
    if (off == 0xf8 || off == 0xfc) {
        /* 40c0b228 writes one selector then 128 low/high pairs. Advance
         * after the high half; retain the entire table, not just the port. */
        if (!e->lut_selected || e->lut_cursor >= 128 ||
            (off == 0xf8 ? e->lut_low_pending : !e->lut_low_pending)) {
            goto invalid;
        }
        if (off == 0xf8) {
            e->lut_low = value;
            e->lut_low_pending = true;
        } else {
            e->lut[e->lut_bank][e->lut_cursor++] = (value << 32) | e->lut_low;
            e->lut_low_pending = false;
            e->lut_entries++;
        }
        e->config[off / 4] = value;
        return true;
    }
    uint32_t mask = engine1518_mask(off);
    if (!mask) {
        return false;
    }
    if (!(value & ~mask)) {
        e->config[off / 4] = value;
        if (off == 8) {
            engine1518_update_irq(e);
        }
        return true;
    }
invalid:
    unknown_access(s, addr, value, size, true);
    return true;
}


/* 40c787c4 constructs the object (ID1fc,base15200000,callback0).
 * Original setters 40c78b4c..40c790bc establish these sparse parameters.
 * Start/drain and result words deliberately remain unsupported here. */
uint32_t engine152_mask(unsigned off)
{
    switch (off) {
    case 0x10: case 0x3c: case 0x104: case 0x108: case 0x164: case 0x168: return 1;
    case 0x20: case 0xd0: case 0xd8: case 0xdc: case 0xe4: case 0xec: case 0xf0:
    case 0x120: case 0x128: case 0x130: case 0x138: case 0x140: case 0x148:
    case 0x150: case 0x158: case 0x180: case 0x188: case 0x190: case 0x198:
    case 0x1a0: case 0x1a8: case 0x1b0: case 0x1b8: return UINT32_MAX;
    case 0x30: return 0x77777;
    case 0x40: case 0x44: case 0x54: case 0x58: case 0x5c: case 0x60:
    case 0x8c: case 0x90: case 0xb4: case 0xb8: case 0xc4: case 0xc8: return 0x3ff;
    case 0x50: case 0x94: case 0xa8: case 0xf8: return 0x1ff;
    case 0x64: case 0x68: case 0x6c: case 0x70: case 0x84: case 0x88:
    case 0xa0: case 0xa4: case 0xac: case 0xb0: case 0xbc: case 0xc0:
    case 0x100: case 0x10c: case 0x16c: return 0xff;
    case 0x74: case 0x78: case 0x7c: case 0x80: case 0x98: case 0x9c: return 0x7f;
    case 0xd4: case 0xe8: case 0x11c: case 0x17c: return 0xfff;
    case 0xe0: case 0xf4: case 0x110: case 0x114: case 0x118:
    case 0x170: case 0x174: case 0x178: return 3;
    case 0x124: case 0x144: case 0x184: case 0x1a4: return 15;
    default: return 0;
    }
}


bool engine152_read(NikonZ9State *s, hwaddr addr, unsigned size,
                           uint64_t *value)
{
    if (!s->bootstrap_fixtures || size != 4 || (addr & 3) ||
        addr < 0x15200000 || addr >= 0x15200200) {
        return false;
    }
    unsigned off = addr - 0x15200000;
    if (off == 0x24) {
        *value = s->engine152_pending; /* no event producer at this stage */
        return true;
    }
    if (off == 0 || off == 4 || engine152_mask(off)) {
        *value = s->engine152_config[off / 4];
        return true;
    }
    return false;
}


bool engine152_write(NikonZ9State *s, hwaddr addr, uint64_t value,
                            unsigned size)
{
    if (!s->bootstrap_fixtures || size != 4 || (addr & 3)) {
        return false;
    }
    if ((addr == 0x0d154340 || addr == 0x0d154240) && value == 0x400) {
        /* 40c78a44 calls the table-driven assert/release pair with IDa;
         * 416064b4 entry a maps to bank0 bit10. The native gate is off.
         * Clearing empty configuration on reset is a functional assumption;
         * this is not cancellation of any modeled image transaction. */
        bool asserting = addr == 0x0d154340;
        if (s->engine152_active || s->engine152_config[0x10 / 4] || asserting == s->engine152_reset) {
            goto invalid;
        }
        s->engine152_reset = asserting;
        if (asserting) {
            memset(s->engine152_config, 0, sizeof(s->engine152_config));
            s->engine152_pending = 0;
            s->engine152_reset_asserts++;
        } else {
            s->engine152_reset_releases++;
        }
        fprintf(stderr, "Z9_152_RESET asserted=%d count=%" PRIu64 "/%" PRIu64
                "; empty device, no completion\n", asserting,
                s->engine152_reset_asserts, s->engine152_reset_releases);
        return true;
    }
    if (addr < 0x15200000 || addr >= 0x15200200) {
        return false;
    }
    unsigned off = addr - 0x15200000;
    if (s->engine152_control_model && (off == 8 || off == 0xc)) {
        /* Native run234 resets +0/+4 to zero before enabling +10.
         * Admission follows the completed reset and actual gate. */
        if (value != 1 || s->engine152_reset || !s->engine152_reset_releases ||
            s->engine152_config[0x10 / 4] != 1 || (off == 8 && s->engine152_active)) {
            goto invalid;
        }
        if (off == 8) {
            memcpy(s->engine152_latched, s->engine152_config, sizeof(s->engine152_latched));
            s->engine152_active = true;
            s->engine152_starts++;
        } else if (s->engine152_active) {
            s->engine152_active = false;
            s->engine152_stops++;
        }
        fprintf(stderr, "Z9_ENGINE152_CONTROL off=%x active=%d; functional control only\n", off, s->engine152_active);
        return true;
    }
    if (off == 0 || off == 4) {
        /* Preserve the original initialization fixture's readable one. */
        if (value != 1 || s->engine152_reset) {
            goto invalid;
        }
        s->engine152_config[off / 4] = value;
        return true;
    }
    if (off == 0x24) {
        /* 40c78824 reads +24 and echoes to the same address. */
        s->engine152_pending &= ~value;
        return true;
    }
    uint32_t mask = engine152_mask(off);
    if (!mask) {
        return false;
    }
    if (!(value & ~mask) && !s->engine152_reset) {
        s->engine152_config[off / 4] = value;
        return true;
    }
invalid:
    unknown_access(s, addr, value, size, true);
    return true;
}


/* The two 1cf/1d0 objects are distinct. +14/+18 bracket the original reset
 * pair and are modeled as initialization hold/release commands, not IRQ
 * acknowledgement. Actual IRQ mask/status are +40/+44 (40c0da3c/d4fc).
 * Active commands and data transactions remain strict. */
int engine151_instance(NikonZ9State *s, hwaddr addr, unsigned size,
                              unsigned *off)
{
    if (!s->bootstrap_fixtures || size != 4 || (addr & 3)) {
        return -1;
    }
    if ((addr >= 0x15100000 && addr < 0x15107000) ||
        (addr >= 0x15140000 && addr < 0x15147000)) {
        *off = addr & 0xffff;
        return addr >= 0x15140000;
    }
    return -1;
}


uint32_t engine151_mask(unsigned instance, unsigned off)
{
    /* 40c13188 selects parameter source groups in ordinary guest RAM.
     * Retained descriptors only: no implicit DMA or completion event. */
    if (off >= 0x268 && off <= 0x31c) {
        return (off & 7) == 4 ? 15 : UINT32_MAX;
    }
    /* 40c0dbbc: channels0..3 retain four independent 36-bit addresses;
     * 4..5 retain two; 6..11 share the first address's high nibble.
     * Channels9/10 and the first-instance parameter block are ID1cf only. */
    if (off >= 0x900 && off <= 0xa1c) {
        return (off & 7) == 4 ? 15 : UINT32_MAX;
    }
    if (off >= 0xa40 && off <= 0xbb8) {
        if (instance && off >= 0xb00 && off < 0xb80) {
            return 0;
        }
        switch (off & 0x1f) {
        case 0: case 8: case 0x10: case 0x18: return UINT32_MAX;
        case 4: return 15;
        default: return 0;
        }
    }
    /* Seven interface parameter records, 40c0e2b0. +90 is an RMW word;
     * full input bytes shifted0/1/16/17 give more than four boolean bits. */
    if (off >= 0xa0 && off <= 0x170) {
        switch (off & 0x1f) {
        case 0: case 8: case 0xc: return UINT32_MAX;
        case 4: return 0xfff;
        case 0x10: return 2;
        default: return 0;
        }
    }
    if (!instance) {
        switch (off) {
        case 0x214: case 0x4ac: return 3;
        case 0x230: case 0x1054: return 0x3f3f3f;
        case 0x234: return 0x7f;
        case 0x4a0: case 0x4a4: return 0x1fff3fff;
        case 0x4c0: return UINT32_MAX;
        case 0x4c4: case 0x1050: return 15;
        case 0x4d0: return 0xffff;
        case 0x630: return 0x1ff03ff;
        case 0x634: return 0xfffffff;
        case 0x638: return 0x3fffff;
        case 0x63c: case 0x640: return 0x3ffff;
        case 0x644: case 0x680: case 0x684: return 0x1ff01ff;
        case 0x68c: return 0x1f0001;
        case 0x694: return 31;
        case 0x1000: return 0x1000f;
        case 0x1004: return 0x3f3fff;
        case 0x1008: return 0x7fffff;
        case 0x100c: case 0x1010: return 0xfffff;
        case 0x1014: return 0x7fff;
        case 0x1018: return 0x1f0007;
        case 0x101c: return 0x07070707;
        case 0x1020: case 0x1024: case 0x1028: return 0x1fff7fff;
        case 0x102c: return 0x70003;
        case 0x1058: case 0x105c: return 0xfff;
        case 0x1060: case 0x10f4: return 1;
        case 0x1064: return 0x1f1f001f;
        case 0x1068: return 0x3f0003;
        case 0x10fc: return 0xf03ff;
        case 0x1100: return 0x70000;
        default: break;
        }
    }
    switch (off) {
    case 0x1c: return UINT32_MAX;
    case 0x40: return 0x7ffff;
    case 0x60: case 0x6c: return 0xff;
    case 0x64: case 0x68: case 0x210: case 0x218: case 0x224: return 1;
    case 0x70: case 0x78: case 0x7c: return 3;
    case 0x90: return 0x1ff01ff;
    case 0x94: case 0x21c: case 0x45c: return 7;
    case 0x200: return 0x30001;
    case 0x204: return 3;
    case 0x220: return 31;
    case 0x238: return 127;
    case 0x23c: return 0x3fff;
    case 0x240: case 0x750: case 0x7a0: case 0x7f0: case 0x840: return 0xffff;
    case 0x244: case 0x248: return 0x7ff07ff;
    case 0x260: return 0x1fff;
    case 0x264: return 0x3ff;
    case 0x400: case 0x404: case 0x450: case 0x454: return 0x1fff3fff;
    case 0x40c: return 0x70003;
    case 0x4fc: return 0x30007;
    case 0x540: case 0x5e0: return 0x1ff03ff;
    case 0x544: case 0x5e4: return 0xfffffff;
    case 0x548: case 0x598: case 0x5e8: return 0x3fffff;
    case 0x54c: case 0x550: case 0x5ec: case 0x5f0: return 0x3ffff;
    case 0x554: case 0x5a4: case 0x5f4: return 0x1ff01ff;
    case 0x590: return 0x7f007f;
    case 0x594: return 0x1ffffff;
    case 0x59c: case 0x5a0: return 0x3fff;
    case 0x740: case 0x790: case 0x7e0: case 0x830: case 0x880: return UINT32_MAX;
    case 0x744: case 0x794: case 0x7e4: case 0x834: case 0x884: return 15;
    case 0x11d0: return 15;
    case 0x430: case 0x434: case 0x480: case 0x484: case 0x520:
    case 0x524: case 0x570: case 0x5c0: case 0x610: case 0x700: return 0xffff;
    case 0x660: case 0x6b0: return instance == 0 ? 0xffff : 0;
    default: return 0;
    }
}


bool engine151_program_ready(NikonZ9State *s, unsigned i,
                                    const uint32_t *c, uint64_t parameter_valid)
{
    /* A deliberately bounded admission rule for native226's parameter-RAM
     * path. It is not a hardware readiness register. Addresses are retained,
     * not consumed: parameter decoding and pixel processing remain separate. */
    if (s->engine151_hold[i] || s->engine151_reset_flags[i] != 3 ||
        !s->engine151_initializations[i] ||
        parameter_valid != ((UINT64_C(1) << 46) - 1) || c[0x1c / 4] != 0x3f ||
        c[0x260 / 4] != 0x1fff || c[0x264 / 4] != 0x3ff ||
        !(c[0x400 / 4] & 0x3fff) || !(c[0x400 / 4] >> 16) ||
        !(c[0x450 / 4] & 0x3fff) || !(c[0x450 / 4] >> 16)) {
        return false;
    }
    for (unsigned off = 0x268; off <= 0x318; off += 8) {
        uint64_t address = c[off / 4] | (uint64_t)c[off / 4 + 1] << 32;
        if (address < UINT64_C(0xa00000000) || !dma_ram_range(s, address, 4)) {
            return false;
        }
    }
    return true;
}


bool engine151_control_ready(NikonZ9State *s, unsigned i)
{
    return engine151_program_ready(s,i,s->engine151_config[i],s->engine151_parameter_valid[i]);
}


/* START earned a complete admitted snapshot. Preparing different shadow
 * fields must not revoke it. Holds/reset/STOP still own cancellation; IRQ
 * masks and W1C remain live. No partial next program is accepted as START. */
bool engine151_running_ready(NikonZ9State *s, unsigned i)
{
    if (!s->engine151_active[i]) { return false; }
    if (!s->engine151_active_program_model) { return engine151_control_ready(s,i); }
    return engine151_program_ready(s,i,s->engine151_latched[i],s->engine151_latched_parameter_valid[i]);
}


void engine151_update_irq(NikonZ9State *s, unsigned i)
{
    qemu_set_irq(s->engine151_irq[i],
        !!(s->engine151_pending[i] & s->engine151_config[i][0x40 / 4]));
}


bool engine151_read(NikonZ9State *s, hwaddr addr, unsigned size,
                           uint64_t *value)
{
    unsigned off;
    int i = engine151_instance(s, addr, size, &off);
    if (i < 0) {
        return false;
    }
    if (i == 0 && s->engine151_average_result_model && (off == 0xc28 || off == 0xc2c)) {
        if (!s->engine151_average_valid) {
            unknown_access(s, addr, 0, size, false); *value = 0; return true;
        }
        *value = s->engine151_green_means[off == 0xc2c]; return true;
    }
    if (off == 0x44) {
        *value = s->engine151_pending[i];
        return true;
    }
    if (engine151_mask(i, off)) {
        *value = s->engine151_config[i][off / 4];
        return true;
    }
    return false;
}



unsigned engine151_capture_sample(const uint8_t *row, unsigned x, unsigned bits)
{
    if (bits == 14) {
        unsigned bit = x * 14, at = bit / 8, shift = bit & 7;
        unsigned sample = row[at] | (row[at + 1] << 8);
        if (shift > 2) { sample |= row[at + 2] << 16; }
        return (sample >> shift) & 16383;
    }
    const uint8_t *p = row + (x / 2) * 3;
    return (x & 1) ? (p[1] >> 4) | (p[2] << 4) : p[0] | ((p[1] & 15) << 8);
}



bool engine151_raw_output_ready(NikonZ9State *s, unsigned i,
    uint64_t source, uint64_t inbytes, uint64_t y, uint64_t uv, uint64_t plane)
{
    uint32_t *c = s->engine151_config[i];
    uint64_t out = c[0x4c0 / 4] | ((uint64_t)c[0x4c4 / 4] << 32);
    if (!s->engine151_raw_output_model || i ||
        !s->primary_d980_packed14_model || s->primary_d980_cache_format != 1 ||
        c[0x4a0 / 4] != c[0x400 / 4] || c[0x4a4 / 4] || c[0x4a8 / 4] ||
        c[0x4ac / 4] != 1 || c[0x4d0 / 4] != c[0x430 / 4] ||
        (out & 31) || out < UINT64_C(0x840000000) ||
        out > UINT64_C(0x900000000) - inbytes || !dma_ram_range(s, out, inbytes) ||
        (out < source + inbytes && source < out + inbytes) ||
        (out < y + plane && y < out + inbytes) ||
        (out < uv + plane && uv < out + inbytes)) { return false; }
    return true;
}

void engine1540_wait_cancel(NikonZ9State *s)
{
    for (unsigned bank=0;bank<2;bank++) {
        if (!s->engine1540_waiting[bank]) { continue; }
        s->engine1540_waiting[bank]=false;s->engine1540_wait_failed[bank]=false;
        s->engine1540_wait_cancels[bank]++;
    }
}

bool engine151_capture_pixels(NikonZ9State *s, unsigned i, bool validate_only)
{
    const uint32_t *c = s->engine151_config[i];
    unsigned iw = c[0x400 / 4] & 0x3fff, ih = c[0x400 / 4] >> 16;
    unsigned ow = c[0x450 / 4] & 0x3fff, oh = c[0x450 / 4] >> 16;
    unsigned cx = c[0x454 / 4] & 0x3fff, cy = c[0x454 / 4] >> 16;
    unsigned pitch = c[0x430 / 4], stride = c[0x480 / 4];
    unsigned ref_format = 0, ref_w = 0, ref_h = 0, ref_stride = 0;
    if (!primary_d980_effective_geometry(s, validate_only, &ref_format,
                                         &ref_w, &ref_h, &ref_stride)) {
        return false;
    }
    unsigned bits = s->primary_d980_packed14_model && ref_format == 1 ? 14 : 12;
    unsigned white = (1u << bits) - 1;
    uint64_t source = c[0x900 / 4] | ((uint64_t)c[0x904 / 4] << 32);
    uint64_t yaddr = c[0x980 / 4] | ((uint64_t)c[0x984 / 4] << 32);
    uint64_t uvaddr = c[0x9c0 / 4] | ((uint64_t)c[0x9c4 / 4] << 32);
    uint64_t inbytes = (uint64_t)pitch * ih, plane = (uint64_t)stride * oh;
    if (i != 0 || s->engine151_pending[i] ||
        (!validate_only && s->engine151_capture_consumed_frame == s->primary_d980_frames) ||
        /* Validation may precede the submitted producer. The queue then
         * binds the matching153 bank; actual processing still requires its
         * new completed DMA at this exact physical source. */
        (source != s->primary_d980_last_physical &&
         (!validate_only || !engine153_future_source(s,source))) ||
        c[0x200 / 4] != 0x10000 || c[0x204 / 4] || c[0x60 / 4] || c[0x64 / 4] ||
        c[0x218 / 4] != 1 || (c[0x21c / 4] != 1 && c[0x21c / 4] != 3) || c[0x220 / 4] != 19 ||
        !iw || !ih || !ow || !oh || ((iw | ih | ow | oh | cx | cy | stride) & 1) ||
        iw != ref_w || ih != ref_h ||
        pitch != ref_stride || pitch < (iw * bits + 7) / 8 ||
        cx > iw || cy > ih || ow > iw - cx || oh > ih - cy ||
        stride < ow || stride != c[0x484 / 4] || stride > 16384 ||
        !inbytes || inbytes > 128 * MiB || !plane || plane > 64 * MiB ||
        ((source | yaddr | uvaddr) & 31) ||
        source < UINT64_C(0x800000000) || source > UINT64_C(0x900000000) - inbytes ||
        yaddr < UINT64_C(0x800000000) || yaddr > UINT64_C(0x900000000) - plane ||
        uvaddr < UINT64_C(0x800000000) || uvaddr > UINT64_C(0x900000000) - plane ||
        !dma_ram_range(s, source, inbytes) || !dma_ram_range(s, yaddr, plane) ||
        !dma_ram_range(s, uvaddr, plane) ||
        (yaddr < uvaddr + plane && uvaddr < yaddr + plane) ||
        (source < yaddr + plane && yaddr < source + inbytes) ||
        (source < uvaddr + plane && uvaddr < source + inbytes)) { return false; }
    bool raw_side = c[0x21c / 4] == 3;
    uint64_t raw_out = c[0x4c0 / 4] | ((uint64_t)c[0x4c4 / 4] << 32);
    if (raw_side && !engine151_raw_output_ready(s, i, source, inbytes, yaddr, uvaddr, plane)) { return false; }
    if (validate_only) { return true; }
    /* Consume the actual completed guest RAM, never the host input/cache.
     * Validate both complete output spans before touching either plane. */
    uint8_t *input = g_malloc(inbytes), *pixels = g_malloc(plane * 2);
    if (address_space_read(&address_space_memory, source, MEMTXATTRS_UNSPECIFIED,
            input, inbytes) != MEMTX_OK) { g_free(input); g_free(pixels); return false; }
    uint8_t tone[16384];
    for (unsigned v = 0; v <= white; v++) {
        double t = v / (double)white;
        t = t <= 0.0031308 ? 12.92 * t : 1.055 * pow(t, 1.0 / 2.4) - 0.055;
        tone[v] = CLAMP(lrint(t * 255), 0, 255);
    }
    uint64_t green_sums[2] = {0, 0};
    memset(pixels, 0, plane); memset(pixels + plane, 128, plane);
    /* Explicit simplified RGGB cell processing, same functional color
     * convention as the existing preview. Crop is native register454.
     * Parameter LUT/denoise/real Nikon ISP algorithms remain unsupported. */
    for (unsigned y = 0; y < oh; y += 2) {
        const uint8_t *r0 = input + (size_t)(cy + y) * pitch;
        const uint8_t *r1 = r0 + pitch;
        for (unsigned x = 0; x < ow; x += 2) {
            unsigned sx = cx + x;
            int red = tone[engine151_capture_sample(r0, sx, bits)];
            unsigned g0 = engine151_capture_sample(r0, sx + 1, bits);
            unsigned g1 = engine151_capture_sample(r1, sx, bits);
            green_sums[0] += g0; green_sums[1] += g1;
            int green = tone[(g0 + g1 + 1) / 2];
            int blue = tone[engine151_capture_sample(r1, sx + 1, bits)];
            uint8_t luma = (77 * red + 150 * green + 29 * blue + 128) >> 8;
            uint8_t u = CLAMP(((-43 * red - 85 * green + 128 * blue + 128) >> 8) + 128, 0, 255);
            uint8_t v = CLAMP(((128 * red - 107 * green - 21 * blue + 128) >> 8) + 128, 0, 255);
            for (unsigned dy = 0; dy < 2; dy++) {
                size_t at = (size_t)(y + dy) * stride + x;
                pixels[at] = pixels[at + 1] = luma;
                pixels[plane + at] = u; pixels[plane + at + 1] = v;
            }
        }
    }
    if (address_space_write(&address_space_memory, yaddr, MEMTXATTRS_UNSPECIFIED,
            pixels, plane) != MEMTX_OK ||
        address_space_write(&address_space_memory, uvaddr, MEMTXATTRS_UNSPECIFIED,
            pixels + plane, plane) != MEMTX_OK) { g_free(input); g_free(pixels); return false; }
    if (raw_side) {
        /* Candidate neutral RAW side output: same full geometry/pitch as
         * actual input. Independent tests verify complete RAM, including
         * low14 bits/padding. It is not an ISP/NR or physical layout claim. */
        if (address_space_write(&address_space_memory, raw_out, MEMTXATTRS_UNSPECIFIED,
                input, inbytes) != MEMTX_OK) { g_free(input); g_free(pixels); return false; }
        s->engine151_raw_output_jobs++; s->engine151_raw_output_bytes += inbytes;
        s->engine151_raw_output_target = raw_out; s->engine151_raw_output_source = source;
        s->engine151_raw_output_frame = s->primary_d980_frames;
        if (s->engine1540_lossless14_model) {
            uint64_t hash=UINT64_C(14695981039346656037);
            for (uint64_t j=0;j<inbytes;j++) { hash=(hash^input[j])*UINT64_C(1099511628211); }
            /* A new actual producer retires all overlapping old surfaces.
             * Store ownership metadata only; encoder still reads real RAM. */
            for (unsigned j=0;j<ARRAY_SIZE(s->engine151_owned_raw);j++) {
                Ex7OwnedRaw *old=&s->engine151_owned_raw[j];
                if (old->frame && raw_out<old->address+old->bytes && old->address<raw_out+inbytes) { old->frame=0; }
            }
            Ex7OwnedRaw *owned=&s->engine151_owned_raw[s->engine151_owned_raw_cursor++%64];
            *owned=(Ex7OwnedRaw){.address=raw_out,.bytes=inbytes,.frame=s->primary_d980_frames,
                .hash=hash,.geometry=c[0x4a0/4],.pitch=pitch,.acknowledged=false};
        }
    }
    g_free(input); g_free(pixels);
    s->engine151_green_samples = (uint64_t)(ow / 2) * (oh / 2);
    for (unsigned lane = 0; lane < 2; lane++) {
        s->engine151_green_means[lane] =
            (green_sums[lane] + s->engine151_green_samples / 2) / s->engine151_green_samples;
    }
    s->engine151_average_valid = true;
    s->engine151_capture_jobs++; s->engine151_capture_bytes += plane * 2;
    s->engine151_capture_consumed_frame = s->primary_d980_frames;
    s->engine151_capture_source = source; s->engine151_capture_y = yaddr;
    s->engine151_capture_uv = uvaddr; s->engine151_capture_width = ow;
    s->engine151_capture_height = oh; s->engine151_capture_stride = stride;
    /* All planes have actually been written; notify stream/codec consumers. */
    capture_nv16_try(s);
    engine15e2_deferred_input_notify(s);
    /* Original completion subscription includes bit1. Original Z9 callback
     * maps it to processing flag1, while bit0 is stop flag4. Timing and pixel
     * semantics are functional hypotheses, never host-written OS flags. */
    s->engine151_capture_pending = true;
    s->engine151_pending[i] |= 2;
    fprintf(stderr, "Z9_151_CAPTURE_PIXELS source=%" PRIx64 " y=%" PRIx64 " uv=%" PRIx64
        " bytes=%" PRIu64 " geometry=%ux%u crop=%u,%u stride=%u; simplified RGGB NV16\n",
        source, yaddr, uvaddr, plane * 2, ow, oh, cx, cy, stride);
    return true;
}


/* Native599 queues1510 downstream of the already queued153 RAW consumer.
 * Both geometry and current source ownership must be known. No general
 * arbitrary-address wait, inferred input, or immediate completion is allowed. */
bool engine151_capture_queue(NikonZ9State *s)
{
    uint32_t *c=s->engine151_config[0];
    uint64_t source=c[0x900/4] | ((uint64_t)c[0x904/4]<<32);
    if (!s->engine153_deferred_input_model || !s->engine153_inplace_identity_model ||
        s->engine151_capture_waiting ||
        s->engine151_capture_consumed_frame!=s->primary_d980_frames ||
        !engine151_capture_pixels(s,0,true)) { return false; }
    int selected=-1;
    for (unsigned bank=0;bank<2;bank++) {
        uint32_t *upstream=s->engine153_config[bank];
        uint64_t input=upstream[0xb4/4] | ((uint64_t)upstream[0xb0/4]<<32);
        if (!s->engine153_waiting[bank] || s->engine153_wait_failed[bank] ||
            s->engine153_wait_after[bank]!=s->primary_d980_frames || input!=source) { continue; }
        if (selected>=0) { return false; }
        selected=bank;
    }
    if (selected<0) { return false; }
    s->engine151_capture_wait_bank=selected;
    s->engine151_capture_wait_after=s->primary_d980_frames;
    s->engine151_capture_waiting=true;s->engine151_capture_wait_failed=false;
    s->engine151_capture_wait_requests++;
    return true;
}


void engine151_capture_wait_cancel(NikonZ9State *s, unsigned i)
{
    if (!i) { engine1540_wait_cancel(s); }
    if (!i && s->engine151_capture_waiting) {
        s->engine151_capture_waiting=false;s->engine151_capture_wait_failed=false;
        s->engine151_capture_wait_cancels++;
    }
}


void engine151_capture_wait_try(NikonZ9State *s)
{
    unsigned bank=s->engine151_capture_wait_bank;
    if (!s->engine151_capture_waiting || s->engine151_capture_wait_failed ||
        !s->engine151_active[0] || s->primary_d980_frames<=s->engine151_capture_wait_after ||
        s->engine153_consumed_dma_frame[bank]!=s->primary_d980_frames ||
        s->engine153_waiting[bank]) { return; }
    if (!engine151_capture_pixels(s,0,false)) {
        s->engine151_capture_wait_failed=true;return;
    }
    s->engine151_capture_waiting=false;s->engine151_capture_wait_completions++;
    s->engine151_active[0]=false;
    engine151_update_irq(s,0);
}


/* Original384/485 stream admission. Internal FIFO addresses identify ports,
 * not guest RAM. Control writes alone produce no pixel or completion. */
bool engine151_video_ready(NikonZ9State *s, unsigned i)
{
    const uint32_t *c = s->engine151_config[i];
    const uint32_t *src = s->engine1518[0].config;
    const uint32_t *headers = s->engine1543_latched[1];
    const uint32_t *supplier = s->engine1542_config[1];
    uint32_t width = supplier[0x4c/4], height = supplier[0x50/4];
    uint32_t geometry = width | (height << 16);
    return width && height && width <= 4096 && height <= 2160 &&
        !((width | height) & 1) && width * 9 == height * 16 &&
        supplier[0x38/4] == ((width * 3 + 255) & ~255U) &&
        supplier[0x3c/4] == supplier[0x38/4] &&
        src[0xb0/4] == width * 3 && src[0xb4/4] == src[0xb0/4] &&
        s->engine151_video_stream_model && i == 0 && !s->engine151_pending[i] &&
        s->engine1543_active[1] && !s->engine1543_held[1] &&
        headers[2] == 0x302 && headers[4] == 0x29 &&
        c[0x200/4] == 1 && c[0x204/4] == 1 && !c[0x208/4] && !c[0x20c/4] &&
        !c[0x210/4] && c[0x214/4] == 1 && c[0x218/4] == 1 &&
        c[0x21c/4] == 5 && c[0x220/4] == 2 &&
        c[0x400/4] == geometry && c[0x450/4] == geometry &&
        c[0x430/4] == src[0xb0/4] && c[0x434/4] == src[0xb4/4] &&
        c[0x480/4] == supplier[0x38/4] && c[0x484/4] == supplier[0x3c/4] &&
        c[0x740/4] == headers[0x200/4] && c[0x744/4] == headers[0x204/4] &&
        c[0x9c0/4] == headers[0x208/4] && c[0x9c4/4] == headers[0x20c/4] &&
        !c[0x9a0/4] && !c[0x9a4/4] &&
        src[0xbc/4] == 1 && src[0xc0/4] == 1 &&
        src[0xc4/4] == 0x22 && src[0xd4/4] == 0x22;
}


/* Original ZR524 switches to ISP1 with the internal RGB port,
 * source2 and retained C1 supplier. It is not the PHOTO external-RAW path.
 * Require the complete submitted geometry and source modes, then let the
 * ordinary raw pipeline enforce decoder, output spans and IRQ ownership. */
bool video_secondary_isp_ready(NikonZ9State *s)
{
    const uint32_t *c=s->engine151_latched[1];
    const uint32_t *src=s->engine1518[2].config;
    const uint32_t *a=s->engine1542_config[1];
    unsigned width=a[0x4c/4],height=a[0x50/4],pitch=a[0x38/4];
    return s->video_secondary_isp_model && s->engine151_video_stream_model &&
        s->video_raw_transport_model && s->engine151_active[1] &&
        engine151_running_ready(s,1) && s->engine1543_active[1] && !s->engine1543_held[1] &&
        width && height && width<=4096 && height<=2160 && !((width|height)&1) &&
        width*9==height*16 && pitch==((width*3+255)&~255u) && a[0x3c/4]==pitch &&
        c[0x200/4]==1 && c[0x204/4]==1 && !c[0x214/4] && c[0x218/4]==1 &&
        c[0x21c/4]==5 && c[0x220/4]==2 &&
        c[0x400/4]==(width|(height<<16)) && c[0x450/4]==c[0x400/4] &&
        c[0x430/4]==width*3 && c[0x434/4]==width*3 &&
        c[0x480/4]==width*3 && c[0x484/4]==width*3 &&
        c[0x740/4]==0xe0000000 && !c[0x744/4] &&
        c[0x9c0/4]==0xe0000000+width*3/2 && !c[0x9c4/4] &&
        src[0xb0/4]==pitch && src[0xb4/4]==pitch &&
        src[0xbc/4]==1 && src[0xc0/4]==1 && src[0xc4/4]==0x22 && src[0xd4/4]==0x22;
}

/* Functional continuation of the explicitly enabled internal Bayer
 * source after the old compressed receiver/decoder have been retired.
 * Each new source-clock input has distinct ownership. This is an authored
 * sensor-to-ISP approximation, not a physical NR/DSP topology claim. */
/* Functional fan-out of one declared sensor frame. Buffers and ACKs
 * remain independently owned, but a configured RAW receiver and ISP1 must
 * receive the same admitted source epoch. Releasing only the ISP output does
 * not authorize additional frames without a new RAW input. A retired RAW
 * receiver leaves the existing independent sensor route unchanged. Physical
 * fan-out timing is unmeasured; no firmware version or task state is used. */
bool video_secondary_parallel_route(NikonZ9State *s)
{
    return s->video_secondary_parallel_model && s->video_raw_queued_input_model &&
        !s->engine1530_active && !s->video_raw_frame_ready;
}

bool video_secondary_sensor_route(NikonZ9State *s)
{
    return s->video_secondary_sensor_model && video_secondary_isp_ready(s) &&
        !s->engine1530_active && (!s->engine152c_stream_requested ||
                                      video_secondary_parallel_route(s));
}

bool video_secondary_sensor_receive(NikonZ9State *s)
{
    if (!video_secondary_sensor_route(s) || !video_raw_descriptor(s) ||
        !s->event_timing_active || s->primary_reset_stage ||
        !(s->engine150c_active&0x4000) || (s->engine_150c_init[0x18/4]&0x4000) ||
        (s->video_raw_packet_owned && !video_secondary_parallel_route(s)) ||
        s->video_raw_frame_ready || s->video_secondary_sensor_ready ||
        !s->engine1518[2].config[0x30/4] ||
        (s->engine151_pending[1]&8) || (s->engine1518[2].pending&0x08100000) ||
        (s->video_secondary_source_end_model && (s->engine1518[2].pending&0x20000000)) ||
        s->engine1542_pending[1] || s->engine1542_pending[10] || s->engine1542_pending[11]) {
        return false;
    }
    bool paired=s->engine152c_stream_requested && video_secondary_parallel_route(s);
    if (paired && (!s->video_raw_packet_owned ||
                   s->video_secondary_parallel_epoch>=s->video_raw_epoch ||
                   s->video_raw_source_width!=(s->primary_d980_latched[1]>>16) ||
                   s->video_raw_source_height!=(s->primary_d980_latched[2]>>16))) {
        return false;
    }
    unsigned width=s->primary_d980_latched[1]>>16,height=s->primary_d980_latched[2]>>16;
    const NikonRawPixels *input=s->raw_pixels;
    if (!s->video_secondary_sensor_pixels || s->video_secondary_sensor_pixels->width!=width ||
        s->video_secondary_sensor_pixels->height!=height) {
        size_t bytes=(size_t)width*height*2;
        uint8_t *samples=g_malloc(bytes);
        for (unsigned y=0;y<height;y++) {
            unsigned sy=(uint64_t)(y/2)*(input->height/2)/(height/2)*2+(y&1);
            for (unsigned x=0;x<width;x++) {
                unsigned sx=(uint64_t)(x/2)*(input->width/2)/(width/2)*2+(x&1);
                unsigned value=MIN(16383,((uint64_t)input->samples[(size_t)sy*input->width+sx]*16383+input->white/2)/input->white);
                stw_le_p(samples+((size_t)y*width+x)*2,value);
            }
        }
        NikonRawPixels *pixels=nikon_raw_pixels_new(samples,width,height,0,16383);
        char *digest=g_compute_checksum_for_data(G_CHECKSUM_SHA256,samples,bytes);
        g_free(samples);
        if (!pixels) { g_free(digest);return false; }
        nikon_raw_pixels_free(s->video_secondary_sensor_pixels);
        s->video_secondary_sensor_pixels=pixels;
        g_free(s->video_secondary_sensor_sha256);s->video_secondary_sensor_sha256=digest;
        for (unsigned ch=0;ch<3;ch++) { g_free(s->raw_pipeline_cache[ch]);s->raw_pipeline_cache[ch]=NULL; }
    }
    if (paired) { s->video_secondary_parallel_epoch=s->video_raw_epoch; }
    s->video_secondary_sensor_epoch++;
    s->video_secondary_sensor_bytes+=(uint64_t)width*height*2;
    s->video_secondary_sensor_ready=true;
    return true;
}

/* Original source2 wakes preparation, before processed output/source3.
 * Native668 rejected the earlier compressed-packet boundary: that is not
 * yet the admitted uncompressed input. Only the currently selected video
 * route may announce its actual CRC-decoded RAW or complete sensor sample.
 * Distinct input owners retain independent epochs across route changes.
 * No output, software flag, decoder completion or physical timing implied. */
void video_primary_input_boundary_tick(NikonZ9State *s, bool sensor)
{
    if (!s->video_primary_input_boundary_model) { return; }
    bool ready=sensor ? s->video_secondary_sensor_ready : s->video_raw_frame_ready;
    const NikonRawPixels *pixels=sensor ? s->video_secondary_sensor_pixels : s->video_raw_pixels;
    uint64_t epoch=sensor ? s->video_secondary_sensor_epoch : s->video_raw_decoded_epoch;
    uint64_t *seen=sensor ? &s->video_primary_sensor_input_epoch : &s->video_primary_decoded_input_epoch;
    if (!ready || !pixels || !epoch || *seen==epoch) { return; }
    *seen=epoch;s->video_primary_input_epoch=epoch;s->video_primary_input_frames++;
    s->video_primary_boundaries_pending|=8;
    engine150c_stop_irq_update(s);
}


bool engine151_write(NikonZ9State *s, hwaddr addr, uint64_t value,
                            unsigned size)
{
    unsigned off;
    int i = engine151_instance(s, addr, size, &off);
    if (i < 0) {
        return false;
    }
    if (off == 8 && s->engine151_control_model) {
        if (value != 1 || s->engine151_active[i] || !engine151_control_ready(s, i)) {
            goto invalid;
        }
        bool video = engine151_video_ready(s, i);
        if (s->engine151_capture_pixels_model && i == 0 && !video &&
            !engine151_capture_pixels(s,i,false) && !engine151_capture_queue(s)) {
            goto invalid;
        }
        memcpy(s->engine151_latched[i], s->engine151_config[i], sizeof(s->engine151_latched[i]));
        s->engine151_latched_parameter_valid[i]=s->engine151_parameter_valid[i];
        s->engine151_active[i] = true;
        s->engine151_starts[i]++;
        if (s->engine151_capture_pixels_model && i == 0 && !video && !s->engine151_capture_waiting) {
            /* The finite capture completed both checked RAM writes already.
             * Retire busy before IRQ; preserve issued pending/ACK ownership.
             * The original native worker resets after the completion callback
             * without a separate stop. Continuous1514 control is unchanged. */
            s->engine151_active[i] = false;
        }
        engine151_update_irq(s, i);
        fprintf(stderr, "Z9_ENGINE151_START cpu=%d pc=0x%" PRIx64 " base=0x%x; snapshot only\n",
                current_cpu ? current_cpu->cpu_index : -1,
                current_cpu ? ARM_CPU(current_cpu)->env.pc : 0, 0x15100000 + i * 0x40000);
        return true;
    }
    if (off == 0x10 && s->raw_pipeline_model && s->engine151_control_model) {
        /* 40c0da2c -> +10=1; callback40ca2b3c maps bit9 to the
         * original driver's drain flag. Modeled DMA is already synchronous. */
        if (value != 1 || !s->engine151_initializations[i] || s->engine151_hold[i]) {
            goto invalid;
        }
        engine151_capture_wait_cancel(s,i);
        if (s->engine151_active[i]) {
            s->engine151_active[i] = false;
            s->engine151_stops[i]++;
        }
        if (!(s->engine151_pending[i] & 0x200)) {
            s->engine151_drains[i]++;
        }
        s->engine151_pending[i] |= 0x200;
        engine151_update_irq(s, i);
        fprintf(stderr, "Z9_ENGINE151_DRAIN instance=%d pending=%x mask=%x\n",
                i, s->engine151_pending[i], s->engine151_config[i][0x40 / 4]);
        return true;
    }
    if (off == 0xc && value == 1) {
        if (i==1 && s->video_secondary_sensor_model) { video_secondary_sensor_cancel(s); }
        engine151_capture_wait_cancel(s,i);
        if (s->engine151_control_model && s->engine151_active[i]) {
            s->engine151_active[i] = false;
            s->engine151_stops[i]++;
            if (s->raw_pipeline_model) {
                /* Normal stop callback tests bit0 for OS flag4. */
                s->engine151_pending[i] |= 1;
                engine151_update_irq(s, i);
            }
            return true;
        }
        s->engine151_empty_stops[i]++; /* original initialization; no work yet */
        return true;
    }
    if (off == 0x14 && value == 0x3807f) {
        if (s->engine151_control_model && s->engine151_active[i]) {
            /* Native626 resets1510 while its submitted RAW request is still
             * waiting for153's next real frame. No output transfer has begun.
             * Cancel that exact owned wait and dependent1540 wait; preserve
             * upstream153, other engines and RAM. Never turn cancellation
             * into a pixel completion or a normal STOP acknowledgement. */
            if (i || !s->engine151_capture_waiting ||
                s->engine151_capture_pending ||
                s->engine151_pending[i]) { goto invalid; }
            engine151_capture_wait_cancel(s,i);
            s->engine151_active[i] = false;
        }
        if (i == 0 && s->engine151_capture_pixels_model) {
            engine1540_wait_cancel(s);
            if (s->engine151_capture_pending) { s->engine151_capture_cancels++; }
            s->engine151_capture_pending = false; s->engine151_average_valid = false;
        }
        s->engine151_hold[i] = value;
        s->engine151_pending[i] = 0;
        engine151_update_irq(s, i);
        s->engine151_reset_flags[i] = 0;
        s->engine151_parameter_valid[i] = 0;
        return true;
    }
    if (off == 0 || off == 4) {
        if (value != 1 || s->engine151_hold[i] != 0x3807f ||
            s->engine151_reset_flags[i] != (off == 0 ? 0 : 1)) {
            goto invalid;
        }
        s->engine151_reset_flags[i] |= off == 0 ? 1 : 2;
        return true;
    }
    if (off == 0x18) {
        if (s->engine151_reset_flags[i] != 3 ||
            !((value == 0x3807f && s->engine151_hold[i] == 0x3807f) ||
              (value == 0x7ffff && !s->engine151_hold[i]))) {
            goto invalid;
        }
        s->engine151_hold[i] &= ~value;
        if (value == 0x7ffff) {
            s->engine151_initializations[i]++;
        }
        return true;
    }
    if (off == 0x44) {
        if (s->engine151_pending[i] & value & 0x200) {
            s->engine151_drain_acks[i]++;
        }
        if (s->engine151_capture_pixels_model && i == 0 &&
            s->engine151_capture_pending && (value & 2)) {
            s->engine151_capture_pending = false; s->engine151_capture_acks++;
            for (unsigned j=0;j<ARRAY_SIZE(s->engine151_owned_raw);j++) {
                if (s->engine151_owned_raw[j].frame==s->engine151_raw_output_frame) {
                    s->engine151_owned_raw[j].acknowledged=true;
                }
            }
        }
        if (i == 1 && s->raw_pipeline_1514_completion_model &&
            (s->engine151_pending[i] & value & 8)) {
            s->raw_pipeline_1514_acks++;
        }
        if (i == 0 && s->engine151_video_stream_model &&
            (s->engine151_pending[i] & value & 8)) { s->raw_pipeline_video_acks++; }
        s->engine151_pending[i] &= ~value;
        engine151_update_irq(s, i);
        if (!i) { engine1540_wait_try(s); }
        return true;
    }
    if (!i && s->engine151_capture_waiting && off!=0x40 &&
        (off>=sizeof(s->engine151_config[0]) || value!=s->engine151_config[0][off/4])) {
        goto invalid; /* submitted buffers/geometry remain owned until stop or completion */
    }
    uint32_t mask = engine151_mask(i, off);
    if (!mask) {
        return false;
    }
    if (!(value & ~mask) && !s->engine151_hold[i]) {
        s->engine151_config[i][off / 4] = value;
        if (off == 0x40) {
            engine151_update_irq(s, i);
        }
        if (off >= 0x268 && off <= 0x31c) {
            s->engine151_parameter_valid[i] |= UINT64_C(1) << ((off - 0x268) / 4);
        }
        return true;
    }
invalid:
    unknown_access(s, addr, value, size, true);
    return true;
}


/* ID1f9, original 40c2590c registration. Configuration and empty IRQ state
 * only; command/result words remain strict until their producers exist. */
const uint32_t engine1542_bases[40] = {
    0x15421000, 0x15421100, 0x15421200,
    0x15422000, 0x15422100, 0x15422200, 0x15422300,
    0x15422400, 0x15422500, 0x15422600,
    0x15431000, 0x15432000, 0x15433000, 0x1542c000, 0x15430100,
    0x15423000, 0x15423100, 0x15423200, 0x15423300,
    0x15423400, 0x15423500, 0x15423600,
    0x15425000, 0x15425800, 0x15426000, 0x15426800,
    0x15427000, 0x15427800, 0x15428000,
    0x15430200, 0x15430240, 0x15430280, 0x15430300,
    0x15424000, 0x15424200, 0x15424400, 0x15424600,
    0x15424800, 0x15424a00, 0x15424c00
};


int engine1542_instance(NikonZ9State *s, hwaddr addr, unsigned size,
                              unsigned *off)
{
    if (!s->bootstrap_fixtures || size != 4 || (addr & 3)) {
        return -1;
    }
    for (unsigned i = 0; i < ARRAY_SIZE(engine1542_bases); i++) {
        unsigned extent = i >= 33 ? 0x200 : i >= 29 ? 0x40 : i >= 22 ? 0x800 :
            i >= 10 && i < 13 ? 0x1000 : 0x100;
        if (addr >= engine1542_bases[i] && addr < engine1542_bases[i] + extent) {
            *off = addr - engine1542_bases[i];
            return i;
        }
    }
    return -1;
}


unsigned engine1542_status(unsigned i)
{
    return i < 10 ? 0x1c : i < 13 ? 0x14 : i == 13 ? 0x18 : i == 14 ? 0x54 : UINT_MAX;
}


uint32_t engine1542_mask(unsigned i, unsigned off)
{
    if (i >= 33) { /* 40c26ed0 clears, then packs two 33-entry 13-bit tables. */
        if (off < 0x40 || (off >= 0x80 && off < 0xc0)) {
            return 0x1fff1fff;
        }
        return off == 0x40 || off == 0xc0 ? 0x1fff : 0;
    }
    if (i >= 29) { /* 40c270b4, literal routes used by 40c2602c..40c261d8 */
        switch (off) {
        case 0: return 0x1110;
        case 8: return 0xffff01ff;
        case 0xc: return 0xff;
        case 0x10: case 0x18: return UINT32_MAX;
        case 0x1c: return 0xffff;
        default: return 0;
        }
    }
    if (i >= 22) { /* Original 40c269d8 / 26d7c / 26e84 coefficients. */
        for (unsigned bank = 0; bank < 2; bank++) {
            for (unsigned table = 0; table < 3; table++) {
                unsigned base13 = 0x100 + bank * 0x300 + table * 0x80;
                unsigned base12 = 0x280 + bank * 0x300 + table * 0x40;
                if ((off >= base13 && off <= base13 + 0x40) ||
                    (off >= base12 && off <= base12 + 0x3c)) {
                    /* Keep the original bus word, including scratch-derived
                     * padding. It is not a claim about physical readback;
                     * valid coefficients use only 13/12 bits per halfword. */
                    return UINT32_MAX;
                }
            }
        }
        if (off >= 0x40 && off <= 0xe4) {
            switch (off & 0x3f) {
            case 0: case 4: case 8: case 0xc: return 0x7ff07ff;
            case 0x10: return 0x7ff;
            case 0x20: return 0x1fff1fff;
            case 0x24: return 0x1fff;
            default: return 0;
            }
        }
        switch (off) {
        case 0: return 0x3ff;
        case 8: return 0x1ff03ff;
        case 0xc: return 0x1ff;
        case 0x10: return 0x3ff07ff;
        case 0x14: case 0x704: case 0x714: return 0x3ff;
        case 0x18: return 3;
        case 0x700: case 0x710: return 0x3ff03ff;
        case 0x708: return 0xfff1fff;
        case 0x70c: case 0x744: case 0x74c: return 0xfff;
        case 0x720: return 0x777;
        case 0x724: return 0x33;
        case 0x730: case 0x734: case 0x738: case 0x73c: return UINT32_MAX;
        case 0x740: case 0x748: return 0xfff0fff;
        case 0x780: return 0xffff0f01;
        default: return 0;
        }
    }
    if (i >= 15) { /* 40c26fd0, seven independent auxiliary geometries */
        switch (off) {
        case 0: return 0x17;
        case 4: case 0x20: return 7;
        case 8: case 0xc: return 0x1fffffff;
        case 0x10: case 0x14: return 0xffff;
        case 0x18: case 0x1c: case 0x24: case 0x28:
        case 0x2c: case 0x30: return 0x3fff;
        case 0x34: return 3;
        case 0x38: return 1;
        default: return 0;
        }
    }
    if (off == (i == 14 ? 0x58 : 0)) {
        return 1; /* original scalar bit0 configuration gate */
    }
    if (off == (i < 10 ? 0x18 : i < 13 ? 0x10 : i == 13 ? 0x14 : 0x50)) {
        return UINT32_MAX; /* original software keeps the same IRQ mask */
    }
    if (i < 10) {
        switch (off) {
        case 0x4: return i < 3 ? 0x7f03 : 0;
        case 0x8: return i < 3 ? 0x7f010000 : 0;
        case 0xc: return i < 3 ? 0x73330710 : 0x53730710;
        case 0x10: return 0xff;
        case 0x14: return 0x100;
        case 0x20: case 0x28: return UINT32_MAX;
        case 0x24: case 0x2c: return 15;
        case 0x38: case 0x3c: return 0xffff;
        case 0x40: return 0x0f01007f;
        case 0x48: return i < 3 ? 0x33 : 0x77;
        case 0x4c: case 0x50: return i < 3 ? 0x3fff : 0;
        case 0x54: return i < 3 ? 1 : 0;
        case 0x60: return i >= 3 ? 0x3fff : 0;
        case 0x6c: return i >= 3 ? 7 : 0;
        case 0x70: return i >= 3 ? 1 : 0;
        default: return 0;
        }
    }
    if (i == 14) {
        /* C1.10 original 40e27b5c..40e27c68 packs this complete configuration
         * transaction. This is the separate15430100 block, NOT the15431000
         * image-header command bank. Retained words only; no DMA or IRQ. */
        switch (off) {
        case 0: return 1; /* original scalar enable; no completion producer */
        case 4: return 0xf3;
        case 8: return 0xff;
        case 0xc: return 0x7f7f;
        case 0x10: return 0x7ff;
        case 0x20: case 0x24: case 0x28: case 0x2c: return 0x7ff07ff;
        case 0x30: return 0x7ff;
        case 0x40: return 0x1fff1fff;
        case 0x44: return 0x1fff;
        default: return 0;
        }
    }
    if (i < 13) {
        if (off >= 0x200) {
            /* 40c26790 / 40c26824: four rows of paired 36-bit addresses.
             * instance() bounds this configuration window to +0xfff.
             * Result snapshots at +0x80/+0x100 are separate and stay strict. */
            return (off & 4) ? 15 : UINT32_MAX;
        }
        switch (off) {
        case 4: return 0x103;
        case 8: return 0x3ff;
        case 0xc: return 3;
        default: return 0;
        }
    }
    return 0;
}


bool engine1542_read(NikonZ9State *s, hwaddr addr, unsigned size,
                            uint64_t *value)
{
    unsigned off;
    int i = engine1542_instance(s, addr, size, &off);
    if (i < 0) {
        return false;
    }
    if (s->raw_pipeline_output_done && i == 14 && z63_e_histogram_mask(off)) {
        *value = s->engine1542_config[i][off / 4];
        return true;
    }
    if (off == engine1542_status(i)) {
        *value = s->engine1542_pending[i];
        return true;
    }
    if (engine1542_mask(i, off)) {
        *value = s->engine1542_config[i][off / 4];
        return true;
    }
    return false;
}


bool engine1543_capture_ready(NikonZ9State *s, unsigned j)
{
    /* Native ZR261: bank1, config8=2/configc=0/mask10=0x20,
     * four explicitly written pairs of header addresses (lo+high each),
     * no optional slot addresses. Both original firmware leaf setters
     * independently reproduce this transaction. No guessed slot-count
     * interpretation and no image/completion producer is added here. */
    uint32_t *c = s->engine1542_config[j + 10];
    return s->engine1543_capture_control_model && j == 1 &&
           s->engine1543_valid[j] == 15 && (c[1] & 0x100) &&
           c[2] == 2 && c[3] == 0 && c[4] == 0x20 &&
           s->engine1543_buffer_valid[j] == UINT64_C(0x000f000f000f000f);
}


/* Native383/483 coherent video config/header transaction. This is a functional admission
 * rule pinned to that original request, not a physical EXPEED specification.
 * The two alternating header pairs refer to an internal stream; never alias
 * them to RAM or reuse the finite-photo RAM-to-NV16 completion producer. */
/*
 * Z 6III C2.00 uses bank 1 for the video standby header. The driver
 * programs +0x04/+0x08/+0x0c/+0x10 and four rows of two address pairs,
 * then sub_40C26A3C sets the low control bits to START at 0x40c26a48.
 * The header addresses are internal stream tokens. Standby only needs
 * the control state and the existing live-view timing.
 */
bool z63_engine1543_standby_ready(NikonZ9State *s, unsigned j)
{
    const uint32_t *c = s->engine1542_config[11];

    return s->compat && !s->video_raw_transport_model && j == 1 &&
           s->engine1543_valid[j] == 15 &&
           s->engine1543_buffer_valid[j] == UINT64_C(0x000f000f000f000f) &&
           (c[1] & 0x100) && c[2] == 0x302 && c[3] == 0 && c[4] == 0x29 &&
           !s->capture_nv16_requested && !s->engine1542_pending[11];
}

bool engine1543_video_ready(NikonZ9State *s, unsigned j)
{
    if (!s->engine1543_video_control_model || !s->engine1543_capture_control_model || j != 1) {
        return false;
    }
    const uint32_t *c = s->engine1542_config[11];
    const uint32_t *a = s->engine1542_config[1];
    const uint32_t *src = s->engine1518[0].config;
    if (s->engine1543_valid[j] != 15 || !(c[1] & 0x100) || c[2] != 0x302 || c[3] || c[4] != 0x29 ||
            s->engine1543_buffer_valid[j] != UINT64_C(0x000f000f000f000f) ||
            (a[1] != 0x202 && a[1] != 0x200 &&
             !(s->video_receiver_before_supplier_model && a[1]==2)) || a[2] != 0x0f010000 || a[3] != 0x71200410 || a[4] != 1 ||
            !a[0x4c/4] || !a[0x50/4] || a[0x4c/4] > 4096 || a[0x50/4] > 2160 ||
            ((a[0x4c/4] | a[0x50/4]) & 1) || a[0x4c/4] * 9 != a[0x50/4] * 16 ||
            a[0x38/4] != ((a[0x4c/4] * 3 + 255) & ~255U) || a[0x3c/4] != a[0x38/4] ||
            src[0xbc/4] != 1 || src[0xc0/4] != 1 ||
            src[0xb0/4] != a[0x4c/4] * 3 || src[0xb4/4] != src[0xb0/4] ||
            s->capture_nv16_requested || s->engine1542_pending[11] || s->engine1542_pending[1]) {
        return false;
    }
    /* Original383/483 plane separation is half the latched RGB pitch.
     * Keep internal stream bases distinct from CPU RAM addresses. */
    /* Original486 uses the second observed internal bank topology.
     * Neither token represents CPU RAM; all four rows must agree. */
    uint64_t alternate = c[0x280/4] | ((uint64_t)c[0x284/4] << 32);
    if (alternate != UINT64_C(0xe000f780) && alternate != UINT64_C(0xe0043800)) {
        return false;
    }
    const uint64_t bases[4] = {
        UINT64_C(0xe0000000), alternate, UINT64_C(0xe0000000), alternate
    };
    for (unsigned row = 0; row < 4; row++) {
        for (unsigned plane = 0; plane < 2; plane++) {
            unsigned off = 0x200 + row * 0x80 + plane * 8;
            uint64_t pointer = c[off/4] | ((uint64_t)c[(off+4)/4] << 32);
            if (pointer != bases[row] + (plane ? a[0x38/4] / 2 : 0)) { return false; }
        }
    }
    return true;
}


bool engine1543_ready(NikonZ9State *s, unsigned j)
{
    /* Observed bank0: four configuration words and four rows of eight
     * paired 36-bit addresses, including explicit zero high words.
     * This admission rule is a functional assumption, not a chip spec. */
    return (s->engine1543_valid[j] == 15 &&
            s->engine1543_buffer_valid[j] == UINT64_MAX) ||
           engine1543_capture_ready(s, j) || engine1543_video_ready(s, j);
}


/* A held finite receiver may be reset after its real source/output
 * causes and all downstream output generations have been consumed. Native
 * second photos use103 rather than an explicit100 stop. This never changes
 * CPU/task state, emits no completion and does not retire pending ownership. */
bool capture_stream_can_rearm(NikonZ9State *s, unsigned j)
{
    if (!s->capture_stream_rearm_model || j != 1 || !s->engine1543_held[j] ||
        !s->capture_nv16_jobs || s->capture_nv16_requested || s->capture_nv16_failed ||
        s->engine1542_pending[1] || s->engine1542_pending[11] ||
        s->engine1518[0].pending) {
        return false;
    }
    if (s->capture_frame_pool_model) { return capture_pool_current_owned(s); }
    for (unsigned k = 0; k < 3; k++) {
        if (s->capture_nv16_jpeg_consumed[k] != s->capture_nv16_jobs) {
            return false;
        }
    }
    return true;
}


/* Native509 preserves its own complete header while adjacent source/supplier
 * settings change. Header START is not pixel readiness. This fallback only
 * reuses a previously accepted strict video program with every own word equal
 * (apart from the original low-two-bit control RMW), no live header/backend
 * owner and no output pending. Original pixel/DMA admission stays unchanged. */
bool engine1543_retained_video_start(NikonZ9State *s, unsigned j, uint64_t value)
{
    if (!s->engine1543_retained_start_model || !s->engine1543_video_control_model ||
        !s->engine1543_capture_control_model || !s->engine1543_video_program_known ||
        j!=1 || value!=0x101 || s->engine1543_active[j] || s->engine1543_held[j] ||
        s->engine1543_valid[j]!=15 || s->engine1543_buffer_valid[j]!=UINT64_C(0x000f000f000f000f) ||
        s->capture_nv16_requested || s->engine1542_pending[11] ||
        video_raw_packet_blocks_producer(s) || s->video_raw_frame_ready || s->engine152c_stream_pending ||
        s->engine1530_active || (s->engine1530_config[0x1c/4]&12)) { return false; }
    const uint32_t *c=s->engine1542_config[11],*prior=s->engine1543_latched[j];
    if ((c[1]&~3u)!=0x100 || (prior[1]&~3u)!=0x100 || c[2]!=0x302 || c[3] || c[4]!=0x29) { return false; }
    /* The written bitmap is four rows of16 words; native511 differs only
     * in inactive stale slots above400. Never modify those stored bytes or
     * treat them as current descriptors. Selected low/high words stay exact. */
    for (unsigned word=0;word<ARRAY_SIZE(s->engine1543_latched[j]);word++) {
        unsigned off=word*4;
        bool selected=off<0x200;
        if (off>=0x200 && off<0x3c0 && (off&0x7f)<0x40) {
            unsigned bit=((off-0x200)/0x80)*16+(off&0x7f)/4;
            selected=(s->engine1543_buffer_valid[j]&(UINT64_C(1)<<bit))!=0;
        }
        if (selected && word!=1 && c[word]!=prior[word]) { return false; }
    }
    return true;
}


bool engine1543_control_write(NikonZ9State *s, unsigned i,
                                    hwaddr addr, uint64_t value)
{
    unsigned j = i - 10, mode = value & 3;
    bool current_video = engine1543_video_ready(s, j);
    bool retained_video = mode==1 && !current_video && engine1543_retained_video_start(s,j,value);
    bool standby_video = value == 0x101 && z63_engine1543_standby_ready(s, j);
    bool video = current_video || retained_video || standby_video;
    bool rearm = mode == 3 && !video && s->engine1543_active[j] && capture_stream_can_rearm(s, j);
    /* z63-still-capture: the still's instance ends each capture held (2)
     * and is never stopped (0); held, it has stopped at its frame boundary,
     * and the next still's mode 3 re-arms it. Upstream's own re-arm is a
     * narrower case of the same thing and is left as it is. */
    bool z63_rearm = s->z63_still && mode == 3 && s->engine1543_held[j];
    if (value & ~0x103u ||
        (mode == 1 && ((!engine1543_ready(s, j) && !retained_video &&
                        !standby_video) || s->engine1543_active[j])) ||
        (mode == 3 && s->engine1543_active[j] && !rearm && !z63_rearm)) {
        unknown_access(s, addr, value, 4, true);
        return true;
    }
    if (z63_rearm) {
        s->engine1543_active[j] = s->engine1543_held[j] = false;
    }
    if (s->capture_nv16_model && j == 1 && mode == 1 && !video && !capture_nv16_prepare(s)) {
        unknown_access(s, addr, value, 4, true); return true;
    }
    if (rearm) {
        s->engine1543_active[j] = s->engine1543_held[j] = false;
        s->capture_stream_rearms++;
    }
    s->engine1542_config[i][1] = value;
    s->engine1543_valid[j] |= 1;
    if (mode == 1) {
        memcpy(s->engine1543_latched[j], s->engine1542_config[i],
               sizeof(s->engine1543_latched[j]));
        s->engine1543_active[j] = true;
        s->engine1543_held[j] = false;
        s->engine1543_starts[j]++;
        if (current_video) { s->engine1543_video_program_known=true; }
        if (retained_video) { s->engine1543_retained_starts++; }
        if (s->video_raw_transport_model && j == 1 &&
            (current_video || retained_video)) {
            s->video_raw_ring_latched = false;
        }
        if (s->raw_pipeline_model && j == 0) {
            s->raw_pipeline_row = 0;
            s->raw_pipeline_bank = s->engine1542_config[i][2] & 1;
            s->raw_pipeline_wait_bank = false;
            s->raw_pipeline_refill_notified = false;
        }
    } else if (mode == 0) {
        if (s->engine1543_active[j]) {
            s->engine1543_stops[j]++;
        }
        s->engine1543_active[j] = s->engine1543_held[j] = false;
    } else if (mode == 2 && s->engine1543_active[j]) {
        s->engine1543_held[j] = true;
        s->engine1543_holds[j]++;
    }
    if (s->capture_nv16_model && j == 1) {
        if (mode == 0) { capture_nv16_cancel(s); }
        else if (mode == 1 && !video) { capture_nv16_try(s); }
    }
    /* Existing control stays unchanged unless the opt-in actual RAM capture
     * stream completes all three outputs. No CPU/OS-state intervention. */
    {
        fprintf(stderr, "Z9_ENGINE1543_CONTROL cpu=%d pc=0x%" PRIx64 " base=0x%x value=0x%" PRIx64 " active=%d held=%d\n",
                 current_cpu ? current_cpu->cpu_index : -1,
                 current_cpu ? ARM_CPU(current_cpu)->env.pc : 0,
                 engine1542_bases[i], value, s->engine1543_active[j], s->engine1543_held[j]);
    }
    return true;
}


bool primary_d980_submitted_geometry(NikonZ9State *s, unsigned *format,
                                            unsigned *width, unsigned *height,
                                            unsigned *stride)
{
    if (!s->engine153_deferred_input_model || !s->primary_d980_submits) {
        return false;
    }
    const uint32_t *d = s->primary_d980_submitted;
    unsigned bank = d[7];
    if (bank > 1) {
        return false;
    }
    for (unsigned slot = 0; slot < 4; slot++) {
        unsigned at = 12 + bank * 8 + slot * 2;
        if (slot && !d[at] && !d[at + 1]) {
            continue;
        }
        uint64_t encoded, physical;
        if (!primary_d980_description(s, d, slot, width, height, stride,
                                      &encoded, &physical)) {
            return false;
        }
    }
    *format = d[0];
    return true;
}


const unsigned engine1542_ram_input_offsets[] = {
    4, 8, 0xc, 0x10, 0x20, 0x24, 0x28, 0x2c,
    0x38, 0x3c, 0x40, 0x48, 0x4c, 0x50
};


bool engine1542_ram_input_ready(NikonZ9State *s)
{
    const uint32_t *c = s->engine1542_config[2];
    unsigned w = c[0x4c / 4], h = c[0x50 / 4], pitch = c[0x38 / 4];
    uint64_t y = capture_nv16_address(c, 0x20), uv = capture_nv16_address(c, 0x28);
    uint64_t n = (uint64_t)pitch * h;
    int movie = video_preview_source(s,y,uv,w,h,pitch);
    unsigned sub = movie >= 0 ? s->video_preview_sub[movie] : 1;
    /* Native510's finite RAM-input transaction only. Requiring all source
     * address words distinguishes a missing high word from explicit zero.
     * This checks control admission, not provenance or pixel processing. */
    return s->engine1542_ram_input_valid == 0x3fff &&
        (c[1] == 0x1002 || c[1] == 0x1000) &&
        c[2] == 0x10000000 && c[3] == 0x71000010 && c[4] == 1 &&
        c[0x40 / 4] == 0x0f000022 && c[0x48 / 4] == 0x11 &&
        w && !(w & 1) && w <= 16384 && h && h <= 8192 &&
        pitch >= w && pitch <= 32768 && c[0x3c / 4] == pitch &&
        capture_nv16_span(s, y, n) && capture_nv16_span(s, uv, n / sub) &&
        (!(h % sub)) && (y + n <= uv || uv + n / sub <= y);
}


bool engine1542_ram_input_control(NikonZ9State *s, hwaddr addr, uint64_t value)
{
    uint32_t *c = s->engine1542_config[2];
    if (value == 0x1001) {
        if (s->engine1542_ram_input_active || !engine1542_ram_input_ready(s) ||
            (s->engine1542_pending[2] & 0x11)) {
            goto invalid;
        }
        if (s->capture_thumbnail_model && !capture_thumbnail_prepare(s)) { goto invalid; }
        c[1] = value;
        memcpy(s->engine1542_ram_input_latched, c, sizeof(s->engine1542_ram_input_latched));
        s->engine1542_ram_input_active = true;
        s->engine1542_ram_input_starts++;
        if (s->capture_thumbnail_model) { capture_thumbnail_run(s); }
    } else if (value == 0x1000 && (c[1] & ~3u) == 0x1000) {
        c[1] = value;
        if (s->engine1542_ram_input_active) { s->engine1542_ram_input_stops++; }
        s->engine1542_ram_input_active = false;
    } else {
        goto invalid;
    }
    fprintf(stderr, "Z9_A2_RAM_INPUT_CONTROL value=%" PRIx64 " active=%d starts=%" PRIu64
        "; snapshot only, no pixels or completion\n", value,
        s->engine1542_ram_input_active, s->engine1542_ram_input_starts);
    return true;
invalid:
    unknown_access(s, addr, value, 4, true);
    return true;
}


void z63_playback_resize_run(NikonZ9State *s)
{
    const uint32_t *a = s->engine1542_config[1];
    const uint32_t *b = s->engine1542_config[11];
    uint64_t sy = capture_nv16_address(a, 0x20);
    uint64_t suv = capture_nv16_address(a, 0x28);
    unsigned sw = a[0x4c / 4], sh = a[0x50 / 4], sp = a[0x38 / 4];
    unsigned scp = a[0x3c / 4] ? a[0x3c / 4] : sp;
    unsigned fmt = 1;
    uint64_t dy = capture_nv16_address(b, 0x20);
    uint64_t duv = capture_nv16_address(b, 0x28);
    unsigned dw = b[0x4c / 4], dh = b[0x50 / 4], dp = b[0x38 / 4];
    uint32_t valid = s->z63_playback_resize_valid;
    unsigned crows;
    uint8_t *src, *dst;
    bool src_ok, dst_ok, from_jdec = false;

    if (!(valid & 0x1) || !(valid & 0x4) || !(valid & 0x10) ||
        !(valid & 0x200) || !(valid & 0x400) || !sw || !sh || !sp ||
        sw > 16384 || sh > 8192 || sp < sw || sp > 32768) {
        sy = s->z63_jdec_y;
        suv = s->z63_jdec_uv;
        sw = s->z63_jdec_w;
        sh = s->z63_jdec_h;
        sp = s->z63_jdec_yp;
        scp = s->z63_jdec_cp;
        fmt = s->z63_jdec_format;
        from_jdec = true;
    }
    if (!dy || !duv) {
        dy = capture_nv16_address(b, 0x200);
        duv = capture_nv16_address(b, 0x208);
    }
    if (!dw || !dh || !dp) {
        dw = sw;
        dh = sh;
        dp = dw;
    }
    if ((from_jdec && !s->z63_jdec_frame) ||
        !sw || !sh || !sp || (sw & 1) || !dw || !dh ||
        (dw & 1) || dp < dw || sw > 16384 || sh > 8192 || dw > 16384 ||
        dh > 8192 || sp > 32768 || dp > 32768 || fmt < 1 || fmt > 2) {
        if (!s->z63_playback_resize_skipped) {
            fprintf(stderr, "Z63_PLAYBACK_RESIZE: A1 start with no usable "
                    "NV16 source/destination; acknowledged without pixels "
                    "(declared limit, see z9lab_attach.c.in)\n");
            s->z63_playback_resize_skipped = true;
        }
        return;
    }
    crows = fmt == 2 ? (sh + 1) / 2 : sh;
    src_ok = (uint64_t)sp * sh <= 64 * MiB &&
             (uint64_t)scp * crows <= 64 * MiB &&
             dma_ram_range(s, sy, (uint64_t)sp * sh) &&
             dma_ram_range(s, suv, (uint64_t)scp * crows);
    dst_ok = (uint64_t)dp * dh <= 64 * MiB &&
             dma_ram_range(s, dy, (uint64_t)dp * dh) &&
             dma_ram_range(s, duv, (uint64_t)dp * dh);
    if (!src_ok || !dst_ok) {
        if (!s->z63_playback_resize_skipped) {
            fprintf(stderr, "Z63_PLAYBACK_RESIZE: source %" PRIx64 "/%"
                    PRIx64 " or destination %" PRIx64 "/%" PRIx64
                    " is outside RAM; acknowledged without pixels\n",
                    sy, suv, dy, duv);
            s->z63_playback_resize_skipped = true;
        }
        return;
    }
    src = g_malloc((size_t)sp * sh + (size_t)scp * crows);
    dst = g_malloc((size_t)dp * dh * 2);
    if (address_space_read(&address_space_memory, sy, MEMTXATTRS_UNSPECIFIED,
                           src, (size_t)sp * sh) != MEMTX_OK ||
        address_space_read(&address_space_memory, suv, MEMTXATTRS_UNSPECIFIED,
                           src + (size_t)sp * sh,
                           (size_t)scp * crows) != MEMTX_OK) {
        g_free(src);
        g_free(dst);
        return;
    }
    for (unsigned r = 0; r < dh; r++) {
        unsigned sr = (uint64_t)r * sh / dh;
        unsigned cr = fmt == 2 ? sr / 2 : sr;
        uint8_t *yout = dst + (size_t)r * dp;
        uint8_t *cout = dst + (size_t)dh * dp + (size_t)r * dp;

        for (unsigned x = 0; x < dw; x++) {
            yout[x] = src[(size_t)sr * sp + (uint64_t)x * sw / dw];
        }
        for (unsigned x = 0; x < dw; x += 2) {
            unsigned sx = ((uint64_t)x * sw / dw) & ~1u;
            const uint8_t *p = src + (size_t)sp * sh + (size_t)cr * scp + sx;

            cout[x] = p[0];
            cout[x + 1] = p[1];
        }
    }
    address_space_write(&address_space_memory, dy, MEMTXATTRS_UNSPECIFIED,
                        dst, (size_t)dp * dh);
    address_space_write(&address_space_memory, duv, MEMTXATTRS_UNSPECIFIED,
                        dst + (size_t)dh * dp, (size_t)dp * dh);
    g_free(src);
    g_free(dst);
    s->z63_playback_resize_jobs++;
    s->z63_playback_resize_bytes += (uint64_t)dp * dh * 2;
    s->engine1542_pending[1] |= 0x11;
    s->engine1542_pending[11] |= 0x1;
    raw_pipeline_irq_update(s);
    fprintf(stderr, "Z63_PLAYBACK_RESIZE: job=%" PRIu64 " %ux%u/%u -> "
            "%" PRIx64 "/%" PRIx64 " %ux%u/%u, %" PRIu64 " bytes\n",
            s->z63_playback_resize_jobs, sw, sh, sp, dy, duv, dw, dh, dp,
            s->z63_playback_resize_bytes);
}


bool z63_playback_resize_control(NikonZ9State *s, hwaddr addr,
                                        uint64_t value)
{
    if (value == 0x5001) {
        if (s->z63_playback_resize_active) {
            unknown_access(s, addr, value, 4, true);
            return true;
        }
        memcpy(s->z63_playback_resize_latched, s->engine1542_config[1],
               sizeof(s->z63_playback_resize_latched));
        s->z63_playback_resize_active = true;
        z63_playback_resize_run(s);
    } else if (value == 0x5000) {
        s->z63_playback_resize_active = false;
    } else {
        unknown_access(s, addr, value, 4, true);
    }
    return true;
}


bool engine1542_write(NikonZ9State *s, hwaddr addr, uint64_t value,
                             unsigned size)
{
    unsigned off;
    int i = engine1542_instance(s, addr, size, &off);
    if (i < 0) {
        return false;
    }
    if (off == engine1542_status(i)) {
        s->engine1542_pending[i] &= ~value;
        s->engine1542_acks[i]++;
        raw_pipeline_irq_update(s);
        return true;
    }
    if (s->engine1543_control_model && i >= 10 && i < 13 && off == 4) {
        return engine1543_control_write(s, i, addr, value);
    }
    if (s->video_preview_model && i == 1 && off == 4 && (value & 3) == 1) {
        if (value != 0x3801 || !video_preview_transfer(s)) {
            unknown_access(s, addr, value, size, true);
        }
        return true;
    }
    if (s->engine1542_ram_input_model && i == 2 && off == 4) {
        if ((value & 3) == 1 || (value & 3) == 0) {
            return engine1542_ram_input_control(s, addr, value);
        }
        if (s->engine1542_ram_input_active) {
            unknown_access(s, addr, value, size, true); return true;
        }
    }
    if (s->z63_playback_resize_model && i == 1 && off == 4 &&
        (value == 0x5000 || value == 0x5001)) {
        return z63_playback_resize_control(s, addr, value);
    }
    if (s->z63_playback_resize_model && (i == 1 || i == 11)) {
        int pi = z63_playback_resize_offset(off);

        if (pi >= 0) {
            s->engine1542_config[i][off / 4] = value;
            s->z63_playback_resize_valid |= 1u << pi;
            return true;
        }
    }
    if (s->raw_pipeline_output_done && i == 14 && z63_e_histogram_mask(off)) {
        /* z63-lv-frame-done: a start arms E's next frame end, as its
         * enable does; storage otherwise. */
        if (value & ~(uint64_t)z63_e_histogram_mask(off)) {
            unknown_access(s, addr, value, size, true);
            return true;
        }
        s->engine1542_config[i][off / 4] = value;
        if (off == 0 && value == 1) {
            s->z63_e_armed = true;
        }
        return true;
    }
    uint32_t mask = engine1542_mask(i, off);
    if (!mask) {
        return false;
    }
    /* 40c2719c programs lowbits2; 40c2673c programs lowbits3.
     * Neither is evidence for executing a transfer. Lowbits1 stays strict. */
    if ((value & ~mask) || (i < 13 && off == 4 && (value & 3) == 1) ||
        (i < 3 && off == 4 && (value & 3) == 3) ||
        (i >= 15 && i < 22 && off == 4 && value != 1 && value != 3 && value != 4)) {
        unknown_access(s, addr, value, size, true);
        return true;
    }
    s->engine1542_config[i][off / 4] = value;
    if (i == 14 && off == 0x50 && (value & 1)) {
        s->z63_e_armed = true;          /* z63-lv-frame-done */
    }
    video_preview_written(s, i, off);
    if (s->video_main_model && i==10 && off>=0x200 && off<0x600 &&
        (off&0x7f)>=0x40 && (off&0x7f)<0x50) {
        unsigned bank=(off-0x200)/0x200;
        unsigned bit=(((off-0x200)&0x1ff)/0x80)*4+((off&0x7f)-0x40)/4;
        s->video_main_valid[bank]|=1U<<bit;
        s->video_main_written[bank]|=1U<<bit;
    }
    if (s->engine1542_ram_input_model && i == 2) {
        for (unsigned j = 0; j < ARRAY_SIZE(engine1542_ram_input_offsets); j++) {
            if (off == engine1542_ram_input_offsets[j]) { s->engine1542_ram_input_valid |= 1u << j; }
        }
    }
    if (s->raw_pipeline_model && i == 10 && off >= 0x200 && off < 0x600 &&
        (off & 0x7f) < 0x40) {
        unsigned bank = (off - 0x200) / 0x200;
        unsigned bit = (((off - 0x200) & 0x1ff) / 0x80) * 16 + (off & 0x7f) / 4;
        s->raw_pipeline_bank_written[bank] |= UINT64_C(1) << bit;
    }
    raw_pipeline_irq_update(s);
    if (s->engine1543_control_model && i >= 10 && i < 13) {
        unsigned j = i - 10;
        if (off == 8 || off == 0xc || off == 0x10) {
            s->engine1543_valid[j] |= 1u << (off == 8 ? 1 : off == 0xc ? 2 : 3);
        }
        if (off >= 0x200 && off < 0x3c0 && (off & 0x7f) < 0x40) {
            unsigned bit = ((off - 0x200) / 0x80) * 16 + (off & 0x7f) / 4;
            s->engine1543_buffer_valid[j] |= UINT64_C(1) << bit;
        }
    }
    return true;
}




void engine153_irq_update(NikonZ9State *s, unsigned bank)
{
    if (s->engine153_irq[bank]) {
        qemu_set_irq(s->engine153_irq[bank],
            (s->engine153_frame_pass_model || s->engine153_inplace_identity_model) &&
            (s->engine153_pending[bank] & s->engine153_config[bank][0x20 / 4]));
    }
}


/* Native606 submits another physical buffer while the previous bank still
 * awaits input. Admission may name a fully submitted D980 slot, but completion
 * below still requires a new actual DMA to that exact physical address. */
bool engine153_future_source(NikonZ9State *s, uint64_t source)
{
    const uint32_t *d = s->primary_d980_submitted;
    unsigned fmt, w, h, stride;
    if (!s->engine153_deferred_input_model || !s->primary_d980_submits || d[7] > 1) {
        return false;
    }
    if (s->primary_d980_frames && s->primary_d980_cache) {
        if (d[0] != s->primary_d980_cache_format ||
            (d[1] >> 16) != s->primary_d980_cache_width ||
            (d[2] >> 16) != s->primary_d980_cache_height ||
            d[4] != s->primary_d980_cache_stride) {
            return false;
        }
    } else if (!primary_d980_submitted_geometry(s, &fmt, &w, &h, &stride)) {
        return false;
    }
    for (unsigned slot = 0; slot < 4; slot++) {
        unsigned at = 12 + d[7] * 8 + slot * 2;
        uint64_t encoded = d[at] | ((uint64_t)d[at + 1] << 32);
        if (encoded == source + UINT64_C(0x400000000)) { return true; }
    }
    return false;
}


bool engine153_frame_pass(NikonZ9State *s, unsigned bank, bool validate_only)
{
    uint32_t *c = s->engine153_config[bank];
    uint64_t program = c[0x48 / 4] | ((uint64_t)c[0x4c / 4] << 32);
    uint64_t source = c[0xb4 / 4] | ((uint64_t)c[0xb0 / 4] << 32);
    uint64_t target = c[0xdc / 4] | ((uint64_t)c[0xd8 / 4] << 32);
    if (s->engine153_inplace_identity_model) { target = source; }
    uint8_t descriptor[0x7c0];
    unsigned ref_format = 0, ref_w = 0, ref_h = 0, ref_stride = 0;
    if (!(s->engine153_frame_pass_model || s->engine153_inplace_identity_model) || (bank != 1 && !s->engine153_alternate_bank_model) || s->engine153_pending[bank] ||
        c[4 / 4] || c[0] || c[0x10 / 4] || c[0x14 / 4] || c[0x18 / 4] ||
        c[0x24 / 4] || c[0x44 / 4] != 1 || c[0x50 / 4] ||
        c[0x60 / 4] || c[0x64 / 4] || c[0x6c / 4] || c[0x70 / 4] || c[0x90 / 4] ||
        c[0x74 / 4] != 1 || c[0x94 / 4] != 1 ||
        c[0x78 / 4] || c[0x7c / 4] || c[0x80 / 4] ||
        c[0x98 / 4] || c[0x9c / 4] || c[0xa0 / 4] ||
        !primary_d980_effective_geometry(s, validate_only, &ref_format, &ref_w, &ref_h, &ref_stride) ||
        (!validate_only && (s->engine153_consumed_dma_frame[bank] == s->primary_d980_frames ||
        (s->engine153_alternate_bank_model &&
         MAX(s->engine153_consumed_dma_frame[0], s->engine153_consumed_dma_frame[1]) == s->primary_d980_frames))) ||
        (source != s->primary_d980_last_physical &&
         (!validate_only || !engine153_future_source(s,source))) || (program & 31) ||
        program < UINT64_C(0xa00000000) || program >= UINT64_C(0xa40000000) ||
        !dma_ram_range(s, program, sizeof(descriptor)) ||
        address_space_read(&address_space_memory, program, MEMTXATTRS_UNSPECIFIED,
            descriptor, sizeof(descriptor)) != MEMTX_OK) { return false; }
    uint32_t dimensions = ldl_le_p(descriptor + 0x90);
    unsigned width = dimensions & 0x3fff, height = (dimensions >> 16) & 0x3fff;
    unsigned pitch = ldl_le_p(descriptor + 4) & 0x7fff;
    size_t bytes = (size_t)pitch * height;
    if ((ldl_le_p(descriptor) & 3) != ref_format ||
        (ref_format != 2 &&
         !(ref_format == 1 && s->primary_d980_packed14_model &&
           s->engine153_inplace_identity_model)) ||
        width != ref_w || height != ref_h ||
        pitch != ref_stride || !bytes || bytes > 128 * MiB ||
        (source & 31) || (target & 31) ||
        source < UINT64_C(0x800000000) || target < UINT64_C(0x800000000) ||
        source > UINT64_C(0x900000000) - bytes || target > UINT64_C(0x900000000) - bytes ||
        !dma_ram_range(s, source, bytes) || !dma_ram_range(s, target, bytes) ||
        (!s->engine153_inplace_identity_model &&
         target < source + bytes && source < target + bytes)) { return false; }
    if (validate_only) { return true; }
    /* Neutral algorithm approximation: retain every input pixel and padding
     * byte. Internal pyramid/scratch results are intentionally unsupported.
     * Consume RAM produced by actual D980, not the host source/cache. */
    uint8_t *pixels = g_malloc(bytes);
    if (address_space_read(&address_space_memory, source, MEMTXATTRS_UNSPECIFIED,
            pixels, bytes) != MEMTX_OK ||
        address_space_write(&address_space_memory, target, MEMTXATTRS_UNSPECIFIED,
            pixels, bytes) != MEMTX_OK) { g_free(pixels); return false; }
    if (s->engine153_inplace_identity_model) {
        uint64_t hash = UINT64_C(14695981039346656037);
        for (size_t at = 0; at < bytes; at++) {
            hash ^= pixels[at]; hash *= UINT64_C(1099511628211);
        }
        s->engine153_identity_hash = hash;
    }
    g_free(pixels);
    s->engine153_consumed_dma_frame[bank] = s->primary_d980_frames;
    s->engine153_jobs[bank]++;
    s->engine153_bytes[bank] += bytes;
    s->engine153_last_source[bank] = source;
    s->engine153_last_target[bank] = target;
    s->engine153_pending[bank] = 1;
    fprintf(stderr, "Z9_153_FRAME_PASS bank=%u source=%" PRIx64 " target=%" PRIx64
        " bytes=%zu geometry=%ux%u stride=%u; neutral functional approximation\n",
        bank, source, target, bytes, width, height, pitch);
    return true;
}



/* One outstanding future-frame request per bank. Config and descriptor are
 * frozen until completion or explicit control-clear cancellation. This is a
 * functional producer/consumer timing model, not measured silicon timing. */
bool engine153_deferred_queue(NikonZ9State *s, unsigned bank)
{
    uint32_t *c=s->engine153_config[bank];
    uint64_t program=c[0x48/4] | ((uint64_t)c[0x4c/4]<<32);
    if (!s->engine153_deferred_input_model || s->engine153_waiting[bank] ||
        !engine153_frame_pass(s,bank,true)) { return false; }
    if (address_space_read(&address_space_memory,program,MEMTXATTRS_UNSPECIFIED,
        s->engine153_wait_descriptor[bank],0x7c0)!=MEMTX_OK) { return false; }
    s->engine153_waiting[bank]=true;s->engine153_wait_failed[bank]=false;
    s->engine153_wait_after[bank]=s->primary_d980_frames;
    s->engine153_wait_requests[bank]++;
    return true;
}


void engine153_deferred_try(NikonZ9State *s)
{
    if (!s->engine153_deferred_input_model) { return; }
    for (unsigned bank=0;bank<2;bank++) {
        uint32_t *c=s->engine153_config[bank];
        if (!s->engine153_waiting[bank] || s->engine153_wait_failed[bank] ||
            s->primary_d980_frames<=s->engine153_wait_after[bank] ||
            MAX(s->engine153_consumed_dma_frame[0],s->engine153_consumed_dma_frame[1])==s->primary_d980_frames) { continue; }
        /* Another bank's new frame must neither satisfy nor fail this
         * request. Each admitted buffer retains ownership until its own DMA. */
        uint64_t source=c[0xb4/4] | ((uint64_t)c[0xb0/4]<<32);
        if (source!=s->primary_d980_last_physical) { continue; }
        uint8_t descriptor[0x7c0];
        uint64_t program=c[0x48/4] | ((uint64_t)c[0x4c/4]<<32);
        if (address_space_read(&address_space_memory,program,MEMTXATTRS_UNSPECIFIED,
            descriptor,sizeof(descriptor))!=MEMTX_OK ||
            memcmp(descriptor,s->engine153_wait_descriptor[bank],sizeof(descriptor))) {
            s->engine153_wait_failed[bank]=true;continue;
        }
        c[1]=0;
        bool done=engine153_frame_pass(s,bank,false);
        c[1]=1;
        if (!done) { s->engine153_wait_failed[bank]=true;continue; }
        s->engine153_waiting[bank]=false;s->engine153_wait_completions[bank]++;
        engine153_irq_update(s,bank);
    }
    engine151_capture_wait_try(s);
}

bool video_processing_input_idle(NikonZ9State *s)
{
    return !(s->engine150c_active&0xc000) && !video_raw_packet_blocks_producer(s) && !s->video_raw_frame_ready &&
        !s->engine152c_stream_requested && !s->engine152c_stream_pending && !s->engine1530_active &&
        !s->video_backend_drain_requested[0] && !s->video_backend_drain_requested[1] &&
        !s->video_backend_drain_done[0] && !s->video_backend_drain_done[1] &&
        !(s->engine1530_config[0x1c/4]&12) && !(s->engine151_pending[0]&8) &&
        !(s->engine1518[0].pending&0x08100000);
}

bool video_nr_reset_access(NikonZ9State *s, hwaddr addr,
                                  uint64_t value, unsigned size)
{
    if (!s->video_nr_reset_model || (addr!=0x0d154248 && addr!=0x0d154348) ||
        !(value&UINT64_C(0x01800000))) { return false; }
    bool fresh = video_nr_fresh_release(s, addr, value, size);
    bool empty_assert = video_nr_empty_assert(s, addr, value, size);
    bool target_active = s->video_initial_reset_model &&
        (((value & 0x800000) && s->video_processing_ports[0][0]) ||
         ((value & 0x1000000) && s->video_processing_ports[1][0]));
    if (size!=4 || !value || (value&~UINT64_C(0x01800000)) || target_active || ((!fresh && !empty_assert) && (
        (s->engine150c_active&0xc000) || video_raw_packet_blocks_producer(s) || s->video_raw_frame_ready ||
        s->engine152c_stream_requested || s->engine152c_stream_pending || s->engine1530_active ||
        s->video_backend_drain_requested[0] || s->video_backend_drain_requested[1] ||
        s->video_backend_drain_done[0] || s->video_backend_drain_done[1] ||
        (s->engine1530_config[0x1c/4]&12) || (s->engine151_pending[0]&8) ||
        (s->engine1518[0].pending&0x08100000)))) {
        unknown_access(s,addr,value,size,true);return true;
    }
    bool release=addr==0x0d154248;
    for (unsigned i=0;i<2;i++) {
        if (!(value&(UINT32_C(0x00800000)<<i))) { continue; }
        if (release) {
            s->video_nr_reset_releases[i]++;
            if (fresh) { s->video_nr_initial_releases[i]++; }
        } else { s->video_nr_reset_asserts[i]++; }
    }
    if (release) { s->peripheral_release8|=value; } else { s->peripheral_release8&=~value; }
    return true;
}


/* Original ZR receiver40e311f8 and decoder40e30a40 hold404 then
 * request+c. Each ISR reads/W1C1c; callbacks40ec9abc/40ec9028
 * translate status bit3 into event10. End8 is distinct from data4.
 * Model only the declared internal-RAW path and stopped/held producer.
 * Existing completed data and downstream pixel owners are never ACKed. */
bool video_backend_drain_control(NikonZ9State *s, hwaddr addr,
                                        uint64_t value, unsigned size)
{
    if (!s->video_backend_drain_model ||
        (addr!=0x152c000c && addr!=0x1530000c)) { return false; }
    unsigned i=addr==0x1530000c;
    uint32_t *c=i ? s->engine1530_config : s->engine152c_config[0];
    bool active=i ? s->engine1530_active : s->engine152c_stream_requested;
    /* Native676 disables this real endpoint before hold/STOP, while ISP1
     * still receives the sensor. The local enable0 fences this receiver,
     * not the entire sensor. A reset/never-started port has no such token. */
    bool local_fence=s->video_backend_locally_disabled[i] && !active && !c[8/4];
    bool source_held=!(s->engine150c_active&0x4000) || (s->engine_150c_init[0x18/4]&0x4000);
    /* Native501 stops a real, active receiver after primary reset retires
     * its D980 descriptor. That descriptor admits new RAW frames; it does
     * not own backend STOP. Preserve the known active endpoint, hold,
     * producer fence, duplicate and actual packet/data/end retirement. */
    if (!s->bootstrap_fixtures || !s->video_raw_transport_model || size!=4 || value!=1 ||
        c[0x404/4]!=1 || (!active && !local_fence) || (!source_held && !local_fence) ||
        s->video_backend_drain_requested[i] || s->video_backend_drain_done[i]) {
        s->video_backend_reject_valid=true;s->video_backend_reject_port=i;
        s->video_backend_reject_size=size;s->video_backend_reject_value=value;
        s->video_backend_reject_descriptor=video_raw_descriptor(s);
        s->video_backend_reject_active=active;
        s->video_backend_reject_source_active=s->engine150c_active;
        s->video_backend_reject_source_hold=s->engine_150c_init[0x18/4];
        s->video_backend_reject_hold=c[0x404/4];
        s->video_backend_reject_owned=i ? s->video_raw_frame_ready : s->video_raw_packet_owned;
        s->video_backend_reject_pending=i ? s->engine1530_config[0x1c/4] : s->engine152c_stream_pending;
        s->video_backend_reject_requested=s->video_backend_drain_requested[i];
        s->video_backend_reject_done=s->video_backend_drain_done[i];
        unknown_access(s,addr,value,size,true);return true;
    }
    s->video_backend_drain_requested[i]=true;s->video_backend_drain_requests[i]++;
    c[0xc/4]=1;c[8/4]=0;
    s->video_backend_locally_disabled[i]=false;
    if (i && active) { s->engine1530_active=false;s->engine1530_stops++; }
    else if (!i && active) { s->engine152c_stream_requested=false;s->engine152c_stream_cancels++; }
    return true;
}

void video_backend_drain_tick(NikonZ9State *s)
{
    if (!s->video_backend_drain_model) { return; }
    for (unsigned i=0;i<2;i++) {
        uint32_t *pending=i ? &s->engine1530_config[0x1c/4] : &s->engine152c_stream_pending;
        bool owned=i ? s->video_raw_frame_ready : video_raw_packet_blocks_producer(s);
        if (!s->video_backend_drain_requested[i] || s->video_backend_drain_done[i] ||
            owned || (*pending&(4|8))) { continue; }
        uint32_t *c=i ? s->engine1530_config : s->engine152c_config[0];
        s->video_backend_drain_done[i]=true;s->video_backend_drain_events[i]++;
        c[0xc/4]=0;*pending|=8;
        if (i) { video_raw_decoder_irq_update(s); }else { engine152c_stream_irq_update(s); }
    }
}

void video_backend_drain_ack(NikonZ9State *s, unsigned i, uint32_t value)
{
    uint32_t pending=i ? s->engine1530_config[0x1c/4] : s->engine152c_stream_pending;
    if (s->video_backend_drain_model && s->video_backend_drain_done[i] && (pending&value&8)) {
        s->video_backend_drain_acks[i]++;s->video_backend_drain_done[i]=false;
        s->video_backend_drain_requested[i]=false;
    }
}


/* Original40e309e4/40e30a40 source/start/stop. Processing result words
 * stay strict; control admission never produces pixels or a completion. */
bool engine1530_stream_control(NikonZ9State *s, hwaddr addr,
                                      uint64_t value, unsigned size)
{
    if (video_backend_drain_control(s,addr,value,size)) { return true; }
    if (s->video_backend_drain_model && addr==0x15300008 && value &&
        (s->video_backend_drain_requested[1] || s->video_backend_drain_done[1])) { goto invalid; }
    if (!s->video_peripheral_control_model ||
        (addr != 0x15300008 && addr != 0x1530000c && addr != 0x15b00038)) { return false; }
    if (size != 4 || value > 1 || !s->engine153_config_model) { goto invalid; }
    if (addr == 0x15b00038) {
        if (value && (!s->video_peripheral_latched || s->video_peripheral_pending)) { goto invalid; }
        s->engine15b0_config[0x38/4]=value;return true;
    }
    if (addr == 0x1530000c) {
        if (value && !s->engine1530_config[0x404/4]) { goto invalid; }
        if (value && s->engine1530_active) { s->engine1530_active=false;s->engine1530_stops++; }
        s->engine1530_config[0xc/4]=value;return true;
    }
    if (value) {
        if (s->engine1530_active || s->engine1530_config[0x404/4] ||
            !s->engine1530_config[0x14/4] || !s->engine15b0_config[0x38/4] ||
            !s->video_peripheral_latched || s->video_peripheral_pending) { goto invalid; }
        s->engine1530_active=true;s->engine1530_starts++;s->video_backend_locally_disabled[1]=false;
    } else if (s->engine1530_active) {
        s->video_backend_locally_disabled[1]=true;
        s->engine1530_active=false;s->engine1530_stops++;
    }
    s->engine1530_config[8/4]=value;return true;
invalid:
    unknown_access(s,addr,value,size,true);return true;
}


uint32_t *engine1530_config_register(NikonZ9State *s, hwaddr addr,
                                          uint32_t *mask, unsigned *off, bool *core)
{
    *mask = 0;
    if (!s->engine153_config_model || (addr & 3)) { return NULL; }
    *core = addr >= 0x15b00000 && addr < 0x15b000b0;
    if (*core) {
        *off = addr - 0x15b00000;
        switch (*off) {
        case 0x2c: *mask = 0xff; break;
        case 0x38: *mask = 1; break;
        case 0x3c: case 0x4c: case 0x84: *mask = UINT32_MAX; break;
        case 0xa0: *mask = 0x7fff; break;
        case 0xa4: case 0xa8: case 0xac: *mask = 0xffff; break;
        }
        return *mask ? &s->engine15b0_config[*off / 4] : NULL;
    }
    if (addr < 0x15300000 || addr >= 0x1530055c) { return NULL; }
    *off = addr - 0x15300000;
    switch (*off) {
    case 0: case 4: case 8: case 0xc: case 0x14: case 0x404:
    case 0x104: case 0x108: *mask = 1; break;
    case 0x18: *mask = UINT32_MAX; break;
    case 0x1c: *mask = 0x7ff; break;
    case 0x100: case 0x10c: case 0x110: case 0x114: case 0x118: *mask = 0xff; break;
    case 0x500: case 0x508: case 0x50c:
    case 0x514: case 0x51c: case 0x520: case 0x534: *mask = UINT32_MAX; break;
    case 0x504: case 0x518: *mask = 0xfff; break;
    case 0x510: case 0x524: *mask = 3; break;
    case 0x528: *mask = 7; break;
    case 0x52c: case 0x530: *mask = 0x7f; break;
    case 0x544: case 0x550: *mask = 0xffff; break;
    case 0x548: case 0x54c: *mask = 0x3fff; break;
    case 0x554: *mask = 0xf; break;
    case 0x558: *mask = 0x7ff; break;
    }
    /* Three planes, each two banks of four36-bit addresses. */
    for (unsigned plane = 0; plane < 3; plane++) {
        unsigned begin = 0x120 + plane * 0x100;
        if (*off >= begin && *off < begin + 0x40) {
            *mask = (*off & 4) ? 0xf : UINT32_MAX;
        }
    }
    return *mask ? &s->engine1530_config[*off / 4] : NULL;
}


bool engine1530_config_read(NikonZ9State *s, hwaddr addr,
                                  unsigned size, uint64_t *value)
{
    uint32_t mask; unsigned off; bool core;
    uint32_t *word = engine1530_config_register(s, addr, &mask, &off, &core);
    if (!word) { return false; }
    if (size != 4) { unknown_access(s, addr, 0, size, false); *value = 0; }
    else { *value = *word; }
    return true;
}


bool engine1530_config_write(NikonZ9State *s, hwaddr addr,
                                   uint64_t value, unsigned size)
{
    uint32_t mask; unsigned off; bool core;
    uint32_t *word = engine1530_config_register(s, addr, &mask, &off, &core);
    if (!word) { return false; }
    bool held = s->engine1530_config[0x404 / 4] != 0;
    if (s->video_backend_drain_model && !core && value && (off==0 || off==4) &&
        (s->video_backend_drain_requested[1] || s->video_backend_drain_done[1] || s->video_raw_frame_ready || (s->engine1530_config[0x1c/4]&4))) {
        unknown_access(s,addr,value,size,true);return true;
    }
    if (s->video_peripheral_control_model && s->engine1530_active && !core &&
        value && (off == 0 || off == 4)) {
        unknown_access(s,addr,value,size,true);return true;
    }
    if (size != 4 || (value & ~((uint64_t)mask)) ||
        (!core && value && ((off == 4 && !held) || off == 8))) {
        unknown_access(s, addr, value, size, true); return true;
    }
    if (!core && off == 4 && value) { s->video_backend_locally_disabled[1]=false; }
    if (!core && off == 0x1c) {
        video_backend_drain_ack(s,1,value);
        /* Original ISR reads and W1C clears this word. Empty init owns no
         * pending work; writing7ff must not manufacture completed buffers. */
        *word &= ~(uint32_t)value;
    } else {
        *word = value;
    }
    if (!core && off == 0 && value) { s->engine1530_empty_resets++; }
    s->engine1530_writes++;
    if (s->video_raw_transport_model && !core && (off==0x18 || off==0x1c)) { video_raw_decoder_irq_update(s); }
    fprintf(stderr, "Z9_1530_CONFIG addr=%" HWADDR_PRIx " value=%" PRIx64 "; no DMA/completion\n", addr, value);
    return true;
}


bool engine153_config_register(NikonZ9State *s, hwaddr addr,
                                      unsigned *bank, unsigned *off, uint32_t *mask)
{
    if (!s->engine153_config_model) { return false; }
    if (addr >= 0x15340000 && addr < 0x15340150) {
        *bank = 0; *off = addr - 0x15340000;
    } else if (addr >= 0x15380000 && addr < 0x15380150) {
        *bank = 1; *off = addr - 0x15380000;
    } else { return false; }
    *mask = 0;
    if (*off & 3) { return true; }
    switch (*off) {
    case 0x00: case 0x64: case 0x70: case 0x90: *mask = 1; break;
    case 0x10: case 0x14: case 0x18:
    case 0x78: case 0x7c: case 0x80: case 0x98: case 0x9c: case 0xa0:
        *mask = 3; break;
    case 0x20: case 0x24: case 0x48: *mask = UINT32_MAX; break;
    case 0x40: case 0x4c: *mask = 0xf; break;
    case 0x44: case 0x50: case 0x60: case 0x74: case 0x94: *mask = 0xff; break;
    case 0x6c: *mask = 0x1f; break;
    }
    if (*off >= 0xb0 && *off <= 0x124) {
        /* Three pairs of channels, each four low words and one high nibble.
         * Original Z9 40c2874c/ac/880c and ZR 40e28f18/78/fd8. */
        *mask = ((*off - 0xb0) % 0x14) == 0 ? 0xf : UINT32_MAX;
    }
    if (*off >= 0x128 && *off <= 0x14c) {
        unsigned word = ((*off - 0x128) % 0x14) / 4;
        *mask = word == 1 ? 0xfff : word == 4 ? 2 : UINT32_MAX;
    }
    return true;
}


bool engine153_config_read(NikonZ9State *s, hwaddr addr,
                                  unsigned size, uint64_t *value)
{
    unsigned bank, off; uint32_t mask;
    if (!engine153_config_register(s, addr, &bank, &off, &mask)) { return false; }
    if ((s->engine153_frame_pass_model || s->engine153_inplace_identity_model) && off == 0x2c) {
        if (size != 4) { unknown_access(s, addr, 0, size, false); *value = 0; }
        else { *value = s->engine153_pending[bank]; }
        return true;
    }
    /* +4 reports the admitted control value. */
    if (size != 4 || (!mask && off != 4)) {
        unknown_access(s, addr, 0, size, false); *value = 0; return true;
    }
    *value = s->engine153_config[bank][off / 4];
    return true;
}


bool engine153_config_write(NikonZ9State *s, hwaddr addr,
                                   uint64_t value, unsigned size)
{
    unsigned bank, off; uint32_t mask;
    if (!engine153_config_register(s, addr, &bank, &off, &mask)) { return false; }
    /* Original ZR40e286a0: hold14=3, hold18=3, pulse0=1/0,
     * release14=0, release18=0. Reset cancels this port's outstanding
     * promise/completion; it never processes pixels or executes W1C.
     * Preserve the other port, downstream owners and all image RAM. */
    if (s->primary_reset_queued_start_model && s->engine153_deferred_input_model &&
        (s->engine153_cancel_reset_stage[bank] ||
         ((s->engine153_waiting[bank] || s->engine153_pending[bank]) && off==0x14 && value==3))) {
        static const unsigned offsets[]={0x14,0x18,0,0,0x14,0x18};
        static const unsigned values[]={3,3,1,0,0,0};
        unsigned stage=s->engine153_cancel_reset_stage[bank];
        if (size!=4 || stage>=6 || off!=offsets[stage] || value!=values[stage]) { goto invalid; }
        s->engine153_config[bank][off/4]=value;
        s->engine153_config_writes[bank]++;
        if (stage==2) {
            if (s->engine153_waiting[bank]) {
                s->engine153_waiting[bank]=false;
                s->engine153_wait_failed[bank]=false;
                s->engine153_wait_cancels[bank]++;
            }
            s->engine153_pending[bank]=0;
            s->engine153_config[bank][1]=0;
            s->engine153_reset_pulses[bank]++;
            engine153_irq_update(s,bank);
        }
        s->engine153_cancel_reset_stage[bank]=(stage+1)%6;
        return true;
    }
    if ((s->engine153_frame_pass_model || s->engine153_inplace_identity_model) && (off == 4 || off == 0x2c)) {
        if (size != 4 || value > 1) { goto invalid; }
        if (off == 4) {
            if (value && !engine153_frame_pass(s,bank,false) &&
                !engine153_deferred_queue(s,bank)) {
                const uint32_t *c=s->engine153_config[bank];
                uint64_t source=c[0xb4/4] | ((uint64_t)c[0xb0/4]<<32);
                fprintf(stderr,"Z9_153_ADMISSION_REJECT bank=%u source=%"PRIx64
                    " last=%"PRIx64" frames=%"PRIu64" consumed=%"PRIu64",%"PRIu64
                    " cache=%u,%u,%u,%u future=%u waiting=%u pending=%u control=%u"
                    " submits=%"PRIu64" submitted=",
                    bank,source,s->primary_d980_last_physical,s->primary_d980_frames,
                    s->engine153_consumed_dma_frame[0],s->engine153_consumed_dma_frame[1],
                    s->primary_d980_cache_format,s->primary_d980_cache_width,
                    s->primary_d980_cache_height,s->primary_d980_cache_stride,
                    engine153_future_source(s,source),s->engine153_waiting[bank],
                    s->engine153_pending[bank],c[1],s->primary_d980_submits);
                for (unsigned n=0;n<28;n++) {
                    fprintf(stderr,"%s%x",n ? ",":"",s->primary_d980_submitted[n]);
                }
                fprintf(stderr,"\n");
                goto invalid;
            }
            if (!value && s->engine153_waiting[bank]) {
                s->engine153_waiting[bank]=false;s->engine153_wait_failed[bank]=false;
                s->engine153_wait_cancels[bank]++;
            }
            s->engine153_config[bank][1] = value;
        } else {
            if (value & ~s->engine153_pending[bank]) { goto invalid; }
            s->engine153_pending[bank] &= ~value;
            s->engine153_acks[bank] += !!value;
            /* Original repeated photos alternate banks and start
             * each again without a software control-clear write.
             * Retain ownership until the original W1C retires it. */
            if (value && s->engine153_alternate_bank_model) {
                s->engine153_config[bank][1] = 0;
            }
        }
        engine153_irq_update(s, bank); return true;
    }
    if ((s->engine153_frame_pass_model || s->engine153_inplace_identity_model) &&
        (s->engine153_pending[bank] || s->engine153_waiting[bank]) &&
        off != 0x20) { goto invalid; }
    if (size != 4 || (!mask && (off != 4 || value)) || (value & ~(uint64_t)mask)) {
invalid:
        unknown_access(s, addr, value, size, true); return true;
    }
    /* +14/+18 and the reset pulse are retained without inferring pending,
     * interrupt masks, destructive reset behavior, or processing completion.
     * No start is accepted by this contract. */
    s->engine153_config[bank][off / 4] = value;
    s->engine153_config_writes[bank]++;
    if (off == 0x20) { engine153_irq_update(s, bank); }
    if (off == 0 && value) { s->engine153_reset_pulses[bank]++; }
    fprintf(stderr, "Z9_153_CONFIG bank=%u offset=%x value=%" PRIx64 "\n", bank, off, value);
    return true;
}




void engine15e2_jpeg_irq_update(NikonZ9State *s)
{
    for (unsigned b = 0; b < 2; b++) {
        if (s->jpeg_ports[b].irq) {
            qemu_set_irq(s->jpeg_ports[b].irq,
                !!((s->jpeg_ports[b].pending | s->z63_jdec_pending[b]) &
                   s->engine15e2_config[b][0x484 / 4]));
        }
    }
}



/* The original CPU can add symmetric NV16 black bars around our actual
 * A2/B4 output. Bind the submitted source to this completed producer and
 * validate the visible border bytes; never create a RAM/FIFO alias. */
int engine15e2_owned_source(NikonZ9State *s, unsigned b)
{
    const uint32_t *movie = s->engine15e2_config[b];
    if (s->video_preview_model && s->video_preview_jobs) {
        for (unsigned j=0;j<3;j++) {
            if ((s->engine15e2_preflight_model || s->video_preview_jpeg_consumed[j]!=s->video_preview_jobs) &&
                (s->video_preview_sub[j]==1 || s->video_preview_sub[j]==2) &&
                movie[0x418/4]==s->video_preview_w[j] && movie[0x41c/4]==s->video_preview_h[j] &&
                movie[0x410/4]==s->video_preview_pitch[j] && movie[0x414/4]==s->video_preview_pitch[j] &&
                ((uint64_t)movie[0x430/4]<<4)==s->video_preview_y[j] &&
                ((uint64_t)movie[0x434/4]<<4)==s->video_preview_uv[j]) { return 4+j; }
        }
    }
    if (s->capture_frame_pool_model) { return capture_pool_jpeg_owner(s,b); }
    int owner = capture_nv16_jpeg_owner(s, b);
    if (owner >= 0) { return owner; }
    /* Original517 reads the same retained small RAM after its first commit.
     * This is another actual codec job, not another sensor generation. */
    if (s->engine15e2_preflight_model && s->capture_nv16_model && s->capture_nv16_jobs) {
        const uint32_t *p = s->engine15e2_config[b];
        for (unsigned j = 0; j < 3; j++) {
            if (p[0x418 / 4] == s->capture_nv16_w[j] && p[0x41c / 4] == s->capture_nv16_h[j] &&
                p[0x410 / 4] == s->capture_nv16_stride[j] &&
                ((uint64_t)p[0x430 / 4] << 4) == s->capture_nv16_y[j] &&
                ((uint64_t)p[0x434 / 4] << 4) == s->capture_nv16_uv[j]) { return j; }
        }
    }
    if (!s->engine15e2_preflight_model || !s->capture_thumbnail_model ||
        !s->capture_thumbnail_jobs || s->capture_thumbnail_failed) { return -1; }
    const uint32_t *c = s->engine15e2_config[b];
    unsigned w = c[0x418 / 4], h = c[0x41c / 4], stride = c[0x410 / 4];
    unsigned active_h = s->capture_thumbnail_h;
    if (w != s->capture_thumbnail_w || h < active_h || h - active_h > 32 ||
        ((h - active_h) & 1) || stride != s->capture_thumbnail_stride ||
        c[0x414 / 4] != stride || stride < w || !w || !active_h) { return -1; }
    size_t pad = (h - active_h) / 2, head = pad * stride, plane = (size_t)h * stride;
    uint64_t y = (uint64_t)c[0x430 / 4] << 4, uv = (uint64_t)c[0x434 / 4] << 4;
    if (s->capture_thumbnail_y < head || s->capture_thumbnail_uv < head ||
        y != s->capture_thumbnail_y - head || uv != s->capture_thumbnail_uv - head ||
        !plane || plane > 4 * MiB || !dma_ram_range(s,y,plane) || !dma_ram_range(s,uv,plane)) { return -1; }
    if (pad) {
        uint8_t *row = g_malloc(stride);
        for (unsigned p = 0; p < 2; p++) {
            for (unsigned r = 0; r < h; r++) {
                if (r >= pad && r < pad + active_h) { continue; }
                uint64_t address = (p ? uv : y) + (uint64_t)r * stride;
                if (address_space_read(&address_space_memory,address,MEMTXATTRS_UNSPECIFIED,row,stride) != MEMTX_OK) {
                    g_free(row); return -1;
                }
                for (unsigned x = 0; x < w; x++) {
                    if (row[x] != (p ? 128 : 0)) { g_free(row); return -1; }
                }
            }
        }
        g_free(row);
    }
    return 3;
}


uint64_t engine15e2_source_generation(NikonZ9State *s, int owner)
{ return owner >= 8 ? s->capture_surfaces[owner-8].generation : (owner >= 4 && owner <= 6) ? s->video_preview_jobs : owner == 3 ? s->capture_thumbnail_jobs : s->capture_nv16_jobs; }


unsigned engine15e2_source_chroma_divisor(NikonZ9State *s,int owner)
{ return owner>=4 && owner<=6 ? s->video_preview_sub[owner-4] : 1; }


/* Admission is separate from producer ownership. The small count-only
 * descriptor may arrive before the thumbnail, but it cannot read RAM or
 * complete until an actual matching owned surface has been produced. */
bool engine15e2_small_count_owner(NikonZ9State *s, int owner)
{
    return owner == 1 || owner == 2 || owner == 3 || owner == 5 || owner == 6 ||
        capture_pool_small_owner(s, owner);
}


bool engine15e2_queued_count(NikonZ9State *s, unsigned b)
{
    const uint32_t *c = s->engine15e2_config[b];
    uint64_t plane = (uint64_t)c[0x410 / 4] * c[0x41c / 4];
    return s->engine15e2_deferred_input_model && s->engine15e2_preflight_model &&
        s->engine15e2_limit_disabled_model && s->capture_thumbnail_model &&
        (c[0x404 / 4] & ~0x4000u) == 2 && c[0x458 / 4] == 0 &&
        c[0x418 / 4] && c[0x418 / 4] <= 1024 &&
        c[0x41c / 4] && c[0x41c / 4] <= 1024 && plane && plane <= 4 * MiB;
}


bool engine15e2_jpeg_source_ready(NikonZ9State *s, unsigned b)
{
    const uint32_t *c = s->engine15e2_config[b];
    int owner = engine15e2_owned_source(s, b);
    if (s->engine15e2_preflight_model && (c[0x404 / 4] & 2)) {
        return engine15e2_small_count_owner(s, owner);
    }
    return owner >= 0 || (s->engine151_capture_jobs &&
        s->engine15e2_jpeg_consumed_job != s->engine151_capture_jobs &&
        c[0x418 / 4] == s->engine151_capture_width &&
        c[0x41c / 4] == s->engine151_capture_height &&
        c[0x410 / 4] == s->engine151_capture_stride &&
        ((uint64_t)c[0x430 / 4] << 4) == s->engine151_capture_y &&
        ((uint64_t)c[0x434 / 4] << 4) == s->engine151_capture_uv);
}


/* Original packet+c sets bit1 and clears hardware458 despite a nonzero
 * software allocation. Accept only an actual fresh owned small/mid producer.
 * No allocator/firmware addresses or host-injected completion are used. */
bool engine15e2_limit_disabled_request(NikonZ9State *s, unsigned b)
{
    const uint32_t *c = s->engine15e2_config[b];
    int owner = engine15e2_owned_source(s, b);
    return s->engine15e2_limit_disabled_model &&
        (c[0x404 / 4] & ~0x4000u) == 2 && c[0x458 / 4] == 0 &&
        (engine15e2_small_count_owner(s, owner) || engine15e2_queued_count(s, b));
}


bool engine15e2_jpeg_request(NikonZ9State *s, unsigned b)
{
    const uint32_t *c = s->engine15e2_config[b];
    unsigned w = c[0x418 / 4], h = c[0x41c / 4], stride = c[0x410 / 4];
    uint64_t y = (uint64_t)c[0x430 / 4] << 4;
    uint64_t uv = (uint64_t)c[0x434 / 4] << 4;
    uint64_t out = (uint64_t)c[0x440 / 4] << 4;
    uint64_t plane = (uint64_t)stride * h, capacity = (uint64_t)c[0x458 / 4] * 512;
    bool no_limit = engine15e2_limit_disabled_request(s, b);
    unsigned scale = no_limit ? (c[0x400 / 4] >> 4) & 3 : 0;
    /* With the hardware limit disabled, only the starting target byte is
     * checked here. Validate the COMPLETE ACTUAL stream before any write;
     * a temporary codec ceiling is not a DMA allocation or writable span. */
    bool count_only = no_limit && s->engine15e2_preflight_model;
    int owner = engine15e2_owned_source(s, b);
    if (count_only && owner < 0 && !engine15e2_queued_count(s, b)) { return false; }
    unsigned chroma_div=engine15e2_source_chroma_divisor(s,owner);
    if (!chroma_div || h%chroma_div) { return false; }
    uint64_t uv_plane=plane/chroma_div;
    /* Count passes may repeat with other quantizers. Every pass reads the
     * actual RAM and encodes anew; pending request/core/IRQ gates below
     * still prohibit overlapping jobs or an invented completion. */
    uint64_t target_span = no_limit ? 1 : capacity;
    if ((!s->engine15e2_deferred_input_model && !engine15e2_jpeg_source_ready(s, b)) ||
        s->engine15e2_jpeg_requested || s->engine15e2_jpeg_pending || s->engine15e2_jpeg_core ||
        c[0] != 0x31 || c[0x0c / 4] != 0x14 || c[0x10 / 4] != 0x3c ||
        c[0x14 / 4] || c[0x24 / 4] != 4 || c[0x28 / 4] != 0x70f ||
        (no_limit ? (c[0x400 / 4] != 0 && c[0x400 / 4] != 0x20) : c[0x400 / 4]) || (c[0x404 / 4] != (no_limit ? 2 : 0)) || c[0x408 / 4] != 0x10000 ||
        c[0x450 / 4] || c[0x454 / 4] ||
        !w || !h || (w & 1) || stride < w || stride > 16384 ||
        c[0x414 / 4] != stride || c[0x1c / 4] != (w >> scale) || c[0x18 / 4] != (h >> scale) ||
        !(w >> scale) || !(h >> scale) ||
        !plane || plane > 64 * MiB || (!no_limit && !capacity) || capacity > 128 * MiB ||
        y < UINT64_C(0x800000000) || y > UINT64_C(0x900000000) - plane ||
        uv < UINT64_C(0x800000000) || uv > UINT64_C(0x900000000) - uv_plane ||
        (!count_only && (out < UINT64_C(0x800000000) || out > UINT64_C(0x900000000) - target_span)) ||
        !dma_ram_range(s, y, plane) || !dma_ram_range(s, uv, uv_plane) ||
        (!count_only && (!dma_ram_range(s, out, target_span) ||
        (out < y + plane && y < out + target_span) ||
        (out < uv + uv_plane && uv < out + target_span)))) { return false; }
    for (unsigned word = 0x100 / 4; word < 0x180 / 4; word++) {
        uint32_t q = c[word];
        for (unsigned shift = 0; shift < 32; shift += 8) {
            if (!((q >> shift) & 255)) { return false; }
        }
    }
    return true;
}


bool engine15e2_jpeg_pixels(NikonZ9State *s, unsigned b)
{
    const uint32_t *c = s->engine15e2_config[b];
    unsigned w = c[0x418 / 4], h = c[0x41c / 4], stride = c[0x410 / 4];
    uint64_t y = (uint64_t)c[0x430 / 4] << 4;
    uint64_t uv = (uint64_t)c[0x434 / 4] << 4;
    uint64_t out = (uint64_t)c[0x440 / 4] << 4;
    size_t plane = (size_t)stride * h, capacity = (size_t)c[0x458 / 4] * 512;
    bool no_limit = engine15e2_limit_disabled_request(s, b);
    bool count_only = no_limit && s->engine15e2_preflight_model;
    size_t temporary_ceiling = no_limit ? 128 * MiB : capacity;
    unsigned scale = no_limit ? (c[0x400 / 4] >> 4) & 3 : 0;
    if (!engine15e2_jpeg_source_ready(s, b)) { return false; }
    int capture_owner = engine15e2_owned_source(s, b);
    if (count_only && !engine15e2_small_count_owner(s, capture_owner)) { return false; }
    unsigned chroma_div=engine15e2_source_chroma_divisor(s,capture_owner);
    if (!chroma_div || h%chroma_div) { return false; }
    size_t uv_plane=plane/chroma_div;
    uint8_t quantizers[2][64];
    for (unsigned t = 0; t < 2; t++) {
        for (unsigned at = 0; at < 64; at++) {
            quantizers[t][at] = c[(0x100 + t * 64) / 4 + at / 4] >> (24 - (at & 3) * 8);
        }
    }
    uint8_t *input = g_malloc(plane * 2);
    if (address_space_read(&address_space_memory, y, MEMTXATTRS_UNSPECIFIED, input, plane) != MEMTX_OK ||
        address_space_read(&address_space_memory, uv, MEMTXATTRS_UNSPECIFIED, input + plane, uv_plane) != MEMTX_OK) {
        g_free(input); return false;
    }
    /* Expand only the private codec copy. Never read an invented second
     * half-plane from guest RAM or modify the producer's NV12 storage. */
    if (chroma_div==2) {
        for (unsigned row=h;row-- > 0;) {
            memmove(input+plane+(size_t)row*stride,
                input+plane+(size_t)(row/2)*stride,stride);
        }
    }
    unsigned char *encoded = NULL; size_t bytes = 0;
    bool ok = no_limit ? wonderlantern_nv16_jpeg_scaled(input, plane, input + plane, plane,
        w, h, stride, quantizers, temporary_ceiling, scale, &encoded, &bytes) :
        wonderlantern_nv16_jpeg(input, plane, input + plane, plane,
        w, h, stride, quantizers, temporary_ceiling, &encoded, &bytes);
    g_free(input);
    if (!ok) { return false; }
    /* Atomic admission: do not write partial JPEG or issue an IRQ when the
     * actual stream crosses a sparse hole, MMIO, a RAM edge or source plane. */
    if (!bytes || bytes > temporary_ceiling || (!count_only && (!dma_ram_range(s, out, bytes) ||
        (out < y + plane && y < out + bytes) ||
        (out < uv + uv_plane && uv < out + bytes)))) { free(encoded); return false; }
    if (!count_only && address_space_write(&address_space_memory, out, MEMTXATTRS_UNSPECIFIED, encoded, bytes) != MEMTX_OK) {
        free(encoded); return false;
    }
    free(encoded);
    s->engine15e2_jpeg_jobs++; s->engine15e2_jpeg_bytes += bytes;
    if (no_limit) {
        s->engine15e2_limit_disabled_jobs++;
        s->engine15e2_encoded_width = w >> scale;
        s->engine15e2_encoded_height = h >> scale;
        s->engine15e2_encoded_scale = scale;
    }
    s->engine15e2_jpeg_input_bytes += plane + uv_plane;
    s->engine15e2_jpeg_chroma_divisor=chroma_div;
    s->engine15e2_last_count_only = count_only;
    if (capture_owner >= 8) {
        capture_pool_jpeg_complete(s,capture_owner,count_only);
    } else if (count_only) {
        s->engine15e2_count_consumed[capture_owner] = engine15e2_source_generation(s,capture_owner);
        s->engine15e2_count_jobs++;
    } else if (capture_owner >= 4 && capture_owner <= 6) {
        s->video_preview_jpeg_consumed[capture_owner-4] = s->video_preview_jobs;
    } else if (capture_owner == 3) {
        s->engine15e2_thumbnail_consumed = s->capture_thumbnail_jobs;
    } else if (capture_owner >= 0) {
        s->capture_nv16_jpeg_consumed[capture_owner] = s->capture_nv16_jobs;
    } else { s->engine15e2_jpeg_consumed_job = s->engine151_capture_jobs; }
    s->engine15e2_jpeg_output = out; s->engine15e2_jpeg_last_bytes = bytes;
    s->engine15e2_jpeg_y = y; s->engine15e2_jpeg_uv = uv;
    s->engine15e2_jpeg_capacity = capacity; s->engine15e2_jpeg_width = w;
    s->engine15e2_jpeg_height = h; s->engine15e2_jpeg_stride = stride;
    s->engine15e2_jpeg_requested = false; s->engine15e2_jpeg_result_valid = true;
    s->engine15e2_config[b][4 / 4] = 0;
    /* Original ISR maps raw bit27/core2c bit31 to flag1, bit15 to flag20000,
     * bit14 to flag40000. Its combined60001 subscription is a functional
     * completion convention, asserted only after real encoded RAM output.
     * 470 returns actual input lines under a provisional units convention. */
    s->engine15e2_jpeg_core = 0x80000000;
    s->engine15e2_jpeg_pending = 0x0800c000;
    Ex7JPEGPort *port = &s->jpeg_ports[b];
    port->pending = s->engine15e2_jpeg_pending; port->core = s->engine15e2_jpeg_core;
    port->bytes = bytes; port->capacity = capacity; port->height = h;
    port->result_valid = true; port->jobs++;
    fprintf(stderr, "Z9_15E2_JPEG y=%" PRIx64 " uv=%" PRIx64 " out=%" PRIx64
        " bytes=%zu capacity=%zu geometry=%ux%u stride=%u; baseline JPEG approximation\n",
        y, uv, out, bytes, capacity, w, h, stride);
    return true;
}



bool engine15e2_deferred_armed(NikonZ9State *s, unsigned b)
{
    const uint32_t *c = s->engine15e2_config[b];
    bool count = engine15e2_limit_disabled_request(s, b) && s->engine15e2_preflight_model;
    return s->engine15e2_deferred_input_model && s->engine15e2_jpeg_requested &&
        c[0x404 / 4] == (count ? 0x4002 : 0x4000) &&
        (c[0x400 / 4] == 0x4000 || (count && c[0x400 / 4] == 0x4020));
}


bool engine15e2_jpeg_read(NikonZ9State *s, unsigned b, unsigned off,
                                unsigned size, uint64_t *value)
{
    if (b && !s->engine15e2_alternate_bank_model) { return false; }
    Ex7JPEGPort *port = &s->jpeg_ports[b];
    /* Original encode ISR copies474 into opaque packet84 when packet+c/d
     * is nonzero. Opt-in functional units: real completed stream bytes;
     * physical counter units are unproved. Not a guessed success constant. */
    if (off == 0x474 && s->engine15e2_result474_model) {
        if (size != 4 || !port->result_valid ||
            port->capacity != 0) {
            unknown_access(s, 0x15e20000 + b * 0x1000 + off, 0, size, false);
            *value = 0; return true;
        }
        *value = port->bytes; return true;
    }
    if (!s->engine15e2_jpeg_model ||
        (off != 0x20 && off != 0x2c && off != 0x470 && off != 0x480)) { return false; }
    if (size != 4 || ((off == 0x20 || off == 0x470) && !port->result_valid)) {
        unknown_access(s, 0x15e20000 + b * 0x1000 + off, 0, size, false); *value = 0; return true;
    }
    *value = off == 0x480 ? port->pending :
             off == 0x2c ? port->core :
             off == 0x20 ? port->bytes : port->height;
    return true;
}


bool engine15e2_jpeg_write(NikonZ9State *s, unsigned b, unsigned off,
                                 uint64_t value, unsigned size)
{
    if (!s->engine15e2_jpeg_model || (b && !s->engine15e2_alternate_bank_model)) { return false; }
    Ex7JPEGPort *port = &s->jpeg_ports[b];
    if (off == 0x480 || off == 0x2c) {
        if (size != 4) { goto invalid; }
        if (off == 0x480) {
            if (value & ~port->pending) { goto invalid; }
            if (value) { s->engine15e2_jpeg_acks++; port->acks++; }
            port->pending &= ~value;
            if (b == s->engine15e2_active_bank) { s->engine15e2_jpeg_pending = port->pending; }
        } else {
            /* Original ISR writes ~issued_core to clear its bit31. */
            if (!port->core || value != (~port->core & UINT32_MAX)) { goto invalid; }
            port->core = 0; port->core_acks++; s->engine15e2_jpeg_core_acks++;
            if (b == s->engine15e2_active_bank) { s->engine15e2_jpeg_core = 0; }
        }
        engine15e2_jpeg_irq_update(s); return true;
    }
    if (off == 4 && value == 1) {
        if (size != 4 || !engine15e2_jpeg_request(s, b)) { goto invalid; }
        if (s->engine15e2_deferred_input_model && !engine15e2_jpeg_source_ready(s, b)) {
            s->engine15e2_deferred_waits++;
        }
        s->engine15e2_active_bank = b; port->result_valid = false;
        s->engine15e2_deferred_failed = false;
        s->engine15e2_jpeg_requested = true; s->engine15e2_jpeg_result_valid = false;
        s->engine15e2_config[b][1] = 1; s->engine15e2_jpeg_requests++;
        return true;
    }
    if (off == 4 && (value == 0x80000000 || value == 0x80000001)) {
        if (size != 4 || (b == s->engine15e2_active_bank &&
            (s->engine15e2_jpeg_requested || s->engine15e2_jpeg_pending || s->engine15e2_jpeg_core))) { goto invalid; }
        port->result_valid = false;
        if (b == s->engine15e2_active_bank) { s->engine15e2_jpeg_result_valid = false; }
        s->engine15e2_config[b][1] = 0; s->engine15e2_idle_resets[b]++;
        return true;
    }
    if ((off == 0x400 || off == 0x404) &&
        (value == 0x4000 || (engine15e2_limit_disabled_request(s, b) &&
            ((off == 0x404 && value == 0x4002) || (off == 0x400 && value == 0x4020))))) {
        bool no_limit = engine15e2_limit_disabled_request(s, b);
        uint32_t scale_bits = s->engine15e2_config[b][0x400 / 4] & 0x30;
        uint32_t initial = no_limit ? (off == 0x404 ? 2 : scale_bits) : 0;
        if (size != 4 || b != s->engine15e2_active_bank || !s->engine15e2_jpeg_requested ||
            value != (initial | 0x4000) || s->engine15e2_config[b][off / 4] != initial ||
            (off == 0x404 && s->engine15e2_config[b][0x400 / 4] != (0x4000 | (no_limit ? scale_bits : 0)))) { goto invalid; }
        if (off == 0x404 &&
            !(s->engine15e2_deferred_input_model && !engine15e2_jpeg_source_ready(s, b)) &&
            !engine15e2_jpeg_pixels(s, b)) { goto invalid; }
        s->engine15e2_config[b][off / 4] = value;
        engine15e2_jpeg_irq_update(s); return true;
    }
    return false;
invalid:
    unknown_access(s, 0x15e20000 + b * 0x1000 + off, value, size, true); return true;
}


bool engine15e2_config_register(NikonZ9State *s, hwaddr addr,
                                     unsigned *bank, unsigned *off,
                                     uint32_t *mask, bool *readable)
{
    if (!s->engine15e2_config_model || addr < 0x15e20000 || addr >= 0x15e21500 ||
        (addr >= 0x15e20500 && addr < 0x15e21000)) { return false; }
    *bank = addr >= 0x15e21000;
    *off = addr - (*bank ? 0x15e21000 : 0x15e20000);
    *mask = 0; *readable = false;
    if (*off & 3) { return true; }
    switch (*off) {
    case 0: *mask = 0xff; *readable = true; break;
    case 4: *mask = 0x80000000; *readable = true; break;
    case 0x0c: case 0x10: *mask = 0x3f; break;
    case 0x14: case 0x18: case 0x1c: case 0x410: case 0x414:
    case 0x418: case 0x41c: case 0x450: *mask = 0xffff; break;
    case 0x24: *mask = 0xff; break;
    case 0x28: case 0x430: case 0x434: case 0x440: case 0x454:
    case 0x458: case 0x484: *mask = UINT32_MAX; break;
    case 0x400: *mask = 0x3f; *readable = true; break;
    case 0x404: *mask = 0x0f; *readable = true; break;
    case 0x408: *mask = 0x100ff; break;
    case 0x490: case 0x494: *mask = 0x3000f7; break;
    case 0x4e0: *mask = 3; *readable = true; break;
    case 0x4e4: *mask = 0xff; *readable = true; break;
    }
    if (*off >= 0x100 && *off < 0x200) { *mask = UINT32_MAX; }
    return true;
}


bool engine15e2_zero_field(unsigned off)
{
    /* Original program0 explicitly initializes these words to zero.
     * Their possible result roles are unknown: reads remain strict. */
    return off == 0x420 || off == 0x424 || off == 0x428 || off == 0x4b0 ||
           (off >= 0x4c0 && off <= 0x4d4 && !(off & 3));
}


void z63_jdec_irq_update(NikonZ9State *s, unsigned b)
{
    Ex7JPEGPort *port = &s->jpeg_ports[b];
    uint32_t pending = s->z63_jdec_pending[b] | port->pending;

    if (port->irq) {
        qemu_set_irq(port->irq, !!(pending & s->engine15e2_config[b][0x484 / 4]));
    }
}


/* The input, read as it is: the blocks +0x458 counts and one more, for the
 * tail a whole-block count leaves out. The playback job leaves +0x458 at 0
 * (sub_40C0D4B8 writes 0 for a zero length: the core reads to the EOI);
 * then up to 32 MiB of RAM from the start. Either way libjpeg stops at the
 * EOI and the rest is unread. */
uint8_t *z63_jdec_input(NikonZ9State *s, unsigned b, size_t *len)
{
    const uint32_t *c = s->engine15e2_config[b];
    uint64_t in = (uint64_t)c[0x440 / 4] << 4;
    size_t n = c[0x458 / 4] ? ((size_t)c[0x458 / 4] + 1) * 512 : 32 * MiB;
    size_t least = c[0x458 / 4] ? (size_t)c[0x458 / 4] * 512 : 64 * KiB;
    uint8_t *buf;

    if (n > 128 * MiB) {
        return NULL;
    }
    while (!dma_ram_range(s, in, n)) {
        n = c[0x458 / 4] ? n - 512 : n / 2;
        if (n < least) {
            return NULL;
        }
    }
    buf = g_malloc(n);
    if (address_space_read(&address_space_memory, in, MEMTXATTRS_UNSPECIFIED,
                           buf, n) != MEMTX_OK) {
        g_free(buf);
        return NULL;
    }
    *len = n;
    return buf;
}


void z63_jdec_header(NikonZ9State *s, unsigned b)
{
    uint32_t *c = s->engine15e2_config[b];
    unsigned hs = (c[0x400 / 4] >> 2) & 3, vs = (c[0x404 / 4] >> 2) & 3;
    unsigned w, h, format;
    size_t len;
    uint8_t *in;
    bool ok;

    s->z63_jdec_start[b] = false;
    in = z63_jdec_input(s, b, &len);
    if (!in) {
        fprintf(stderr, "Z63_JPEG_DECODE core=%u input %" PRIx64 ", %u blocks\n",
                b, (uint64_t)c[0x440 / 4] << 4, c[0x458 / 4]);
        z63_jdec_fail(s, b, "input outside RAM");
        return;
    }
    ok = z63_jpegdec_info(in, len, &w, &h, &format);
    g_free(in);
    if (!ok) {
        z63_jdec_fail(s, b, "not a baseline 4:2:2/4:2:0 JPEG");
        return;
    }
    c[0] = (c[0] & ~7u) | format;
    c[0x1c / 4] = (w + (1u << hs) - 1) >> hs;
    c[0x18 / 4] = (h + (1u << vs) - 1) >> vs;
    c[0x3c / 4] = 0;
    s->z63_jdec_core[b] = 0;
    s->z63_jdec_hold[b] = 1;
    s->z63_jdec_phase[b] = 1;
    s->z63_jdec_pending[b] |= 0x0a001000;
    fprintf(stderr, "Z63_JPEG_DECODE core=%u header %ux%u format %u scale 1/%u x 1/%u"
            " -> %ux%u\n", b, w, h, format, 1u << hs, 1u << vs,
            c[0x1c / 4], c[0x18 / 4]);
    z63_jdec_irq_update(s, b);
}


void z63_jdec_run(NikonZ9State *s, unsigned b)
{
    uint32_t *c = s->engine15e2_config[b];
    unsigned hs = (c[0x400 / 4] >> 2) & 3, vs = (c[0x404 / 4] >> 2) & 3;
    unsigned yp = c[0x410 / 4], cp = c[0x414 / 4];
    unsigned ow = c[0x418 / 4], oh = c[0x41c / 4];
    unsigned x0 = c[0x420 / 4] ? c[0x424 / 4] : 0;
    unsigned y0 = c[0x420 / 4] ? c[0x428 / 4] : 0;
    unsigned format = c[0] & 7, dw, dh, crows;
    uint64_t ya = (uint64_t)c[0x430 / 4] << 4, ca = (uint64_t)c[0x434 / 4] << 4;
    uint8_t *in, *img, *yrow, *crow;
    size_t len;

    s->z63_jdec_go[b] = false;
    s->z63_jdec_hold[b] = 0;
    crows = format == 2 ? (oh + 1) / 2 : oh;
    if (!ow || !oh || ow > 16384 || oh > 16384 || yp < ow || cp < ((ow + 1) & ~1u) ||
        yp > 32768 || cp > 32768 || (format != 1 && format != 2) ||
        !dma_ram_range(s, ya, (uint64_t)yp * (oh - 1) + ow) ||
        !dma_ram_range(s, ca, (uint64_t)cp * (crows - 1) + ((ow + 1) & ~1u))) {
        z63_jdec_fail(s, b, "output geometry outside RAM");
        return;
    }
    in = z63_jdec_input(s, b, &len);
    if (!in) {
        z63_jdec_fail(s, b, "input outside RAM");
        return;
    }
    img = z63_jpegdec_ycc(in, len, hs, vs, &dw, &dh);
    g_free(in);
    if (!img) {
        z63_jdec_fail(s, b, "libjpeg refused the stream");
        return;
    }
    yrow = g_malloc(ow);
    crow = g_malloc((ow + 1) & ~1u);
    for (unsigned r = 0; r < oh; r++) {
        const uint8_t *src = img + (size_t)MIN(y0 + r, dh - 1) * dw * 3;

        for (unsigned x = 0; x < ow; x++) {
            yrow[x] = src[(size_t)MIN(x0 + x, dw - 1) * 3];
        }
        address_space_write(&address_space_memory, ya + (uint64_t)r * yp,
                            MEMTXATTRS_UNSPECIFIED, yrow, ow);
        if (format == 2 && (r & 1)) {
            continue;
        }
        for (unsigned x = 0; x < ow; x += 2) {
            const uint8_t *p = src + (size_t)MIN(x0 + x, dw - 1) * 3;

            crow[x] = p[1];
            crow[x + 1] = p[2];
        }
        address_space_write(&address_space_memory,
                            ca + (uint64_t)(format == 2 ? r / 2 : r) * cp,
                            MEMTXATTRS_UNSPECIFIED, crow, (ow + 1) & ~1u);
    }
    g_free(yrow);
    g_free(crow);
    g_free(img);
    c[0x470 / 4] = oh;
    s->z63_jdec_frame = true;
    s->z63_jdec_y = ya;
    s->z63_jdec_uv = ca;
    s->z63_jdec_w = ow;
    s->z63_jdec_h = oh;
    s->z63_jdec_yp = yp;
    s->z63_jdec_cp = cp;
    s->z63_jdec_format = format;
    s->z63_jdec_core[b] = 0x80000000;
    s->z63_jdec_pending[b] |= 0x0800c000;
    s->z63_jdec_phase[b] = 2;
    s->z63_jdec_jobs++;
    fprintf(stderr, "Z63_JPEG_DECODE core=%u image %ux%u at (%u,%u) of %ux%u -> y=%"
            PRIx64 "/%u c=%" PRIx64 "/%u format %u\n", b, ow, oh, x0, y0, dw, dh,
            ya, yp, ca, cp, format);
    z63_jdec_irq_update(s, b);
}


bool z63_jdec_read(NikonZ9State *s, unsigned b, unsigned off,
                          unsigned size, uint64_t *value)
{
    if (!s->z63_jdec_on || b > 1 || !s->z63_jdec_active[b]) {
        return false;
    }
    if (size != 4 || (off & 3)) {
        unknown_access(s, (b ? 0x15e21000 : 0x15e20000) + off, 0, size, false);
        *value = 0;
        return true;
    }
    switch (off) {
    case 0x02c: *value = s->z63_jdec_core[b]; break;
    case 0x030: case 0x034: case 0x488: *value = 0; break;
    case 0x038: *value = s->z63_jdec_hold[b]; break;
    case 0x480: *value = s->z63_jdec_pending[b]; break;
    default: *value = s->engine15e2_config[b][off / 4]; break;
    }
    return true;
}


bool z63_jdec_write(NikonZ9State *s, unsigned b, unsigned off,
                           uint64_t value, unsigned size)
{
    uint32_t *c = s->engine15e2_config[b];

    if (!s->z63_jdec_on || b > 1) {
        return false;
    }
    if (off == 0) {
        if (size != 4 || !(value & 8) || (value & ~0xffull)) {
            s->z63_jdec_active[b] = false;      /* back to the encoder */
            return false;
        }
        if (!s->z63_jdec_active[b]) {
            s->z63_jdec_active[b] = true;
            s->z63_jdec_phase[b] = 0;
            s->z63_jdec_start[b] = s->z63_jdec_go[b] = false;
            s->z63_jdec_pending[b] = s->z63_jdec_core[b] = s->z63_jdec_hold[b] = 0;
        }
        c[0] = value;
        return true;
    }
    if (!s->z63_jdec_active[b]) {
        return false;
    }
    if (size != 4 || (off & 3) || off >= 0x500) {
        unknown_access(s, (b ? 0x15e21000 : 0x15e20000) + off, value, size, true);
        return true;
    }
    switch (off) {
    case 0x004:
        if (value & 0x80000000) {               /* reset */
            s->z63_jdec_phase[b] = 0;
            s->z63_jdec_start[b] = s->z63_jdec_go[b] = false;
            s->z63_jdec_hold[b] = s->z63_jdec_core[b] = 0;
            c[1] = 0;
            break;
        }
        if (value & 1) {
            s->z63_jdec_start[b] = true;
        }
        if ((value & 2) && s->z63_jdec_phase[b] == 1) {
            s->z63_jdec_go[b] = true;
        }
        c[1] = value & ~3u;
        break;
    case 0x02c:
        s->z63_jdec_core[b] &= value;           /* the handler writes ~bits */
        break;
    case 0x480:
        s->z63_jdec_pending[b] &= ~value;
        break;
    default:
        c[off / 4] = value;
        break;
    }
    if (s->z63_jdec_start[b] && s->z63_jdec_phase[b] != 1 &&
        (c[0x404 / 4] & 0xc000) == 0x4000) {
        z63_jdec_header(s, b);
    }
    if (s->z63_jdec_go[b] && s->z63_jdec_phase[b] == 1 &&
        (c[0x400 / 4] & 0xc000) == 0x4000) {
        z63_jdec_run(s, b);
    }
    z63_jdec_irq_update(s, b);
    return true;
}
