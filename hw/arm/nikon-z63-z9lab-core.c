// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


/* 40c92f90 copies the three DSP images into the first six physical ranges.
 * 40c2dad8 copies 16 KiB code/data into two additional 0x1b... ranges.
 * Sizes cover exactly the observed load spans, not measured TCM capacity. */
const nikon_z63_z9lab_anon_dsp_load_ram_t dsp_load_ram[] = {
    { 0x1c000000, 0x40000 }, { 0x1c200000, 0x10000 },
    { 0x1d000000, 0x40000 }, { 0x1d200000, 0x10000 },
    { 0x1f000000, 0x40000 }, { 0x1f200000, 0x08000 },
    { 0x1b000000, 0x04000 }, { 0x1b200000, 0x04000 },
};

const ImageBankRange image_bank_ranges[] = {
    { UINT64_C(0x840000000), UINT64_C(0x8adf8da00) },
    { UINT64_C(0x8adf8dc00), UINT64_C(0x8fff47400) },
};


/* Native ZR614/615 submits 0x8ad298400 + 42920960 bytes. This
 * full RAW allocation crosses the 512-byte hole in the Z9 C5.32 pool union.
 * ZR uses the union with that observed span; Z9 keeps its original topology.
 * This is bounded software backing, not a physical DRAM capacity claim. */
const ImageBankRange zr_image_bank_ranges[] = {
    { UINT64_C(0x840000000), UINT64_C(0x8fff47400) },
};


const ImageBankRange *image_bank_layout(Object *obj, unsigned *count)
{
    if (object_dynamic_cast(obj, MACHINE_TYPE_NAME("nikon-zr-lab"))) {
        *count = ARRAY_SIZE(zr_image_bank_ranges);
        return zr_image_bank_ranges;
    }
    *count = ARRAY_SIZE(image_bank_ranges);
    return image_bank_ranges;
}


/* Configuration retention only, derived from immutable 40c21674..40c22fdc.
 * Zero initial shadow values are a model assumption. Readback/status at
 * 1200..1210, starts, DMA and completion are not modeled here. Masks bound
 * CPU-produced bits, not a recovered physical register specification.
 * Independent formulas and original RAM execution: engine150d_reference.py. */
uint32_t *config150d_word(NikonZ9State *s, hwaddr addr, unsigned size,
                                 uint32_t *mask, unsigned *bank)
{
    static const uint32_t core[] = {
        0xff0000, 0x3fff3fff, 0x1fff1fff, 0x70700ff, 0xff, 0x7fff, 0x7fff, 0x7fff,
        0xfff0fff, 0xfff0fff, 0xfff0fff, 0xfff, 0xfff0fff, 0xfff0fff, 0xfff0fff, 0xfff0fff,
        0xfff0fff, 0xfff0fff, 0xfff0fff, 0xfff0fff, 0xfff0fff, 0xfff0fff, 0xfff0fff, 0xfff0fff,
        0xfff0fff, 0xfff0fff, 0x3fff01, 0x3fff, 0x3fff, 0xfff, 0x1fff, 0x3ff01ff,
        0x3ff01ff, 0x7f3f, 0x70700ff, 0xff, 0x0, 0x3ff03ff, 0x3ff, 0x7fff,
        0x7fff, 0x7fff, 0x3ff03ff, 0x3ff03ff, 0x3ff03ff, 0x3ff03ff, 0x3ff, 0x3ff03ff,
        0x3ff03ff, 0x3ff03ff, 0x3ff03ff, 0x3ff, 0x7ff, 0xf0fff, 0xfff, 0x1fff,
        0xffdff, 0xffff, 0x7ff, 0xf0fff, 0xfff, 0x1fff, 0xffdff, 0xffff,
        0x7ff, 0xf0fff, 0xfff, 0x1fff, 0xffdff, 0xffff, 0x7ff, 0xf0fff,
        0xfff, 0x1fff, 0xffdff, 0xffff, 0x777ff, 0x1fff0fff, 0x1ff01ff, 0x3fff1fff,
        0x1ff01ff, 0x7ff, 0x1fff0fff, 0x1ff01ff, 0x1fff1fff, 0x1ff03ff, 0x7ff, 0x1fff0fff,
        0x1ff01ff, 0x1fff1fff, 0x1ff03ff, 0x777ff, 0x1fff0fff, 0x1ff01ff, 0x3fff1fff, 0x1ff01ff,
        0x1ff01ff, 0x777ff, 0x1fff0fff, 0x1ff01ff, 0x3fff1fff, 0x7ff07ff, 0xff, 0x1fff1fff,
        0x1fff1fff, 0xf0fff, 0xf0fff,
    };
    if (!s->bootstrap_fixtures || !s->config150d_model || size != 4 ||
        (addr & 3) || addr < 0x150d0000 || addr >= 0x150d4000) {
        return NULL;
    }
    unsigned off = (addr - 0x150d0000) & 0x1fff;
    *bank = (addr - 0x150d0000) / 0x2000;
    if (off < sizeof(core)) {
        *mask = core[off / 4];
    } else if (off == 0x1218) {
        *mask = 3;
    } else if (off >= 0x1300 && off <= 0x1500) {
        *mask = 0xfff;
    } else if (off >= 0x200 && off < 0x1200) {
        unsigned lane = (off >> 8) - 2, field = off & 0xff;
        switch (field) {
        case 0x10: *mask = 0x1ff; break;
        case 0x14: *mask = 1; break;
        case 0x20:
            if (lane == 6 || lane == 7 || lane == 11 || lane == 12 || lane >= 14) {
                return NULL;
            }
            *mask = 0x7f; break;
        case 0x3c: *mask = lane >= 13 ? 0x31 : 1; break;
        case 0x40: case 0x44: case 0x48: case 0x4c: *mask = 0xff; break;
        case 0x50: case 0x70: case 0xa8: *mask = UINT32_MAX; break;
        case 0x54: case 0x74: *mask = 15; break;
        case 0x58: case 0x60: case 0x68: case 0x78: case 0x80: case 0x88:
            if (lane < 13) { return NULL; }
            *mask = UINT32_MAX; break;
        default: return NULL;
        }
    } else {
        return NULL;
    }
    return &s->config150d_words[*bank][off / 4];
}


