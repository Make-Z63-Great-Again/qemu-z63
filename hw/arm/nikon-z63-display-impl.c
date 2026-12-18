// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"

bool z63_dsi_offset_known(hwaddr off)
{
    switch (off) {
    case 0x000: case 0x004: case 0x008: case 0x00c:
    case 0x010: case 0x014: case 0x018:
    case 0x02c: case 0x034: case 0x038: case 0x03c:
    case 0x040: case 0x044: case 0x048: case 0x04c:
    case 0x050: case 0x054: case 0x058: case 0x05c: case 0x060:
    case 0x068: case 0x06c: case 0x070: case 0x074:
    case 0x090: case 0x094: case 0x098: case 0x09c:
    case 0x0a0: case 0x0a4: case 0x0a8: case 0x0ac: case 0x0b0:
    case 0x0c0: case 0x0c8:
    case 0x100:
    case 0x140: case 0x144: case 0x148: case 0x14c:
    case 0x150: case 0x154: case 0x158: case 0x15c: case 0x160:
    case 0x190:
    case 0x400: case 0x404: case 0x408:
        return true;
    default:
        return false;
    }
}

bool z63_dsi_read_only(hwaddr off)
{
    return off == Z63_DSI_VERSION || off == Z63_DSI_CMD_PKT_STATUS ||
           off == Z63_DSI_PHY_STATUS || off == Z63_DSI_INT_ST1 ||
           off == Z63_DSI_SDF_3D_ACT ||
           (off >= Z63_DSI_ACT_FIRST && off <= Z63_DSI_ACT_LAST &&
            !(off & 3));
}

bool z63_disp_cplx_known(unsigned page, hwaddr off)
{
    switch (page) {
    case Z63_DISP_PAGE_SEL:
        /* 0x1548C000: one register, three 2-bit fields at [1:0] [5:4] [9:8],
         * written only, at 0x402b4688. */
        return off == 0x000;

    case Z63_DISP_PAGE_E:
        /* 0x1548E000: 0x402b4f58/0x402b4f98 (+0x000, +0x008),
         * 0x402b5060/0x402b503c (+0x004), 0x402b0528/0x402b0c70/0x402b4fd0
         * (+0x100 gate, +0x300), 0x402b5080/0x402b50a0 (+0x104),
         * 0x402b50bc/0x402b5108 (+0x200). */
        return off == 0x000 || off == 0x004 || off == 0x008 ||
               off == 0x100 || off == 0x104 || off == 0x200 || off == 0x300;

    case Z63_DISP_PAGE_F:
        /* 0x1548F000: +0x000 gate (0x402b0300/0x402b0528/0x402b0c70),
         * +0x100 (0x402b5148/0x402b5194), +0x200/+0x204
         * (0x402b51d4/0x402b5214). */
        return off == 0x000 || off == 0x100 ||
               off == 0x200 || off == 0x204;

    case Z63_DISP_PAGE_PWR:
        /* 0x15490000: four 0x100 sub-blocks at +0x000/+0x100/+0x200/+0x300
         * (dispatcher indices 10..13) plus two more at +0x800/+0x900 reached
         * through each unit descriptor's window-1 pointer. The accessors
         * come in pairs that pick one of two sub-blocks from a boolean
         * (0x402b60c0: `v4 = 0x15490280; if (a2) v4 = 0x15490380`) and the
         * two pairs have different register sets, so a per-offset whitelist
         * would have to guess which sub-block is which kind. Accepted as a
         * span instead; the rest of the page still stops. */
        return off < 0x400 || (off >= 0x800 && off < 0xa00);

    case Z63_DISP_PAGE_U0:
    case Z63_DISP_PAGE_U1:
        /* 0x15491000 and 0x15492000 are two identical instances.
         * +0x000 gate (0x402b0528/0x402b0c70); +0x100/+0x104
         * (0x402b5250/0x402b5298, 0x402b52d4/0x402b52f4); +0x200
         * (0x402b5310/0x402b5340); +0x300/+0x304/+0x308
         * (0x402b5398/0x402b53dc, 0x402b5420); and a 10 x 16-byte table at
         * +0x400..+0x49f written by the loop at 0x402b5454 (four 7-bit
         * values per word, mask 0x80808080 preserved). */
        return off == 0x000 || off == 0x100 || off == 0x104 ||
               off == 0x200 || off == 0x300 || off == 0x304 ||
               off == 0x308 || (off >= 0x400 && off < 0x4a0);

    default:
        return false;
    }
}

