// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"

bool z63_dwc3_offset_known(hwaddr off)
{
    if (off >= Z63_DWC3_DEP_BASE && off < Z63_DWC3_DEP_END) {
        return true; /* 16 x {PAR2, PAR1, PAR0, DEPCMD} */
    }
    switch (off) {
    case Z63_DWC3_GCTL:
    case Z63_DWC3_GUCTL1:
    case Z63_DWC3_GUCTL:
    case Z63_DWC3_GUSB2PHYCFG:
    case Z63_DWC3_GUSB3PIPECTL:
    case Z63_DWC3_GEVNTADRLO:
    case Z63_DWC3_GEVNTADRHI:
    case Z63_DWC3_GEVNTSIZ:
    case Z63_DWC3_GEVNTCOUNT:
    case Z63_DWC3_DCFG:
    case Z63_DWC3_DCTL:
    case Z63_DWC3_DEVTEN:
    case Z63_DWC3_DSTS:
    case Z63_DWC3_DGCMDPAR:
    case Z63_DWC3_DGCMD:
    case Z63_DWC3_DALEPENA:
        return true;
    default:
        return false;
    }
}

bool z63_exs_offset_known(hwaddr off)
{
    if (off & 3) {
        return false;
    }
    if (off <= 0x04C) {                      /* idx  0..19 */
        return true;
    }
    if (off == 0x080 || off == 0x084) {      /* idx 20,21  */
        return true;
    }
    if (off == 0x100) {                      /* idx 22     */
        return true;
    }
    if (off >= 0x300 && off <= 0x32C) {      /* idx 23..34 */
        return true;
    }
    if (off == 0x400) {                      /* idx 35     */
        return true;
    }
    if (off >= 0x500 && off <= 0x518) {      /* idx 36..42 */
        return true;
    }
    if (off >= 0x600 && off <= 0x618) {      /* idx 43..49 */
        return true;
    }
    if (off >= 0x700 && off <= 0x70C) {      /* idx 50..53 */
        return true;
    }
    if (off >= 0x800 && off <= 0x80C) {      /* idx 54..57 */
        return true;
    }
    if (off >= Z63_EXS_IRQ_FIRST && off <= Z63_EXS_IRQ_LAST) {
        return true;                         /* idx 58..67 */
    }
    return false;
}

bool z63_usb_phy_offset_known(hwaddr off)
{
    switch (off) {
    case Z63_USB_PHY_CTRL:
    case Z63_USB_PHY_T18:
    case Z63_USB_PHY_T20:
    case Z63_USB_PHY_T28:
    case Z63_USB_PHY_T38:
        return true;
    default:
        return false;
    }
}

bool z63_usb_assist_offset_known(hwaddr off)
{
    switch (off) {
    case Z63_USB_ASSIST_IE:
    case Z63_USB_ASSIST_IS:
    case Z63_USB_ASSIST_CTRL:
    case Z63_USB_ASSIST_MODE:
    case Z63_USB_ASSIST_DIV:
    case Z63_USB_ASSIST_T40:
        return true;
    default:
        return false;
    }
}