/* Original 4118a86c: request, four bit0 polls, parameter, apply, release.
 * This is an explicit functional handshake hypothesis, not a DDR or clock
 * specification. Each status bit comes from external diagnostic input; no
 * read-count or guessed timer clears it. No DMA, IRQ or pixel work here.
 * Parameter meanings are unknown; only the two reviewed caller values are
 * accepted. State phases enforce the observed command sequence, not claimed
 * hardware fault semantics. Command reads/other bits remain unsupported. */
const hwaddr control1380_status[4] = {
    0x11807d20, 0x12007d20, 0x12807d20, 0x13007d20,
};


/* Original Z9 4118a924..a960 / table43de9400. Two pairs of
 * arbitration choices; retention only, no remapping, link or DMA effect. */
uint32_t *pcie_qos_word(NikonZ9State *s, hwaddr addr, unsigned size)
{
    static const hwaddr addresses[] = {0x1407b080, 0x14083080, 0x1408b080, 0x14093080};
    if (!s->bootstrap_fixtures || !s->pcie_link_diagnostic_mask || size != 4) {
        return NULL;
    }
    for (unsigned i = 0; i < ARRAY_SIZE(addresses); i++) {
        if (addr == addresses[i]) {
            return &s->pcie_qos_config[i];
        }
    }
    return NULL;
}


/* Partial native PCIe syscon configuration only. Reset zero is a lab
 * assumption; no status, IRQ, transaction completion or PHY readiness. */
uint32_t *pcie_syscon_word(NikonZ9State *s, hwaddr addr, unsigned size,
                                 uint32_t *mask)
{
    static const uint32_t masks[] = {1, 0x3131, 0xf0f};
    if (!s->bootstrap_fixtures || !s->pcie_link_diagnostic_mask || size != 4) {
        return NULL;
    }
    for (unsigned bank = 0; bank < 2; bank++) {
        hwaddr base = 0x17a00700 + bank * 0x100;
        if (addr >= base && addr <= base + 8 && !(addr & 3)) {
            unsigned word = (addr - base) / 4;
            *mask = masks[word];
            return &s->pcie_syscon[bank][word];
        }
    }
    return NULL;
}


uint32_t *pcie_wrapper_word(NikonZ9State *s, hwaddr addr, unsigned size,
                                  uint32_t *mask)
{
    static const unsigned offsets[] = {0xe4c, 0x58, 0x258, 0x54, 0x254};
    static const uint32_t masks[] = {0x707, 1, 1, 0x700, 0x700};
    if (!s->bootstrap_fixtures || !s->pcie_link_diagnostic_mask || size != 4) {
        return NULL;
    }
    for (unsigned bank = 0; bank < 2; bank++) {
        hwaddr base = 0x17b00000 + bank * 0x80000;
        for (unsigned i = 0; i < ARRAY_SIZE(offsets); i++) {
            if (addr == base + offsets[i]) {
                *mask = masks[i];
                return &s->pcie_wrapper[bank][i];
            }
        }
    }
    return NULL;
}


/* 17 memory-window tables at original VA 43de6f84. +0/+8/+0x10 are
 * local start, negative size, physical offset. 4118aaa8 queries them;
 * 4118a964 writes them. No DMA/ISP traffic is implemented by this table.
 * Bootloader initial values are NOT in the supplied main image.
 */
const uint32_t window_bases[17][3] = {
    {0x14154040, 0x14154260, 16}, {0x14018060, 0x140181e0, 12},
    {0, 0x140ac040, 12}, {0, 0x141680c0, 32}, {0, 0x141644c0, 32},
    {0, 0x14048060, 12}, {0, 0x14044060, 12},
    {0x14060060, 0x14060140, 6}, {0x14058060, 0x14058180, 8},
    {0x1404c060, 0x1404c180, 8}, {0x141600c0, 0x14160500, 32},
    {0, 0x1406c040, 6}, {0, 0x1409c040, 16}, {0, 0x140a0040, 16},
    {0, 0x14098040, 8}, {0, 0x140d0040, 12}, {0x140100e0, 0, 1},
};


uint64_t *bus_window(NikonZ9State *s, hwaddr addr, unsigned size)
{
    if (size != 8 || (addr & 7)) {
        return NULL;
    }
    for (unsigned i = 0; i < 17; i++) {
        for (unsigned bank = 0; bank < 2; bank++) {
            uint32_t base = window_bases[i][bank];
            if (base && addr >= base &&
                addr < base + window_bases[i][2] * 0x20) {
                unsigned word = ((addr - base) & 0x1f) / 8;
                if (word < 3 && (word == 2 || s->bus_window_fixture)) {
                    return &s->bus_windows[i][bank][(addr - base) / 0x20][word];
                }
            }
        }
    }
    return NULL;
}


uint64_t *bus_control(NikonZ9State *s, hwaddr addr, unsigned size)
{
    /* Table +8/+12 queried by 4118ac00, bit 4 changed by 4118ab88.
     * Paired groups have a second word at +0x20. Initial enabled is a fixture.
     */
    static const uint32_t bases[17][2] = {
        {0x141544a0, 0}, {0x140183a0, 0x14018040}, {0x140ac200, 0},
        {0x14168500, 0x14168080}, {0x14164900, 0x14164080},
        {0x14048200, 0x14048040}, {0x14044200, 0x14044040},
        {0x14060220, 0x14060040}, {0x140582a0, 0x14058040},
        {0x1404c2a0, 0x1404c040}, {0x14160940, 0x14160080},
        {0, 0}, {0, 0}, {0, 0}, {0, 0}, {0x140d0200, 0},
        {0x14010140, 0x140100c0},
    };
    if (!s->bootstrap_fixtures || !s->bus_window_fixture || size != 8) {
        return NULL;
    }
    for (unsigned group = 0; group < 17; group++) {
        unsigned count = ((0x418 >> group) & 1) + 1;
        for (unsigned bank = 0; bank < 2; bank++) {
            for (unsigned half = 0; half < count; half++) {
                if (bases[group][bank] && addr == bases[group][bank] + half * 0x20) {
                    return &s->bus_controls[group][bank][half];
                }
            }
        }
    }
    return NULL;
}


const MemoryRegionOps nor_window_ops = {
    .write = nor_window_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 8 },
    .impl = { .min_access_size = 1, .max_access_size = 8 },
};