uint32_t z63_dsi_phy_status(const uint32_t *dsi)
{
    if (!(dsi[Z63_DSI_PHY_RSTZ / 4] & 1)) {
        return 0;
    }
    if (dsi[Z63_DSI_PHY_ULPS_CTRL / 4] == 5) {
        return 0;
    }
    return z63_dsi_phy_stop_ulps[dsi[Z63_DSI_PHY_IF_CFG / 4] & 3];
}

void z63_dsi_shadow_latch(uint32_t *dsi)
{
    unsigned i;

    for (i = 0; i < ARRAY_SIZE(z63_dsi_shadow); i++) {
        dsi[z63_dsi_shadow[i][1] / 4] = dsi[z63_dsi_shadow[i][0] / 4];
    }
}

uint64_t z63_dsi_read(Z63Display *d, hwaddr off, unsigned size)
{
    uint32_t *dsi = &d->cplx_regs[Z63_DSI_PAGE_OFF / 4];

    switch (off) {
    case Z63_DSI_PHY_STATUS:
        return z63_dsi_phy_status(dsi);

    /* Three read-only registers the firmware reads but never compares
     * against anything: 0x402b4ed4 splits 0x000 into a byte and a halfword
     * and stores both in a status struct; 0x402b4edc stores 0x074 in the
     * same struct; 0x402b063c hands 0x0c0 to a callback as message
     * 0x41030007. Reading 0 is a declared choice, like the board's
     * soc-revision: this image cannot tell the difference, and the real
     * values (a DWC design/revision/product id, a command-FIFO status and
     * an interrupt status) are unmeasured. No interrupt is modelled. */
    case Z63_DSI_VERSION:
    case Z63_DSI_CMD_PKT_STATUS:
    case Z63_DSI_INT_ST1:
        return 0;

    default:
        if (!z63_dsi_offset_known(off)) {
            z63_stop_read("DSI", Z63_DISP_CPLX_BASE + Z63_DSI_PAGE_OFF + off,
                          size);
            return 0;
        }
        /* GEN_PLD_DATA (0x070) is a payload FIFO on real hardware; the
         * firmware only ever writes it (0x402b4b54) so nothing here depends
         * on the read, and returning the last word written is the smallest
         * answer that is not invented. */
        return dsi[off / 4];
    }
}

void z63_dsi_write(Z63Display *d, hwaddr off, uint64_t value,
                          unsigned size)
{
    uint32_t *dsi = &d->cplx_regs[Z63_DSI_PAGE_OFF / 4];
    hwaddr abs = Z63_DISP_CPLX_BASE + Z63_DSI_PAGE_OFF + off;

    if (!z63_dsi_offset_known(off)) {
        z63_stop_write("DSI", abs, size, value);
        return;
    }
    if (z63_dsi_read_only(off)) {
        /* The firmware never writes these. A write means either a new
         * firmware path or a wrong model, and both are worth a stop. */
        z63_stop_write("DSI-RO", abs, size, value);
        return;
    }

    if (off == Z63_DSI_VID_SHADOW_CTRL) {
        if (value & Z63_DSI_SHADOW_REQ) {
            z63_dsi_shadow_latch(dsi);
        }
        dsi[off / 4] = (uint32_t)value & ~Z63_DSI_SHADOW_REQ;
        return;
    }

    dsi[off / 4] = value;
}

