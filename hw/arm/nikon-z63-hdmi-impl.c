// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"

bool z63_hdmi_cfg_known(hwaddr off)      /* 0x15496000, 37 words */
{
    return off == 0x070 || Z63_HDMI_R(off, 0x08c, 0x094) || off == 0x0b0 ||
           off == 0x140 || off == 0x150 || off == 0x220 || off == 0x244 ||
           off == 0x250 || Z63_HDMI_R(off, 0x264, 0x268) ||
           Z63_HDMI_R(off, 0x27c, 0x280) || Z63_HDMI_R(off, 0x294, 0x298) ||
           Z63_HDMI_R(off, 0x2ac, 0x2fc);
}

bool z63_hdmi_tx_known(hwaddr off)       /* 0x15497000, 470 words */
{
    return
        /* id, control, interrupt group A and B */
        Z63_HDMI_R(off, 0x000, 0x010) || off == 0x018 || off == 0x020 ||
        Z63_HDMI_R(off, 0x050, 0x05c) || Z63_HDMI_R(off, 0x090, 0x09c) ||
        off == 0x0d0 ||
        /* unreachable bulk tables (0x402B92DC, 0x402B935C, 0x402B970C,
         * 0x402B93EC, 0x402B97BC) */
        Z63_HDMI_R(off, 0x120, 0x130) || Z63_HDMI_R(off, 0x140, 0x148) ||
        Z63_HDMI_R(off, 0x150, 0x1d8) || Z63_HDMI_R(off, 0x220, 0x2fc) ||
        Z63_HDMI_R(off, 0x320, 0x3fc) ||
        /* video status (read-only) and the video/audio front end */
        Z63_HDMI_R(off, 0x400, 0x410) || Z63_HDMI_R(off, 0x420, 0x42c) ||
        Z63_HDMI_R(off, 0x43c, 0x454) || off == 0x460 ||
        Z63_HDMI_R(off, 0x4a0, 0x4b4) ||
        /* interrupt group C */
        Z63_HDMI_R(off, 0x600, 0x604) || Z63_HDMI_R(off, 0x610, 0x614) ||
        /* packet slots 0x620/640/660/680/6a0 */
        Z63_HDMI_R(off, 0x620, 0x6bf) ||
        /* packet slots 0x720/740/760/780/7a0/7c0 */
        Z63_HDMI_R(off, 0x720, 0x7df) ||
        Z63_HDMI_R(off, 0x810, 0x814) || off == 0x81c ||
        /* packet slots 0x820/840/860/880/8a0 */
        Z63_HDMI_R(off, 0x820, 0x8bf) ||
        /* packet slots 0x8e0 and 0x920 */
        Z63_HDMI_R(off, 0x8e0, 0x8ff) || Z63_HDMI_R(off, 0x920, 0x93f) ||
        off == 0x948 ||
        /* DDC master */
        Z63_HDMI_R(off, 0xa80, 0xa88) || off == 0xa9c ||
        /* 0x402B97BC's third table, the 0x402B9C80/0x402B9D0C block and
         * 0x402BA184's three words */
        Z63_HDMI_R(off, 0xb20, 0xbfc) ||
        /* DDC payload window */
        Z63_HDMI_R(off, 0xc00, 0xcfc);
}

bool z63_hdmi_phy_known(hwaddr off)      /* 0x15498000, 19 words */
{
    return Z63_HDMI_R(off, 0x000, 0x014) || Z63_HDMI_R(off, 0x020, 0x04c) ||
           off == 0x058;
}

bool z63_hdmi_tx_read_only(hwaddr off)
{
    return off == Z63_HDMI_ID ||
           Z63_HDMI_R(off, Z63_HDMI_VSTAT0, Z63_HDMI_VSTAT4) ||
           Z63_HDMI_R(off, Z63_HDMI_RO_A0, Z63_HDMI_RO_A4) ||
           off == Z63_HDMI_DDC_STAT;
}

bool z63_hdmi_phy_read_only(hwaddr off)
{
    return off == Z63_HDMI_PHY_RO_14 || off == Z63_HDMI_PHY_RO_20 ||
           off == Z63_HDMI_PHY_RO_24;
}