const double graphics_identity[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};


uint32_t *zr_control1782_word(NikonZ9State *s, hwaddr addr,
                                    unsigned size, uint32_t *mask)
{
    /* Original ZR 40290e10..40290e58: bounded enable/configuration only.
     * No media, commands, DMA, readiness or IRQ is supplied by retention.
     * The identity of this controller remains unconfirmed.
     */
    if (!s->bootstrap_fixtures || size != 4 ||
        !object_dynamic_cast(OBJECT(s), MACHINE_TYPE_NAME("nikon-zr-lab"))) {
        return NULL;
    }
    switch (addr) {
    case 0x17820200: *mask = 1; return &s->zr_control1782_config[0];
    case 0x17820210: *mask = 0x30303; return &s->zr_control1782_config[1];
    case 0x17820230: *mask = 0xf; return &s->zr_control1782_config[2];
    /* 40290eb0..40290ed4 through 402be108/13c and table a02808508,
     * selector3: preserve outside FEECFCFF, supply 01110200. */
    case 0x17a0000c: *mask = 0x01130301; return &s->zr_control1782_config[3];
    /* ZR 40291728..40291738 selector2 sets 1 before the separate
     * controller/GPIO setup. A retained external gate only; no transfer. */
    case 0x17a00008: *mask = 1; return &s->zr_control1782_config[4];
    default: return NULL;
    }
}


uint32_t *engine_setup_word(NikonZ9State *s, hwaddr addr, unsigned size)
{
    /* Two original descriptors at a02808438/8470 supply bases 15480000 /
     * 15484000. 402aa9c4 and 402aa228 set/clear +1000; 402abc68 requires
     * bit0 set to configure. 402ae4f8/504 store/read +15cc bit0 selecting
     * a configuration bank. Retention only: no DMA, frame or IRQ event. */
    if (!s->bootstrap_fixtures || size != 4) {
        return NULL;
    }
    switch (addr) {
    /* 402aa9c4 / 402aa228: selected subunits enter/leave setup before
     * field programming. These are retained holds, not completed jobs. */
    case 0x15480000: return &s->engine_setup_hold[0][0];
    case 0x15482000: return &s->engine_setup_hold[0][1];
    case 0x15483000: return &s->engine_setup_hold[0][2];
    case 0x15484000: return &s->engine_setup_hold[1][0];
    case 0x15486000: return &s->engine_setup_hold[1][1];
    case 0x15487000: return &s->engine_setup_hold[1][2];
    case 0x1548e100: return &s->engine_shared_hold[0];
    case 0x1548f000: return &s->engine_shared_hold[1];
    case 0x15491000: return &s->engine_shared_hold[2];
    case 0x15492000: return &s->engine_shared_hold[3];
    /* 402af2b4/2dc and 402af6ac/6d4 retain bit0; no frame producer. */
    case 0x15491104: return &s->engine_output_enable[0];
    case 0x15492104: return &s->engine_output_enable[1];
    case 0x15481000: return &s->engine_hold[0];
    case 0x15485000: return &s->engine_hold[1];
    case 0x154815cc: return &s->engine_bank[0];
    case 0x154855cc: return &s->engine_bank[1];
    /* 402aaad0/402aab3c write/read these bit0 controls. Arming alone
     * does not supply image input, execute pixels or signal completion. */
    case 0x15481220: return &s->engine_arm[0][0];
    case 0x154812a0: return &s->engine_arm[0][1];
    case 0x15485220: return &s->engine_arm[1][0];
    case 0x154852a0: return &s->engine_arm[1][1];
    /* Remaining exact selectors in 402aaad0/402aab3c, plus
     * 402aabb8/402aabe8 per-channel bit0 configuration. */
    case 0x15480110: return &s->engine_arm[0][2];
    case 0x15482110: return &s->engine_arm[0][3];
    case 0x15483110: return &s->engine_arm[0][4];
    case 0x15484110: return &s->engine_arm[1][2];
    case 0x15486110: return &s->engine_arm[1][3];
    case 0x15487110: return &s->engine_arm[1][4];
    case 0x15481224: return &s->engine_arm[0][5];
    case 0x154812a4: return &s->engine_arm[0][6];
    case 0x15485224: return &s->engine_arm[1][5];
    case 0x154852a4: return &s->engine_arm[1][6];
    default: return NULL;
    }
}


uint32_t *engine_output_select_word(NikonZ9State *s, hwaddr addr,
                                          unsigned size)
{
    /* Native setter/getter pairs 402af220/270 and 402af618/668.
     * Packed 2/4/4/1-bit configuration, no inferred output timing. */
    if (!s->bootstrap_fixtures || size != 4) {
        return NULL;
    }
    switch (addr) {
    case 0x15491100: return &s->engine_output_select[0];
    case 0x15492100: return &s->engine_output_select[1];
    default: return NULL;
    }
}


uint32_t *usb_phy6_word(NikonZ9State *s, hwaddr addr, unsigned size,
                               uint32_t *allowed)
{
    /* Original 40c71b34 writes these five words. Retain only this static
     * setup; no calibration completion, PHY readiness or USB events. */
    if (!s->bootstrap_fixtures || size != 4) {
        return NULL;
    }
    switch (addr) {
    case 0x17a60010: *allowed = 0x3c000; break;
    case 0x17a60018: *allowed = 0x42b; break;
    case 0x17a60020: *allowed = 0xfe188; break;
    case 0x17a60028: *allowed = 0x86800; break;
    case 0x17a60038: *allowed = 0x4c6001a; break;
    default: return NULL;
    }
    return &s->usb_phy6_config[(addr - 0x17a60000) / 4];
}