uint64_t z63_disp_cplx_read(void *opaque, hwaddr addr, unsigned size)
{
    Z63Display *d = opaque;
    unsigned page;
    hwaddr off;

    if (size != 4 || (addr & 3) || addr >= Z63_DISP_CPLX_SIZE) {
        z63_stop_read("DISP-CPLX", Z63_DISP_CPLX_BASE + addr, size);
        return 0;
    }
    page = addr >> 12;
    off = addr & 0xfff;

    if (page == Z63_DISP_PAGE_DSI) {
        return z63_dsi_read(d, off, size);
    }
    if (!z63_disp_cplx_known(page, off)) {
        z63_stop_read("DISP-CPLX", Z63_DISP_CPLX_BASE + addr, size);
        return 0;
    }
    /* Reads of an enumerated offset that has never been written return 0.
     * That is NOT a measured reset value -- 0x15490220 and 0x15490320, for
     * instance, are only ever read (0x402b65fc assembles them into one
     * 32-bit value) and their real reset state is unknown. */
    return d->cplx_regs[addr / 4];
}

void z63_disp_cplx_write(void *opaque, hwaddr addr, uint64_t value,
                                unsigned size)
{
    Z63Display *d = opaque;
    unsigned page;
    hwaddr off;

    if (size != 4 || (addr & 3) || addr >= Z63_DISP_CPLX_SIZE) {
        z63_stop_write("DISP-CPLX", Z63_DISP_CPLX_BASE + addr, size, value);
        return;
    }
    page = addr >> 12;
    off = addr & 0xfff;

    if (page == Z63_DISP_PAGE_DSI) {
        z63_dsi_write(d, off, value, size);
        return;
    }
    if (!z63_disp_cplx_known(page, off)) {
        z63_stop_write("DISP-CPLX", Z63_DISP_CPLX_BASE + addr, size, value);
        return;
    }

    /* 0x1548E004 is the only latching register in the six control pages.
     * 0x402b5060 writes the literal 1; 0x402b503c is a getter that returns
     * true only when bits [1:0] both read 1, so the firmware expects the
     * hardware to set bit 1 in response.
     *
     * DECLARED CHOICE, not measured. 0x402b503c has no direct caller -- it
     * is reached through a dispatch table -- so whether anything loops on it
     * is unknown, and so is how long the real hardware takes. Bit 1 is set
     * immediately because that is the only behaviour that cannot hang; if
     * this turns out to matter, the firmware side to re-read is 0x402b503c.
     */
    if (page == Z63_DISP_PAGE_E && off == 0x004 && (value & 1)) {
        value |= 2;
    }
    /* 0x15490000/+0x100/+0x200/+0x300: start/stop/clear words, above. */
    if (page == Z63_DISP_PAGE_PWR && off < 0x400 && !(off & 0xff)) {
        value = z63_disp_command(value);
    }

    d->cplx_regs[addr / 4] = value;
}

void z63_disp_irq_update(Z63DispWin *w)
{
    if (w->irq) {
        qemu_set_irq(w->irq,
                     (w->words[Z63_DISP_R_PEND0 / 4] &
                      w->words[Z63_DISP_R_MASK0 / 4]) ||
                     (w->words[Z63_DISP_R_PEND1 / 4] &
                      w->words[Z63_DISP_R_MASK1 / 4]));
    }
}

uint64_t z63_disp_win_read(void *opaque, hwaddr addr, unsigned size)
{
    Z63DispWin *w = opaque;

    if (size != 4 || (addr & 3) || addr >= w->size) {
        z63_stop_read(w->name, w->base + addr, size);
        return 0;
    }
    return w->words[addr / 4];
}

void z63_disp_win_write(void *opaque, hwaddr addr, uint64_t value,
                               unsigned size)
{
    Z63DispWin *w = opaque;

    if (size != 4 || (addr & 3) || addr >= w->size) {
        z63_stop_write(w->name, w->base + addr, size, value);
        return;
    }
    if (z63_disp_is_command(addr)) {
        value = z63_disp_command(value);
    }
    if (w->irq && (addr == Z63_DISP_R_PEND0 || addr == Z63_DISP_R_PEND1)) {
        w->words[addr / 4] &= ~(uint32_t)value;
    } else {
        w->words[addr / 4] = value;
    }
    if (w->irq && (addr == Z63_DISP_R_PEND0 || addr == Z63_DISP_R_PEND1 ||
                   addr == Z63_DISP_R_MASK0 || addr == Z63_DISP_R_MASK1)) {
        z63_disp_irq_update(w);
    }
}