uint64_t z63_exs_read(void *opaque, hwaddr off, unsigned size)
{
    Z63Usb *u = opaque;

    if (size != 4 || (off & 3) || off >= Z63_EXS_SIZE ||
        !z63_exs_offset_known(off)) {
        z63_stop_read("EXS", Z63_EXS_BASE + off, size);
        return 0;
    }

    if (off >= Z63_EXS_IRQ_FIRST && off <= Z63_EXS_IRQ_LAST) {
        /* The ten interrupt-status registers. sub_402BB248 (0x402BB248) is
         * the block's ISR: for each of ten channels it reads
         * 0x17A01000 + 4i, masks bits [1:0] (ANDS at 0x402BB280), writes
         * the word back (0x402BB288) and, if the masked value is non-zero,
         * calls the handler at BSS 0xA02DBF9F0[i].
         *
         * 0 means "no channel pending", which is true: this model raises no
         * interrupt and produces no source. The ISR therefore walks all ten
         * channels and dispatches nothing. */
        return 0;
    }

    if (off == Z63_EXS_SD_DETECT) {
        /* Bit 0 is the SD slot's card-detect input, active low. The card
         * service polls each slot every 50 ms (sub_40327600 ->
         * sub_403276E8); the SD slot's sample is sub_4028DB44, which reads
         * index 3 of the offset table (this word) and stores ~value & 1
         * (MVN / AND #1 at 0x4028db78 / 0x4028db88) as "card present". Its
         * only other user is sub_4028D24C's set-up, a read-modify-write
         * (& 0xfefcfcff | 0x01010200) that carries bit 0 through. As
         * storage the bit read 0 -- a card -- and the camera, finding no
         * card behind the host (nikon-z63-storage.h answers an empty
         * slot), said "This memory card cannot be accessed": the open
         * (sub_402E7878 -> sub_4028DBD0) fails, mount state 2, [Err].
         *
         * DECLARED CHOICE: the slot is empty, the same configuration
         * nikon-z63-storage.h's Present State declares; bit 0 reads 1
         * whatever was written. The CFexpress slot needs nothing: its
         * detect (sub_4028C1CC, index 2 * port + 13 = +0x044, bit 1,
         * active high -- inferred to be detect rather than link because
         * sub_4028C6B0 tests it before powering the card) reads 0. */
        return u->exs_regs[off / 4] | 1;
    }

    if (off == Z63_EXS_PCIE2_STATUS && u->cfexpress) {
        /* PCIe port 2, the CFexpress slot: bit 1 is both the slot's detect
         * (sub_4028C1CC, index 2 * port + 13, tested by sub_4028C6B0 before
         * it powers the card) and the link-usable test of the port's
         * accessors (sub_40289B30). With a card attached, DECLARED: the
         * card is there and its link is up -- ../z9-qemu answers the same
         * word 2 (pcie-link-diagnostic-mask), and its wrapper input then
         * reports the trained link (+0xb4 = 0x11) once an endpoint sits on
         * the port's bus.
         *
         * While cfexpress-card is off the bit reads 0, which is the one
         * thing a photographer does that this slot can report: the card
         * taken out. The camera's own card-detect service polls this every
         * 50 ms, needs the sample to hold for two polls, and then runs its
         * remove path -- the volume goes away and the firmware posts its
         * own card-out event. Putting it back reports an insert the same
         * way. Nothing else of the port is touched: the endpoint and its
         * link stay as they are, so a card the firmware re-powers answers
         * again. */
        if (u->cfexpress_card_out) {
            return u->exs_regs[off / 4] & ~2u;
        }
        return u->exs_regs[off / 4] | 2;
    }

    /* Everything else is read-modify-written by its users -- the USB clock
     * and reset gates at 0x500/0x504 (sub_40C7160C 0x40C7160C,
     * sub_40C719E4, sub_40C715A8) and 0x600/0x604 (sub_40C71494), and the
     * PCIe driver's link-status words at 0x034/0x03C/0x044/0x04C
     * (sub_40289B30). Returning the last write is the only answer that
     * does not invent hardware state.
     *
     * Consequence worth knowing: 0x034 and friends read 0, so
     * sub_40289B30's bit-1 test fails and the PCIe accessors return error
     * code 2, "link not usable". With no PCIe device attached that is the
     * truthful answer, but it is a consequence of the zero reset, not a
     * measured one. */
    return u->exs_regs[off / 4];
}

void z63_exs_write(void *opaque, hwaddr off, uint64_t value,
                          unsigned size)
{
    Z63Usb *u = opaque;

    if (size != 4 || (off & 3) || off >= Z63_EXS_SIZE ||
        !z63_exs_offset_known(off)) {
        z63_stop_write("EXS", Z63_EXS_BASE + off, size, value);
        return;
    }

    if (off >= Z63_EXS_IRQ_FIRST && off <= Z63_EXS_IRQ_LAST) {
        /* Write-1-to-clear against a status that is always 0. Accepted and
         * discarded; the ISR's read-modify-write at 0x402BB278..0x402BB288
         * is then a no-op, which is what it is on real hardware when the
         * channel was idle. */
        return;
    }

    u->exs_regs[off / 4] = (uint32_t)value;
}

uint64_t z63_usb_phy_read(void *opaque, hwaddr off, unsigned size)
{
    Z63UsbWin *w = opaque;

    if (size != 4 || (off & 3) || off >= w->size ||
        !z63_usb_phy_offset_known(off)) {
        z63_stop_read(w->name, w->base + off, size);
        return 0;
    }
    return w->words[off / 4];
}

void z63_usb_phy_write(void *opaque, hwaddr off, uint64_t value,
                              unsigned size)
{
    Z63UsbWin *w = opaque;

    if (size != 4 || (off & 3) || off >= w->size ||
        !z63_usb_phy_offset_known(off)) {
        z63_stop_write(w->name, w->base + off, size, value);
        return;
    }
    w->words[off / 4] = (uint32_t)value;
}

uint64_t z63_usb_assist_read(void *opaque, hwaddr off, unsigned size)
{
    Z63Usb *u = opaque;

    if (size != 4 || (off & 3) || off >= Z63_USB_ASSIST_SIZE ||
        !z63_usb_assist_offset_known(off)) {
        z63_stop_read("USB-ASSIST", Z63_USB_ASSIST_BASE + off, size);
        return 0;
    }

    if (off == Z63_USB_ASSIST_IS) {
        /* Write-1-to-clear status, two sources, raised by the arming
         * write below. */
        return u->assist_is;
    }

    /* +0x010 and +0x014 are read to be modified (0x40C71728, 0x40C7177C);
     * +0x004 likewise (0x40C71750). +0x024 and +0x040 are never read. */
    return u->assist_regs[off / 4];
}