void z63_hdmi_ddc_start(Z63Hdmi *h, uint32_t cmd_word)
{
    uint32_t *tx = &h->regs[(Z63_HDMI_PAGE_TX * 0x1000) / 4];
    uint32_t cmd = cmd_word >> Z63_HDMI_DDC_CMD_SHIFT;

    switch (cmd) {
    case Z63_HDMI_DDC_CMD_READ:
    case Z63_HDMI_DDC_CMD_SEGRD:
        /* Nothing answered, so nothing came back. The window is cleared
         * rather than left holding the previous transfer's bytes: on a
         * failed EDID read 0x402B706C copies the window out regardless
         * (0x402C3848 runs on the recovery path too), and handing the
         * firmware a stale SCDC write buffer and calling it an EDID would
         * be worse than handing it zeros. Declared, not measured. */
        memset(&tx[Z63_HDMI_DDC_DATA / 4], 0, Z63_HDMI_DDC_DATA_LEN);
        break;

    case Z63_HDMI_DDC_CMD_WRITE:
        /* The payload is already in the window: 0x402B7284 fills it with
         * the walking-pointer loop at 0x402B72E8 before the command is
         * issued (0x402C3768 precedes 0x402C38F8). Nothing consumes it. */
        break;

    case Z63_HDMI_DDC_CMD_RECOV1:
    case Z63_HDMI_DDC_CMD_RECOV2:
        /* Bus recovery. What the hardware does is not established; the
         * model does nothing and reports the same failure, which is what
         * makes 0x402C392C give up (see Z63_HDMI_DDC_RESULT_NO_SINK). */
        break;

    default:
        z63_stop_write("HDMI-DDC-CMD",
                       Z63_HDMI_BASE + Z63_HDMI_PAGE_TX * 0x1000 +
                       Z63_HDMI_DDC_CMD, 4, cmd_word);
        return;
    }

    /* The go bit self-clears: 0x402B7010 treats [31:24] == 0 as idle. */
    tx[Z63_HDMI_DDC_CMD / 4] = cmd_word & 0x00ffffffu;

    /* State [7:0] = 0, i.e. not busy (0x402C38A0 tests == 1); result
     * [15:8] (0x402B7458 is UBFX #8,#8). */
    tx[Z63_HDMI_DDC_STAT / 4] =
        (uint32_t)Z63_HDMI_DDC_RESULT_NO_SINK << 8;

    /* The bit the ISR path turns into the completion event. Nothing in the
     * model clears it, because the only reader, 0x402BA2D8, is unreachable
     * in this build. */
    tx[Z63_HDMI_IRQ_A_STAT1 / 4] |= Z63_HDMI_IRQ_A1_DDC_DONE;
}

uint64_t z63_hdmi_tx_read(Z63Hdmi *h, hwaddr off, unsigned size)
{
    uint32_t *tx = &h->regs[(Z63_HDMI_PAGE_TX * 0x1000) / 4];

    if (!z63_hdmi_tx_known(off)) {
        z63_stop_read("HDMI-TX",
                      Z63_HDMI_BASE + Z63_HDMI_PAGE_TX * 0x1000 + off, size);
        return 0;
    }

    switch (off) {
    case Z63_HDMI_STAT_CTRL:
        /* Bits [4:0] are hardware status and are not stored; bit 3 is
         * cable presence. The rest reads back what the driver wrote. */
        return (tx[off / 4] & ~(uint32_t)Z63_HDMI_STAT_RO_MASK) |
               (h->hpd ? Z63_HDMI_STAT_HPD : 0);

    /* Six read-only registers whose contents are UNMEASURED. Each is read
     * by exactly one accessor and every one of those accessors has no
     * caller in the image, so nothing in this firmware can observe the
     * answer; 0 is a labelled stand-in, like the board's soc-revision, not
     * a measured value. Reader for each is in docs/hdmi-registers.md 5.5:
     * 0x000 -> 0x402B6D14 (packed id), 0x400..0x410 -> 0x402B7598,
     * 0x4A0/0x4A4 -> 0x402BAB5C (one 56-bit value). */
    case Z63_HDMI_ID:
    case Z63_HDMI_VSTAT0:
    case Z63_HDMI_VSTAT0 + 4:
    case Z63_HDMI_VSTAT0 + 8:
    case Z63_HDMI_VSTAT0 + 12:
    case Z63_HDMI_VSTAT4:
    case Z63_HDMI_RO_A0:
    case Z63_HDMI_RO_A4:
        return 0;

    default:
        /* Everything else reads back the last write. For the ~380
         * registers the driver touches with a read-modify-write that is
         * the only answer consistent with the instruction stream. A word
         * never written reads 0, which is NOT a measured reset value --
         * no reset value in this block was measured. */
        return tx[off / 4];
    }
}

void z63_hdmi_tx_write(Z63Hdmi *h, hwaddr off, uint64_t value,
                              unsigned size)
{
    uint32_t *tx = &h->regs[(Z63_HDMI_PAGE_TX * 0x1000) / 4];
    hwaddr abs = Z63_HDMI_BASE + Z63_HDMI_PAGE_TX * 0x1000 + off;
    uint32_t v = (uint32_t)value;
    uint32_t w1c;

    if (!z63_hdmi_tx_known(off)) {
        z63_stop_write("HDMI-TX", abs, size, value);
        return;
    }
    if (z63_hdmi_tx_read_only(off)) {
        z63_stop_write("HDMI-TX-RO", abs, size, value);
        return;
    }

    switch (off) {
    case Z63_HDMI_DDC_CMD:
        if (v >> Z63_HDMI_DDC_CMD_SHIFT) {
            z63_hdmi_ddc_start(h, v);
        } else {
            /* The firmware never writes a zero command byte; store it so a
             * readback is still truthful rather than stopping on a write
             * that asks the hardware to do nothing. */
            tx[off / 4] = v;
        }
        return;

    case Z63_HDMI_STAT_CTRL:
        /* Drop the hardware status bits. Every writer preserves them
         * (0x402B763C writes with mask 0xFFFF3CFF, 0x402B8D1C with
         * 0xFFFFBFFF, 0x402BA5C0 does |= 0x2000), so a read-modify-write would otherwise
         * store back whatever the read returned. */
        tx[off / 4] = v & ~(uint32_t)Z63_HDMI_STAT_RO_MASK;
        return;

    case Z63_HDMI_IRQ_B:
        w1c = Z63_HDMI_IRQ_B_W1C;
        break;
    case Z63_HDMI_IRQ_C_STAT:
        w1c = Z63_HDMI_IRQ_C_STAT_W1C;
        break;
    case Z63_HDMI_IRQ_C_EXT:
        w1c = Z63_HDMI_IRQ_C_EXT_W1C;
        break;
    case Z63_HDMI_IRQ_A_STAT0:
    case Z63_HDMI_IRQ_A_STAT1:
        w1c = 0xffffffffu;
        break;

    default:
        tx[off / 4] = v;
        return;
    }

    /* Write-1-to-clear over w1c, plain store elsewhere in the word. The
     * driver always arrives here through a read-modify-write, so the
     * non-w1c bits of `v` are the ones it just read back. */
    tx[off / 4] = (v & ~w1c) | (tx[off / 4] & w1c & ~v);
}