uint32_t *task_1500_word(NikonZ9State *s, hwaddr addr, unsigned size,
                               uint32_t *mask)
{
    if (!s->bootstrap_fixtures || size != 4 || (addr & 3)) {
        return NULL;
    }
    if (addr >= 0x15000020 && addr <= 0x150000fc) {
        *mask = 0x7f; /* five-bit channel and two mode bits; ID1 used by boot */
        return &s->task_1500_selector[(addr - 0x15000020) / 4];
    }
    if (addr < 0x15000100 || addr >= 0x15002100) {
        return NULL;
    }
    unsigned ch = (addr - 0x15000100) / 0x100;
    unsigned off = addr & 0xff;
    if (off == 4 &&
        object_dynamic_cast(OBJECT(s), MACHINE_TYPE_NAME("nikon-zr-lab"))) {
        /* ZR 40e24b1c configures this byte alongside the shared descriptor.
         * Retain it without starting tasks, pixels, DMA or completion. */
        *mask = 0xff;
    } else if (off == 0) {
        *mask = 6;
    } else if (off == 8 || off == 0xc || off == 0x10) {
        *mask = UINT32_MAX;
    } else if (off == 0x14) {
        *mask = 15;
    } else if (off == 0x18) {
        *mask = 0;
    } else if (off == 0x1c || off == 0x20) {
        *mask = 0xff;
    } else if (off == 0x28 || off == 0x2c) {
        *mask = 0xffff3fff;
    } else if (off == 0x24 || (off >= 0x30 && off <= 0x4c)) {
        *mask = 0xffff;
    } else {
        return NULL;
    }
    return &s->task_1500_desc[ch][off / 4];
}


/* Separate on-chip controller setup, original 40c2dad8 and 40c2dc10.
 * ISA/execution, live status and mailbox responses are not supplied. */
uint32_t *core1b_word(NikonZ9State *s, hwaddr addr, unsigned size,
                            uint32_t *mask)
{
    if (!s->bootstrap_fixtures || size != 4 || (addr & 3) ||
        addr < 0x1b800000 || addr > 0x1b800040) {
        return NULL;
    }
    unsigned off = addr - 0x1b800000;
    if (off == 0) {
        *mask = 0x100;
    } else if (off == 4 || off == 8 || off == 0x20 || off == 0x24 || off == 0x28) {
        *mask = 1;
    } else if (off == 0x2c) {
        *mask = 0x10; /* native 40c2dd0c; no event producer */
    } else if (off == 0x40) {
        *mask = UINT32_MAX;
    } else {
        return NULL;
    }
    return &s->core1b_config[off / 4];
}


/* External acceleration bytes are latched only when a sample read starts.
 * Changing pose cannot overwrite an in-flight FIFO or synthesize an IRQ.
 * Axis names and physical sensor identity remain unverified.
 */
const uint8_t *zr_orientation_sample(NikonZ9State *s)
{
    static const uint8_t initial[] = { 0, 0x40, 0, 0, 0, 0 };
    return s->zr_orientation_input_set ? s->zr_orientation_input : initial;
}


uint32_t *event_config_1508(NikonZ9State *s, hwaddr addr, unsigned size)
{
    /* Original 41605f38 table; 40c2c7b0 writes parameter words, 40c2c8a4
     * packs mode. Do not absorb commit/start at the following word.
     */
    static const uint16_t offsets[15] = {
        0x3000, 0x3044, 0x3088, 0x30dc, 0x3120, 0x3164, 0x31a8,
        0x31ec, 0x3230, 0x3274, 0x32b8, 0x32fc, 0x3340, 0x3384, 0x33c8,
    };
    if (!s->bootstrap_fixtures || size != 4 || (addr & 3)) {
        return NULL;
    }
    /* Four parameter banks written by original 40c2b97c..40c2bb90.
     * Keep only these identified words; no automatic waveform/event. */
    if (addr >= 0x1508010c && addr < 0x15080250) {
        unsigned off = addr - 0x1508010c;
        unsigned bank = off / 0x60;
        if (bank < 4 && off % 0x60 <= 0x20) {
            return &s->event_aux_1508[bank][(off % 0x60) / 4];
        }
    }
    for (unsigned ch = 0; ch < 15; ch++) {
        hwaddr base = 0x15080000 + offsets[ch];
        unsigned words = ch == 2 ? 13 : 8;
        if (addr >= base && addr < base + words * 4) {
            return &s->event_config_1508[ch][(addr - base) / 4];
        }
    }
    return NULL;
}


/* Native 40c2bdc8..40c2c5fc bit/byte packers. These are retained parameter
 * fields, not an output/edge source. +0x40 software trigger and +0x2fc live
 * status deliberately remain outside this contract. */