void z63_usb_assist_write(void *opaque, hwaddr off, uint64_t value,
                                 unsigned size)
{
    Z63Usb *u = opaque;
    hwaddr abs = Z63_USB_ASSIST_BASE + off;

    if (size != 4 || (off & 3) || off >= Z63_USB_ASSIST_SIZE ||
        !z63_usb_assist_offset_known(off)) {
        z63_stop_write("USB-ASSIST", abs, size, value);
        return;
    }

    if (off == Z63_USB_ASSIST_IS) {
        u->assist_is &= ~(uint32_t)value;
        qemu_set_irq(u->assist_irq,
                     u->assist_is & u->assist_regs[Z63_USB_ASSIST_IE / 4]);
        return;
    }
    u->assist_regs[off / 4] = (uint32_t)value;
    if (off == Z63_USB_ASSIST_MODE && (value & 0x1f)) {
        /* The arming write (0x40C71788, mode 0x11 or 0x15), after which
         * sub_40C716E4 waits, unbounded, for its ISR's flag 0xa02e7b078.
         * The ISR (sub_40C6A32C -> sub_40C717B4, INTID 141 = SPI 109,
         * installed at 0x40C6A30C and 0x40C6BFC4) only acknowledges both
         * sources (+0x008 |= 3) and sets the flag. DECLARED: the block
         * answers its arming at once with source 0, which is all the
         * firmware distinguishes. */
        u->assist_is |= 1;
        qemu_set_irq(u->assist_irq,
                     u->assist_is & u->assist_regs[Z63_USB_ASSIST_IE / 4]);
    }
}

void z63_usb_reset(Z63Usb *u)
{
    unsigned i;

    z63_dwc3_reset(u->ctl);
    memset(u->exs_regs, 0, sizeof(u->exs_regs));
    memset(u->assist_regs, 0, sizeof(u->assist_regs));
    for (i = 0; i < Z63_USB_PHY_INST; i++) {
        memset(u->phy_regs[i], 0, sizeof(u->phy_regs[i]));
    }
}

void z63_usb_init(Object *owner, MemoryRegion *sysmem, Z63Usb *u)
{
    static const char *const phy_names[Z63_USB_PHY_INST] = {
        "USB-PHY0", "USB-PHY1",
    };
    static const uint64_t phy_bases[Z63_USB_PHY_INST] = {
        Z63_USB_PHY0_BASE, Z63_USB_PHY1_BASE,
    };
    unsigned i;

    u->ctl = g_new0(Z63Dwc3, 1);
    z63_usb_reset(u);

    /* 0x17880000..0x1788ffff, one region, so that an offset the driver has
     * never named still reaches this model and stops with the block name
     * rather than landing in the unassigned pool. */
    memory_region_init_io(&u->ctl->iomem, owner, &z63_dwc3_dev_ops, u->ctl,
                          "z63-usb-dwc3", Z63_DWC3_SIZE);
    memory_region_add_subregion(sysmem, Z63_DWC3_BASE, &u->ctl->iomem);

    /* 0x17a00000..0x17a01fff. Shared with the PCIe driver -- see the
     * comment on Z63_EXS_BASE. */
    memory_region_init_io(&u->exs, owner, &z63_exs_ops, u,
                          "z63-usb-exs", Z63_EXS_SIZE);
    memory_region_add_subregion(sysmem, Z63_EXS_BASE, &u->exs);

    /* The two PHY glue windows. One subregion each, so the stop message
     * names the port. */
    for (i = 0; i < Z63_USB_PHY_INST; i++) {
        u->phy[i].name = phy_names[i];
        u->phy[i].base = phy_bases[i];
        u->phy[i].size = Z63_USB_PHY_SIZE;
        u->phy[i].words = u->phy_regs[i];
        memory_region_init_io(&u->phy[i].region, owner, &z63_usb_phy_ops,
                              &u->phy[i], u->phy[i].name, u->phy[i].size);
        memory_region_add_subregion(sysmem, u->phy[i].base,
                                    &u->phy[i].region);
    }

    /* 0x17a40000..0x17a40fff. */
    memory_region_init_io(&u->assist, owner, &z63_usb_assist_ops, u,
                          "z63-usb-assist", Z63_USB_ASSIST_SIZE);
    memory_region_add_subregion(sysmem, Z63_USB_ASSIST_BASE, &u->assist);
}
