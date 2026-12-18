// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"

bool z63_xdmac_backed(hwaddr pa, uint64_t len)
{
    MemoryRegionSection sec = memory_region_find(get_system_memory(), pa, len);
    bool ok = sec.mr && int128_get64(sec.size) == len &&
              (memory_region_is_ram(sec.mr) || memory_region_is_romd(sec.mr));

    if (sec.mr) {
        memory_region_unref(sec.mr);
    }
    return ok;
}

bool z63_xdmac_addr(Z63XdmacCtrl *c, uint32_t bus, uint64_t len,
                           bool write, hwaddr *pa)
{
    if (bus < 0x40000000) {
        /* Physical -- but a device here would be a device feeding DMA,
         * which no model in this board does, so only memory passes. */
        *pa = bus;
        return z63_xdmac_backed(bus, len);
    }
    if (z63_noc_translate(c->noc, c->noc_group, write, bus, len, pa) &&
        z63_xdmac_backed(*pa, len)) {
        return true;
    }
    if (!write && (uint64_t)bus + len <= 0x48000000) {
        *pa = bus;                              /* the image window */
        return true;
    }
    return false;
}

bool z63_xdmac_channel(Z63XdmacCtrl *c, hwaddr off, unsigned *chan,
                              unsigned *reg)
{
    if (off < c->ch_base) {
        return false;
    }
    off -= c->ch_base;
    if (off / Z63_XDMAC_CH_STRIDE >= Z63_XDMAC_CHANS) {
        return false;
    }
    *chan = off / Z63_XDMAC_CH_STRIDE;
    *reg = off % Z63_XDMAC_CH_STRIDE;
    return true;
}

void z63_xdmac_update_irq(Z63XdmacCtrl *c, unsigned chan)
{
    uint32_t *r = c->words + (c->ch_base +
                              chan * Z63_XDMAC_CH_STRIDE) / 4;

    if (c->irq[chan]) {
        z63_set_irq(c->irq[chan], (r[Z63_XDMAC_R_STATUS / 4] & Z63_XDMAC_CAUSE)
                    != 0, c->name);
    }
}