uint32_t *event_field_1508(NikonZ9State *s, hwaddr addr,
                                  unsigned size, uint32_t *mask)
{
    if (!s->bootstrap_fixtures || size != 4 || (addr & 3)) {
        return NULL;
    }
    /* Z9 40c2a448 / ZR 40e2ac14: identical post-translation setter.
     * Retain the low word, four high address bits and two unclassified
     * full-width arguments. These parameters do not launch DMA or IRQs.
     * The two banks have different register offsets, not mirrored windows.
     */
    if (s->event1508_front_address_model) {
        if (addr >= 0x15081268 && addr <= 0x15081274) {
            *mask = addr == 0x1508126c ? 0xf : UINT32_MAX;
            return &s->event_front_1508[(addr - 0x15081000) / 4];
        }
        if (addr >= 0x15084048 && addr <= 0x15084054) {
            *mask = addr == 0x1508404c ? 0xf : UINT32_MAX;
            return &s->event_secondary_front_1508[(addr - 0x15084000) / 4];
        }
    }
    if (addr >= 0x15085000 && addr <= 0x15085550) {
        /* Object a0280d880 +18/+20: 15085000/15085400. Original
         * 40c2aed0/aefc channel-zero configuration, not live counters
         * or pending status. Bank stride is observed, not a front alias. */
        unsigned bank = (addr - 0x15085000) / 0x400;
        unsigned off = (addr - 0x15085000) % 0x400;
        switch (off) {
        /* Z9 40c2ab50/ab84 / ZR 40e2b31c/b350: independent
         * RMW bits0/16 and 4/20. The following three byte packers
         * set +4/+8/+c. Retain exactly those fields in both banks;
         * no inferred enable, reset, pixel work or completion event. */
        case 0: case 4: case 8: case 0xc:
            if (!s->event1508_aux_config_model) {
                return NULL;
            }
            *mask = off == 0 ? 0x00110011 : off == 4 ? 0x1f :
                    off == 8 ? 0xff07 : 0x11ff;
            break;
        case 0x14: *mask = 0xff01ff; break; /* 40c2ace0 */
        case 0x18: *mask = 0xffff01ff; break;
        case 0x1c: case 0x20: *mask = 0x01ff01ff; break;
        case 0x28: *mask = 0xffffff; break;
        /* 40c2ad94 preserves old bits at 104 then ORs an input byte. */
        case 0x100: case 0x104: case 0x138: case 0x150: *mask = 0xff; break;
        case 0x10c: *mask = 0xf3; break;
        case 0x114: *mask = 0x3ff; break;
        case 0x120: *mask = 0x01010101; break;
        case 0x124: case 0x12c: case 0x13c: case 0x140: *mask = 0xffff; break;
        case 0x128: *mask = 0xfff; break;
        case 0x130: *mask = 0xff3; break;
        case 0x134: *mask = UINT32_MAX; break;
        default: return NULL;
        }
        return &s->event_capture_config_1508[bank][off / 4];
    }
    if (addr >= 0x15084000 && addr <= 0x15084120) {
        /* Original 40c29dc4: any nonzero W1 selects object+10.
         * Object a0280d880 has 15084000 here, independent of its +8
         * 15081000 bank. Retain only the byte/two-bit fields written
         * at 40c29dd0/ddc. The twelve fields of 40c2a6b4 have different
         * offsets from bank zero, not a register-bank alias. Follow-on
         * 40c29f58/a494/29f00/a588/a5ac/a600 also use their own offsets.
         * 40c2a38c writes five packed fields at 34..44.
         * No inferred secondary latch or input event. */
        unsigned off = addr - 0x15084000;
        unsigned word = off / 4;
        if (off >= 0x60 && off <= 0xdc) {
            *mask = 0xffffff; /* 40c2a494: 32 byte+halfword entries */
        } else switch (off) {
        case 0: *mask = 0xff; break;
        case 4: *mask = 3; break;
        case 0x10: case 0x18: case 0xe0: case 0xe4:
            *mask = 0x3fff3fff; break;
        case 0x14: *mask = 0x703; break;
        case 0x1c: *mask = 0x7ff00ff; break;
        case 0x20: *mask = 0x3fff; break;
        case 0x24: *mask = UINT32_MAX; break;
        case 0x28: *mask = 0x3fc; break;
        case 0x2c: *mask = 0x7fff00ff; break;
        case 0x30: *mask = 0x7fff7fff; break;
        case 0x34: case 0x3c: *mask = 0xff; break;
        case 0x38: *mask = 0x1fff; break;
        case 0x40: *mask = 0x3fff00ff; break;
        case 0x44: *mask = 0xff3fff; break;
        /* 40c2a494 preserves bits14..31 in secondary +58. No known
         * writer establishes those high bits in this implemented subset. */
        case 0x58: *mask = 0x3fff; break;
        case 0x5c: *mask = 0x3f; break;
        case 0xe8: *mask = 1; break;
        case 0xec: *mask = 0x7001f; break;
        case 0xf0: case 0xf4: *mask = 0x70007; break;
        case 0xf8: *mask = 0x1f3ff3ff; break;
        case 0xfc: *mask = 0x3ff; break;
        case 0x104: *mask = 0xfff; break;
        case 0x108: *mask = 0x1ff; break;
        case 0x10c: *mask = 0x1f; break;
        case 0x110: *mask = 0xf; break;
        case 0x114: case 0x118: *mask = 0x1fff; break;
        case 0x11c: case 0x120: *mask = 0x1f001f; break;
        default: return NULL;
        }
        return &s->event_secondary_front_1508[word];
    }
    if (addr >= 0x15081000 && addr <= 0x15081340) {
        /* Original 40c29be8 and bank-zero 40c29dc4. Retained packed
         * configuration only, not a CMOS input or waveform generator.
         * f0/fc are native RMW byte inputs with unrelated bits preserved;
         * higher bits have no known writer in this implemented subset. */
        unsigned off = addr - 0x15081000;
        if (off == 0x30 || off == 0x100 || off == 0x244 ||
            (off >= 0xa8 && off <= 0xb4) ||
            (off >= 0x10c && off <= 0x128)) {
            *mask = UINT32_MAX;
        } else if (off >= 0xc0 && off <= 0xdc) {
            *mask = 0xff00ff;
        } else if (off >= 0x280 && off <= 0x2fc) {
            /* 40c2a494: 32 byte+halfword entries. */
            *mask = 0xffffff;
        } else {
            switch (off) {
            case 0x4: case 0x254: case 0x25c:
            case 0x34: case 0x44: case 0xf0: case 0xfc: case 0x140:
                *mask = 0xff; break;
            case 0x28: *mask = 7; break;
            case 0x10: case 0x14: *mask = 0x1f; break; /* 40c29dfc */
            case 0x2c: case 0x308: *mask = 1; break;
            case 0x38: *mask = 0x101; break;
            case 0x3c: case 0x40: case 0x240: case 0x278: *mask = 0x3fff; break;
            case 0x48: *mask = 3; break;
            case 0x108: *mask = 0x107ff; break;
            /* Bank-zero 40c29f58, 40c2a358/a494/a6b4, then smaller
             * packers. No assumed secondary-bank mapping or event source. */
            case 0x22c: case 0x238: case 0x300: case 0x304: *mask = 0x3fff3fff; break;
            case 0x230: *mask = 0x703; break;
            case 0x234: *mask = 0x1ff; break;
            case 0x23c: *mask = 0x7ff00ff; break;
            case 0x248: *mask = 0x3fc; break;
            case 0x24c: *mask = 0x7fff00ff; break;
            case 0x250: *mask = 0x7fff7fff; break;
            case 0x258: case 0x334: case 0x338: *mask = 0x1fff; break;
            case 0x260: *mask = 0x3fff00ff; break;
            case 0x264: *mask = 0xff3fff; break;
            case 0x27c: *mask = 0x3f; break;
            case 0x30c: *mask = 0x7001f; break;
            case 0x310: case 0x314: *mask = 0x70007; break;
            case 0x318: *mask = 0x1f3ff3ff; break;
            case 0x31c: *mask = 0x3ff; break;
            case 0x324: *mask = 0xfff; break;
            case 0x328: *mask = 0x1ff; break;
            case 0x32c: *mask = 0x1f; break;
            case 0x330: *mask = 0xf; break;
            case 0x33c: case 0x340: *mask = 0x1f001f; break;
            default: return NULL;
            }
        }
        return &s->event_front_1508[off / 4];
    }
    if (addr >= 0x15083000 && addr < 0x15083554) {
        /* Table 41605f38 +0x20 points to the direct word written by
         * 40c2c9bc. Its physical meaning is not inferred from value one. */
        static const uint16_t direct[15] = {
            0x24, 0x68, 0xc0, 0x100, 0x144, 0x188, 0x1cc, 0x210,
            0x254, 0x298, 0x2dc, 0x320, 0x364, 0x3a8, 0x3ec,
        };
        unsigned off = addr - 0x15083000;
        /* 40c2ca3c, table+28: two full parameter words. Bit14 has
         * no table pointer; its single word uses object-base +3f0.
         * Do not absorb the following command/live-status words. */
        for (unsigned ch = 0; ch < 14; ch++) {
            if (off == direct[ch] + 4 || off == direct[ch] + 8) {
                *mask = UINT32_MAX;
                return &s->event_pair_1508[ch][(off - direct[ch] - 4) / 4];
            }
        }
        if (off == 0x3f0) {
            *mask = UINT32_MAX;
            return &s->event_pair_1508[14][0];
        }
        for (unsigned ch = 0; ch < ARRAY_SIZE(direct); ch++) {
            if (off == direct[ch]) {
                *mask = UINT32_MAX;
                return &s->event_direct_1508[ch];
            }
        }
        switch (off) {
        case 0x420: case 0x424: case 0x428: *mask = 3; break;
        case 0x42c: case 0x430: case 0x434: case 0x43c:
        case 0x444: case 0x448: *mask = 1; break;
        case 0x438: *mask = 0x13; break;
        case 0x440: *mask = 7; break;
        case 0x53c: case 0x544: *mask = 0xffff; break;
        case 0x540: *mask = 0xffffff; break;
        case 0x550: *mask = 0x31; break;
        default: return NULL;
        }
        return &s->event_output_config_1508[(off - 0x400) / 4];
    }
    if (addr < 0x15080000 || addr >= 0x15080314) {
        return NULL;
    }
    unsigned off = addr - 0x15080000;
    switch (off) {
    case 0x50: case 0x68:
        /* Original 40c2b8a8/40c2b91c retain interrupt enable masks.
         * Callers pass full 32-bit masks; this write alone creates no
         * pending event. +54/+6c have separate opt-in status input
         * contracts, never a side effect of these masks. */
        *mask = UINT32_MAX;
        break;
    case 0x5c:
        /* 40c2b96c masks its parameter to twenty bits. */
        *mask = 0xfffff;
        break;
    case 0xd0: case 0xd4: case 0xe4: case 0xec: case 0xf0: case 0xf4:
        *mask = 1;
        break;
    case 0x2c8:
        /* ZR C1.11 40ec7440 -> 40e2c8fc masks the resource-derived
         * argument to 16 bits; native 060 writes 0xfc0. Keep Z9's
         * existing one-bit contract. This field creates no event. */
        *mask = object_dynamic_cast(OBJECT(s), MACHINE_TYPE_NAME("nikon-zr-lab"))
                ? 0xffff : 1;
        break;
    case 0xd8:
        *mask = 0x1f;
        break;
    case 0xdc: case 0xe0: case 0x2d4: case 0x2e4:
        *mask = 0xf;
        break;
    case 0xe8:
        *mask = 3;
        break;
    case 0xf8: case 0xfc: case 0x100: case 0x104: case 0x108:
        *mask = 0x7f;
        break;
    case 0x28c: case 0x2a8:
        *mask = 0xfffff;
        break;
    case 0x290: case 0x298: case 0x29c: case 0x310:
        *mask = UINT32_MAX;
        break;
    case 0x294: case 0x304: case 0x30c:
        *mask = 0xff;
        break;
    case 0x2a0: case 0x2a4:
        *mask = 0xffffff;
        break;
    case 0x2ac: case 0x2b0: case 0x2b8: case 0x2bc:
        *mask = 0xfff0;
        break;
    case 0x2b4: case 0x2c0:
        *mask = 0xfffc;
        break;
    case 0x2d0: case 0x308:
        *mask = 0x0f0f0f0f;
        break;
    case 0x2d8: case 0x2dc: case 0x2e0: case 0x300:
        *mask = 0x03030303;
        break;
    case 0x2e8: case 0x2ec: case 0x2f0: case 0x2f4: case 0x2f8:
        *mask = 0x1111ffff;
        break;
    default:
        return NULL;
    }
    return &s->event_extended_1508[off / 4];
}