uint64_t z63_disp_refuse_read(void *opaque, hwaddr addr,
                                    unsigned size)
{
    Z63DispWin *w = opaque;

    z63_stop_read(w->name, w->base + addr, size);
    return 0;
}

void z63_disp_refuse_write(void *opaque, hwaddr addr, uint64_t value,
                                  unsigned size)
{
    Z63DispWin *w = opaque;

    z63_stop_write(w->name, w->base + addr, size, value);
}

void z63_display_reset(Z63Display *d)
{
    unsigned i;

    memset(d->cplx_regs, 0, sizeof(d->cplx_regs));
    for (i = 0; i < Z63_DISP_UNIT_INST; i++) {
        memset(d->unit_regs[i], 0, sizeof(d->unit_regs[i]));
    }
}

void z63_display_init(Object *owner, MemoryRegion *sysmem,
                             DeviceState *gic, Z63Display *d)
{
    static const char *const unit_names[Z63_DISP_UNIT_INST] = {
        "DISP-UNIT0", "DISP-UNIT1",
    };
    unsigned i;

    z63_display_reset(d);

    /* 0x1548c000..0x15492fff, one region so that an address in a page's
     * unenumerated space still reaches this model and stops with the block
     * name rather than landing in the unassigned pool. */
    memory_region_init_io(&d->cplx, owner, &z63_disp_cplx_ops, d,
                          "z63-display-complex", Z63_DISP_CPLX_SIZE);
    memory_region_add_subregion(sysmem, Z63_DISP_CPLX_BASE, &d->cplx);

    /* The two DISP unit windows. One subregion each, so the stop message
     * names the unit. */
    for (i = 0; i < Z63_DISP_UNIT_INST; i++) {
        d->unit[i].name = unit_names[i];
        d->unit[i].base = Z63_DISP_UNIT_BASE + i * Z63_DISP_UNIT_STRIDE;
        d->unit[i].size = Z63_DISP_UNIT_STRIDE;
        d->unit[i].words = d->unit_regs[i];
        d->unit[i].irq = qdev_get_gpio_in(gic,
                                          Z63_GIC_SPI(Z63_SPI_DISP_0 + i));
        memory_region_init_io(&d->unit[i].region, owner, &z63_disp_win_ops,
                              &d->unit[i], d->unit[i].name,
                              d->unit[i].size);
        memory_region_add_subregion(sysmem, d->unit[i].base,
                                    &d->unit[i].region);
    }

    /* 0x15496000+0x3000 was mapped refuse-only here while the block was
     * unidentified. It has since been reversed as the HDMI transmitter and
     * is owned by nikon-z63-hdmi.h, so this model must not claim it: two
     * regions over one span is a conflict QEMU resolves by priority rather
     * than by complaining. See docs/hdmi-registers.md. */

    /* Window 2: the units' lookup-table RAM. Mapped refuse-only while no
     * offset was established. The MCU-driven start then reached
     * sub_402B4088 (caller 0x402de948), which fills three 33-entry 11-bit
     * tables at +0x1000..+0x1040, +0x1080..+0x10c0 and +0x1100..+0x1140
     * of a unit's window (it stopped on 0x15c85000, unit 1) -- a table
     * written by a loop, which is RAM, and ../n-research/z8-qemu names
     * 0x15c80000 / 0x15c84000 the same way: LUT RAM of resources 0x1c7 /
     * 0x1c8. So it is RAM now. Nothing here applies the tables; the
     * scanout's output-LUT check (0x1530) still refuses a frame that would
     * need them. */
    memory_region_init_ram(&d->win2, NULL, "z63-display-lut",
                           (uint64_t)Z63_DISP_UNIT_INST * Z63_DISP_UNIT_STRIDE,
                           &error_fatal);
    memory_region_add_subregion(sysmem, Z63_DISP_WIN2_BASE, &d->win2);
}