void z63_xdmac_run(Z63XdmacCtrl *c, unsigned chan)
{
    uint32_t *r = c->words + (c->ch_base +
                              chan * Z63_XDMAC_CH_STRIDE) / 4;
    uint64_t len = (uint64_t)r[Z63_XDMAC_R_LEN / 4] + 1;
    uint32_t sbus = r[Z63_XDMAC_R_SRC / 4];
    uint32_t dbus = r[Z63_XDMAC_R_DST / 4];
    hwaddr src, dst;

    if (len > Z63_XDMAC_MAX) {
        z63_stop_write("XDMAC (transfer length)", c->base +
                       c->ch_base + chan * Z63_XDMAC_CH_STRIDE,
                       4, len - 1);
        return;
    }
    uint32_t scfg = r[Z63_XDMAC_R_SCFG / 4], dcfg = r[Z63_XDMAC_R_DCFG / 4];
    unsigned unit = 1u << ((scfg >> 16) & 3);
    bool fill = scfg & Z63_XDMAC_FIXED;

    src = sbus;                     /* a fill reads its slot in place */

    if ((dcfg & Z63_XDMAC_FIXED) ||
        (fill && !(sbus >= Z63_XDMAC_FILL_SLOTS &&
                   sbus + unit <= Z63_XDMAC_FILL_SLOTS + 8 * 8))) {
        error_report("Z63_XDMAC: %s channel %u: fixed address (source 0x%08x "
                     "cfg 0x%x, destination cfg 0x%x) outside the memset "
                     "path this model knows", c->name, chan, sbus, scfg, dcfg);
        z63_stop_write("XDMAC (address mode)", c->base + c->ch_base +
                       chan * Z63_XDMAC_CH_STRIDE + Z63_XDMAC_R_CTRL, 4,
                       r[Z63_XDMAC_R_CTRL / 4]);
        return;
    }
    if ((!fill && !z63_xdmac_addr(c, sbus, len, false, &src)) ||
        !z63_xdmac_addr(c, dbus, len, true, &dst)) {
        error_report("Z63_XDMAC: %s channel %u: %" PRIu64 " bytes 0x%08x -> "
                     "0x%08x, an address no NoC window of group %u resolves",
                     c->name, chan, len, sbus, dbus, c->noc_group);
        z63_stop_write("XDMAC (bus address)", c->base + c->ch_base +
                       chan * Z63_XDMAC_CH_STRIDE + Z63_XDMAC_R_CTRL, 4,
                       r[Z63_XDMAC_R_CTRL / 4]);
        return;
    }
    if (!c->reported[chan]) {
        c->reported[chan] = true;
        error_report("Z63_XDMAC: %s channel %u first transfer, %" PRIu64
                     " bytes bus 0x%08x -> 0x%08x = 0x%09" PRIx64 " -> 0x%09"
                     PRIx64 " (SPI %u). Synchronous; see nikon-z63-xdmac.h.",
                     c->name, chan, len, sbus, dbus, (uint64_t)src,
                     (uint64_t)dst, c->first_intid + chan);
    }
    {
        g_autofree uint8_t *buf = g_malloc(len);

        if (fill) {
            uint8_t pat[8];

            /* The slot is this window's own storage, so read it there. */
            address_space_read(&address_space_memory, sbus,
                               MEMTXATTRS_UNSPECIFIED, pat, unit);
            for (uint64_t i = 0; i < len; i++) {
                buf[i] = pat[i % unit];     /* a short tail is truncated */
            }
        } else {
            cpu_physical_memory_read(src, buf, len);
        }
        cpu_physical_memory_write(dst, buf, len);
    }
    r[Z63_XDMAC_R_LEN / 4] = 0;           /* the handler reads the remainder */
    r[Z63_XDMAC_R_STATUS / 4] |= 1;
    z63_xdmac_update_irq(c, chan);
}

uint64_t z63_xdmac_read(void *opaque, hwaddr off, unsigned size)
{
    Z63XdmacCtrl *c = opaque;

    if (size != 4 || (off & 3) || off >= c->size) {
        z63_stop_read(c->name, c->base + off, size);
        return 0;
    }
    return c->words[off / 4];
}

void z63_xdmac_write(void *opaque, hwaddr off, uint64_t value,
                            unsigned size)
{
    Z63XdmacCtrl *c = opaque;
    unsigned chan, reg;
    uint32_t prev;

    if (size != 4 || (off & 3) || off >= c->size) {
        z63_stop_write(c->name, c->base + off, size, value);
        return;
    }
    prev = c->words[off / 4];
    c->words[off / 4] = value;

    if (!z63_xdmac_channel(c, off, &chan, &reg)) {
        return;
    }
    if (reg == Z63_XDMAC_R_CTRL &&
        (value & Z63_XDMAC_RUN) && !(prev & Z63_XDMAC_RUN)) {
        z63_xdmac_run(c, chan);
    } else if (reg == Z63_XDMAC_R_STATUS) {
        z63_xdmac_update_irq(c, chan);
    }
}

void z63_xdmac_init(Object *owner, MemoryRegion *sysmem, DeviceState *gic,
                           Z63XdmacCtrl *c, const char *name, hwaddr base,
                           unsigned size, unsigned ch_base,
                           unsigned first_intid, uint32_t *words,
                           Z63Noc *noc, unsigned noc_group)
{
    c->noc = noc;
    c->noc_group = noc_group;
    c->name = name;
    c->base = base;
    c->size = size;
    c->ch_base = ch_base;
    c->first_intid = first_intid;
    c->words = words;
    for (unsigned ch = 0; ch < Z63_XDMAC_CHANS; ch++) {
        c->irq[ch] = qdev_get_gpio_in(gic, first_intid + ch);
    }
    memory_region_init_io(&c->mr, owner, &z63_xdmac_ops, c, name, size);
    memory_region_add_subregion(sysmem, base, &c->mr);
}