uint32_t *serial5_config(NikonZ9State *s, hwaddr addr, unsigned size)
{
    /* Original 40c17510/5bc: mode +8/+c/+18 and divider +14.
     * FIFO, transfer control and completion are deliberately not covered.
     */
    static const unsigned offsets[] = {8, 0xc, 0x14, 0x18};
    if (!s->bootstrap_fixtures || size != 4 || addr < 0x0e200100 || addr >= 0x0e200600) {
        return NULL;
    }
    for (unsigned i = 0; i < ARRAY_SIZE(offsets); i++) {
        if ((addr & 255) == offsets[i]) {
            return &s->serial5_config[(addr - 0x0e200100) / 0x100][i];
        }
    }
    return NULL;
}


uint32_t *serial11_config(NikonZ9State *s, hwaddr addr, unsigned size)
{
    /* Original 40c142fc configuration; serial-fixture adds FIFO/control
     * behavior to the retained configuration words below. */
    static const unsigned offsets[] = {8, 0xc, 0x10, 0x18, 0x1c,
                                       0x34, 0x38, 0x3c, 0x4c, 0x20};
    if (!s->bootstrap_fixtures || size != 4 ||
        addr < 0x0e700000 || addr >= 0x0e700b00) {
        return NULL;
    }
    for (unsigned i = 0; i < ARRAY_SIZE(offsets); i++) {
        if ((addr & 255) == offsets[i]) {
            return &s->serial_config[(addr - 0x0e700000) / 0x100][i];
        }
    }
    return NULL;
}


/* Original 40ca6c70/40ca6e24 pair RAM and serial FIFO addresses, then 40c16618
 * configures these three banks of eight DMA channels (0x20-byte stride at
 * 40c163c0). Bit 31 arms the request; no serial producer or completion yet.
 */