uint64_t z63_hdmi_page_read(Z63Hdmi *h, unsigned page, hwaddr off,
                                   unsigned size)
{
    const char *name = page == Z63_HDMI_PAGE_CFG ? "HDMI-CFG" : "HDMI-PHY";
    bool known = page == Z63_HDMI_PAGE_CFG ? z63_hdmi_cfg_known(off)
                                           : z63_hdmi_phy_known(off);

    if (!known) {
        z63_stop_read(name, Z63_HDMI_BASE + page * 0x1000 + off, size);
        return 0;
    }
    if (page == Z63_HDMI_PAGE_PHY && z63_hdmi_phy_read_only(off)) {
        /* UNMEASURED, labelled stand-in, exactly as in z63_hdmi_tx_read():
         * read by 0x402BADF0 / 0x402BAF28 / 0x402BAF5C, none of which has a
         * caller anywhere in the image. */
        return 0;
    }
    return h->regs[(page * 0x1000 + off) / 4];
}

void z63_hdmi_page_write(Z63Hdmi *h, unsigned page, hwaddr off,
                                uint64_t value, unsigned size)
{
    const char *name = page == Z63_HDMI_PAGE_CFG ? "HDMI-CFG" : "HDMI-PHY";
    hwaddr abs = Z63_HDMI_BASE + page * 0x1000 + off;
    bool known = page == Z63_HDMI_PAGE_CFG ? z63_hdmi_cfg_known(off)
                                           : z63_hdmi_phy_known(off);

    if (!known) {
        z63_stop_write(name, abs, size, value);
        return;
    }
    if (page == Z63_HDMI_PAGE_PHY && z63_hdmi_phy_read_only(off)) {
        z63_stop_write("HDMI-PHY-RO", abs, size, value);
        return;
    }
    h->regs[(page * 0x1000 + off) / 4] = (uint32_t)value;
}

uint64_t z63_hdmi_read(void *opaque, hwaddr addr, unsigned size)
{
    Z63Hdmi *h = opaque;
    unsigned page;
    hwaddr off;

    if (size != 4 || (addr & 3) || addr >= Z63_HDMI_SIZE) {
        z63_stop_read("HDMI", Z63_HDMI_BASE + addr, size);
        return 0;
    }
    page = addr >> 12;
    off = addr & 0xfff;

    if (page == Z63_HDMI_PAGE_TX) {
        return z63_hdmi_tx_read(h, off, size);
    }
    return z63_hdmi_page_read(h, page, off, size);
}

void z63_hdmi_write(void *opaque, hwaddr addr, uint64_t value,
                           unsigned size)
{
    Z63Hdmi *h = opaque;
    unsigned page;
    hwaddr off;

    if (size != 4 || (addr & 3) || addr >= Z63_HDMI_SIZE) {
        z63_stop_write("HDMI", Z63_HDMI_BASE + addr, size, value);
        return;
    }
    page = addr >> 12;
    off = addr & 0xfff;

    if (page == Z63_HDMI_PAGE_TX) {
        z63_hdmi_tx_write(h, off, value, size);
        return;
    }
    z63_hdmi_page_write(h, page, off, value, size);
}

void z63_hdmi_reset(Z63Hdmi *h)
{
    memset(h->regs, 0, sizeof(h->regs));
    h->hpd = false;
}

void z63_hdmi_init(Object *owner, MemoryRegion *sysmem, Z63Hdmi *h)
{
    z63_hdmi_reset(h);

    /* One region over all three pages, so that an address in a page's
     * unenumerated space still reaches this model and stops with the block
     * name rather than landing in the board's unassigned pool. */
    memory_region_init_io(&h->mr, owner, &z63_hdmi_ops, h,
                          "z63-hdmi", Z63_HDMI_SIZE);
    memory_region_add_subregion(sysmem, Z63_HDMI_BASE, &h->mr);
}