uint32_t *peripheral24_word(NikonZ9State *s, hwaddr addr, unsigned size)
{
    if (!s->bootstrap_fixtures || size != 4 || (addr & 3) ||
        addr < 0x0e100100 || addr >= 0x0e120200) {
        return NULL;
    }
    unsigned bank = (addr - 0x0e100000) >> 16;
    unsigned off = addr & 0xffff;
    if (bank >= 3 || off < 0x100 || off >= 0x200 ||
        (off & 0x1f) > 0x18 || (off & 0x1f) == 0x14) {
        return NULL;
    }
    return &s->peripheral24[bank * 8 + (off - 0x100) / 0x20][(off & 0x1f) / 4];
}


/* Original 40c2ff3c reads three idle states; 40c30114..40c30314
 * configure two banks of four 36-bit addresses, stride and selectors.
 * Idle zero and a reset-to-idle command are lab assumptions. Native
 * 40c304e0/40c307d8 clear the event words at +108/+214/+314 (W1C modeled).
 * No data movement, event producer or active command is implemented yet. */
uint32_t *stream154c_word(NikonZ9State *s, hwaddr addr, unsigned size,
                               bool write, uint32_t *mask)
{
    if (!s->bootstrap_fixtures || size != 4 || (addr & 3) ||
        addr < 0x154c0000 || addr >= 0x154c0c00) {
        return NULL;
    }
    unsigned channel = (addr - 0x154c0000) / 0x400;
    unsigned off = addr & 0x3ff, reg = off & 0xff;
    *mask = UINT32_MAX;
    if (off == 0x10 || off == 0x14) {
        if (!s->stream154c_stop_model || !write) {
            return NULL;
        }
        *mask = 1;
    } else if (off == 0x220 || off == 0x320) {
        if (!s->stream154c_stop_model || write) {
            return NULL;
        }
        /* Original 40c30770 consumes two bank-selection fields. Empty
         * banks have no selected completed buffer; zero is a hypothesis,
         * not a producer, image completion or measured hardware value. */
        *mask = 3;
    } else if (off == 0xc || off == 0x18) {
        *mask = off == 0x18 ? 0xff : UINT32_MAX;
    } else if (off == 0x100 || off == 0x200 || off == 0x300) {
        *mask = write ? (s->stream154c_stop_model ? 3 : 1) : UINT32_MAX;
    } else if (off == 0x104 || off == 0x118) {
        *mask = off == 0x104 ? 0x11 : 0xff;
    } else if (off == 0x108 || off == 0x10c) {
        *mask = off == 0x108 ? 0x11 : 0x202;
    } else if (off >= 0x200 && off < 0x400) {
        if (reg == 4) {
            *mask = 0xf3;
        } else if (reg == 0x10) {
            *mask = 0x111;
        } else if (reg == 0xc || reg == 0x14 || reg == 0x8c) {
            *mask = reg == 0xc ? 0x202 : reg == 0x14 ? 0x111 : 1;
        } else if (reg == 0x1c) {
            *mask = 0x731;
        } else if (reg >= 0x40 && reg <= 0x7c) {
            *mask = (reg & 4) ? 0xf : UINT32_MAX;
        } else if (reg == 0x80 || reg == 0x84) {
            *mask = reg == 0x80 ? 0 : 1;
        } else if (reg == 0x88) {
            *mask = 0xffff;
        } else {
            return NULL;
        }
    } else {
        return NULL;
    }
    return &s->stream154c_config[channel][off / 4];
}


/* Original 40c137c8..40c13b30 emits these exact parameter words; 40c1377c
 * retains the original caller's full-width word at +20. First 18 entries
 * preserve the old contract. Only +100 gains read-modify-write with an
 * explicitly supplied initial word. Holes/status/transfer remain absent. */
const nikon_z63_z9lab_anon_config1524_fields_t config1524_fields[] = {
    {0x4c, 0xff}, {0x50, 0x3f}, {0x54, 0x3f}, {0x60, 0xf},
    {0x5c, UINT32_MAX}, {0x64, 1}, {0xa0, 0xffff}, {0xa4, 0xffff},
    {0xa8, 0x3ff}, {0xac, 0x1ff}, {0xb0, 0x1ff}, {0xb4, 0x1ff},
    {0xb8, 0x7ff}, {0xbc, 0x7ff}, {0xc0, 0x7ff}, {0xc4, 0xff},
    {0xc8, 0x3f}, {0xcc, 0x3f},
    {0x100, 0xff}, {0x10c, 0x7ff}, {0x110, 3}, {0x104, 1},
    {0x11c, 0xff}, {0x120, 3}, {0x124, 3}, {0x128, 3},
    {0x108, 0x1f}, {0x12c, 0x1fff}, {0x174, 0xff}, {0x178, 3},
    {0x17c, 3}, {0x180, 3}, {0x118, 1}, {0x170, 1},
    {0x130, 0xf}, {0x134, UINT32_MAX}, {0x138, UINT32_MAX},
    {0x13c, UINT32_MAX}, {0x140, UINT32_MAX},
    {0x144, 0xf}, {0x148, UINT32_MAX}, {0x14c, UINT32_MAX},
    {0x150, UINT32_MAX}, {0x154, UINT32_MAX},
    {0x184, 0xf}, {0x188, UINT32_MAX}, {0x18c, UINT32_MAX},
    {0x190, UINT32_MAX}, {0x194, UINT32_MAX},
    {0x198, 0xf}, {0x19c, UINT32_MAX}, {0x1a0, UINT32_MAX},
    {0x1a4, UINT32_MAX}, {0x1a8, UINT32_MAX},
    {0x200, UINT32_MAX}, {0x204, 0xfff}, {0x208, UINT32_MAX},
    {0x20c, UINT32_MAX}, {0x210, 3},
    {0x214, UINT32_MAX}, {0x218, 0xfff}, {0x21c, UINT32_MAX},
    {0x220, UINT32_MAX}, {0x224, 3}, {0x20, UINT32_MAX},
};

G_STATIC_ASSERT(ARRAY_SIZE(config1524_fields) == 65);


/* Z9 original40c2063c/668/6a0 and ZR40e20d9c/dc8/e00
 * have identical field packing; original board objects bind150d9800.
 * 28 sparse words, two independent banks of four 36-bit addresses.
 * No result register, buffer ownership, pixel work or IRQ is inferred. */
const nikon_z63_z9lab_anon_primary_d980_fields_t primary_d980_fields[] = {
    {0x000,3}, {0x004,0x3fff3fff}, {0x008,0x3fff3fff}, {0x010,0x7f},
    {0x100,0xffff}, {0x104,0xff}, {0x108,1}, {0x10c,1},
    {0x110,0xff}, {0x114,3}, {0x118,3}, {0x11c,3},
    {0x120,UINT32_MAX}, {0x124,15}, {0x128,UINT32_MAX}, {0x12c,15},
    {0x130,UINT32_MAX}, {0x134,15}, {0x138,UINT32_MAX}, {0x13c,15},
    {0x140,UINT32_MAX}, {0x144,15}, {0x148,UINT32_MAX}, {0x14c,15},
    {0x150,UINT32_MAX}, {0x154,15}, {0x158,UINT32_MAX}, {0x15c,15},
};


/* Original40caf270 maps logical units to primary status groups. Direct
 * drains have no forced-reset command. Raw streaming is synchronous, so
 * all already-issued output DMA is complete when a stop write is accepted. */
const nikon_z63_z9lab_anon_primary_direct_stops_t primary_direct_stops[] = {
    /* Independently mapped by Z9 original40caf270 / ZR40eb8c9c.
     * These rows do not admit new commands without the opt-in below. */
    {0x2, 0x8000, 0}, {0x4, 0x100000, 0}, {0x8, 0x20, 1},
    {0x10000, 0x20000, 0}, {0x20000, 0x400000, 0},
    {0x10, 0x4000000, 0}, {0x20, 0x10000000, 0}, {0x100, 0x1000000, 0},
    {0x200, 0x2000, 1}, {0x400, 0x8000, 1}, {0x800, 0x20000, 1},
    {0x4000, 0x4000000, 1},
    {0x8000, 0x10000000, 1}, /* original ZR40eb8e24 */
};


/*
 * Z 6III playback resize (z63-playback-resize). The playback job decodes
 * the JPEG with the model above, then programs A1 (0x15421100) with
 * +4 = 0x5001 and the two coefficient banks at 0x15427000/0x15428000,
 * and expects the result at output instance B1 (0x15432000). The firmware
 * addresses are from docs/plan.md ("Playback stops at the resizer").
 *
 * The register interpretation is the A2 thumbnail route's: +0x20/+0x28
 * are the NV16 luma/chroma planes, +0x38/+0x3c their pitches, +0x4c/
 * +0x50 the source width/height. B1's +0x20/+0x28 (or the header's first
 * row at +0x200/+0x208) are the destination planes and +0x38/+0x4c/+0x50
 * its pitch/width/height. That mapping is DECLARED, not measured: the
 * GUI does not start on this tree, so playback never reaches this model
 * here. The pixel path is functional nearest-neighbour NV16, not the
 * silicon filter; when the destination geometry is not programmed the
 * job is acknowledged without writing pixels and says so once.
 */
const unsigned z63_playback_resize_offsets[] = {
    0x20, 0x24, 0x28, 0x2c, 0x38, 0x3c, 0x40, 0x44, 0x48, 0x4c, 0x50,
};


uint32_t *engine_init_word(NikonZ9State *s, hwaddr addr, unsigned size)
{
    if (!s->bootstrap_fixtures || size != 4) {
        return NULL;
    }
    uint32_t upper_mask;
    uint32_t *upper = engine_150c_upper_word(s, addr, size, &upper_mask);
    if (upper) {
        return upper;
    }
    if (addr == 0x15000000) {
        return &s->engine_1500_init;
    }
    if (addr >= 0x150c0000 && addr <= 0x150c0320 && !(addr & 3)) {
        unsigned off = addr & 0xffff;
        /* Native 40c1fc00/34/70, 40c20008/24 configure packed fields,
         * ten parameter rows and sixteen mask words. No start/commit or
         * event pending/acknowledgement registers admitted here. */
        if (off == 0 || off == 4 || off == 0x10 || off == 0x14 || off == 0x18 ||
            (off >= 0x20 && off <= 0x30) || off == 0x60 ||
            (off >= 0x70 && off <= 0x134) || off == 0x13c ||
            off == 0x200 || off == 0x20c || off == 0x218 ||
            off == 0x248 || off == 0x254 || off == 0x260 ||
            (off >= 0x290 && off <= 0x2f0 && (off - 0x290) % 12 == 0) ||
            off == 0x320) {
            return &s->engine_150c_init[off / 4];
        }
        return NULL;
    }
    if (addr >= 0x15040000 && addr <= 0x15040800) {
        unsigned off = addr - 0x15040000;
        /* 40c23620 writes up to sixteen 11-word table rows through five
         * disjoint banks, four masks and four per-bit configuration words.
         * Parameters only: no inferred traffic mapping or error producer. */
        if (!(off & 3) && (off == 0 || off == 4 || off == 8 || off == 0x800 ||
            (off >= 0x10 && off <= 0x2c) ||
            (off >= 0x40 && off <= 0x17c) ||
            (off >= 0x200 && off <= 0x23c) ||
            (off >= 0x280 && off <= 0x37c) ||
            (off >= 0x400 && off <= 0x43c))) {
            return &s->engine_1504_init[off / 4];
        }
        return NULL;
    }
    unsigned bank;
    if (addr >= 0x153c0000 && addr <= 0x153c0044) {
        bank = 0;
    } else if (addr >= 0x15400000 && addr <= 0x15400044) {
        bank = 1;
    } else {
        return NULL;
    }
    unsigned off = addr & 0xffff;
    if (off == 0 || off == 4 || off == 0x44) {
        return &s->engine_pair_init[bank][off == 0x44 ? 2 : off / 4];
    }
    return NULL;
}


const MemoryRegionOps unknown_ops = {
    .read = unknown_read,
    .write = unknown_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 8 },
    .impl = { .min_access_size = 1, .max_access_size = 8 },
};


const MemoryRegionOps dma_ops = {
    .read = dma_read, .write = dma_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};
