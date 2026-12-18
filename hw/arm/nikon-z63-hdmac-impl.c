// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"

uint32_t *z63_hdmac_ch(Z63Hdmac *h, unsigned c)
{
    return &h->words[((c / 8) * 0x10000 + 0x100 + (c % 8) * 0x20) / 4];
}

bool z63_hdmac_reg(hwaddr addr, unsigned *c, unsigned *word)
{
    unsigned off = addr & 0xffff;

    if (addr >= Z63_HDMAC_SIZE || off < 0x100 || off >= 0x200) {
        return false;
    }
    *c = (addr >> 16) * 8 + (off - 0x100) / 0x20;
    *word = (off & 0x1f) / 4;
    return true;
}

void z63_hdmac_irq(Z63Hdmac *h, unsigned c)
{
    uint32_t b = z63_hdmac_ch(h, c)[1];

    qemu_set_irq(h->irq[c], (b & Z63_HDMAC_B_CI) &&
                            ((b & Z63_HDMAC_B_SS) >> 16) == 5);
}

void z63_hdmac_progress(Z63Hdmac *h, unsigned c, unsigned remaining)
{
    uint32_t *r = z63_hdmac_ch(h, c);

    r[0] = (r[0] & ~0xffffu) | ((remaining - 1) & 0xffff);
    if (!remaining) {
        r[0] &= ~Z63_HDMAC_A_EB;
        r[1] = (r[1] & ~Z63_HDMAC_B_SS) | (5u << 16);
    }
    z63_hdmac_irq(h, c);
}

bool z63_hdmac_bus(Z63Hdmac *h, uint32_t bus, uint64_t len, bool write,
                          hwaddr *pa)
{
    return z63_noc_translate(h->noc, Z63_HDMAC_NOC_GROUP, write, bus, len, pa) &&
           *pa >= Z63_DRAM_BASE && *pa + len <= Z63_DRAM_BASE + Z63_DRAM_SIZE;
}

const char *z63_hdmac_pair(Z63Hdmac *h, uint32_t fifo, unsigned *tx,
                                  unsigned *rx, unsigned *units,
                                  hwaddr *src, hwaddr *dst)
{
    int t = -1, r = -1;
    uint32_t *a, *b;

    for (unsigned c = 0; c < Z63_HDMAC_CHANS; c++) {
        uint32_t *w = z63_hdmac_ch(h, c);

        if (!(w[0] & Z63_HDMAC_A_EB)) {
            continue;
        }
        if (w[6] == fifo) {
            if (t >= 0) {
                return "two armed channels write the TX FIFO";
            }
            t = c;
        }
        if (w[4] == fifo + 4) {
            if (r >= 0) {
                return "two armed channels read the RX FIFO";
            }
            r = c;
        }
    }
    if (t < 0 || r < 0) {
        return "no armed TX/RX channel pair on the FIFOs";
    }
    a = z63_hdmac_ch(h, t);
    b = z63_hdmac_ch(h, r);
    if ((a[0] & 0x40ff0000) || (b[0] & 0x40ff0000) ||
        (a[1] & ~0x001f0000u) != 0x25000000 ||
        (b[1] & ~0x001f0000u) != 0x26000000 ||
        (a[2] & ~0x404u) || (b[2] & ~0x404u) || a[3] || b[3] ||
        (a[0] & 0xffff) != (b[0] & 0xffff) ||
        !(h->words[(t / 8) * 0x10000 / 4] & 0x80000000u) ||
        !(h->words[(r / 8) * 0x10000 / 4] & 0x80000000u)) {
        return "a channel pair outside the one shape modelled";
    }
    *units = (a[0] & 0xffff) + 1;
    if (!z63_hdmac_bus(h, a[4], *units * 2, false, src) ||
        !z63_hdmac_bus(h, b[6], *units * 2, true, dst)) {
        static char why[96];

        snprintf(why, sizeof(why), "a buffer NoC group 0 does not put in "
                 "DRAM (source bus 0x%08x, destination bus 0x%08x)", a[4],
                 b[6]);
        return why;
    }
    *tx = t;
    *rx = r;
    return NULL;
}

uint64_t z63_hdmac_read(void *opaque, hwaddr addr, unsigned size)
{
    Z63Hdmac *h = opaque;

    if (size != 4 || (addr & 3)) {
        z63_stop_read("HDMAC", Z63_HDMAC_BASE + addr, size);
        return 0;
    }
    return h->words[addr / 4];
}

void z63_hdmac_write(void *opaque, hwaddr addr, uint64_t value,
                            unsigned size)
{
    Z63Hdmac *h = opaque;
    unsigned c, word;

    if (size != 4 || (addr & 3)) {
        z63_stop_write("HDMAC", Z63_HDMAC_BASE + addr, size, value);
        return;
    }
    if (z63_hdmac_reg(addr, &c, &word) && word == 1) {
        /* Stop status is the device's: a write can only clear it. */
        value = (value & ~Z63_HDMAC_B_SS) |
                (h->words[addr / 4] & value & Z63_HDMAC_B_SS);
    }
    h->words[addr / 4] = value;
    if (z63_hdmac_reg(addr, &c, &word) && word <= 1) {
        z63_hdmac_irq(h, c);
    }
}

void z63_hdmac_init(Object *owner, MemoryRegion *sysmem,
                           DeviceState *gic, Z63Hdmac *h, uint32_t *words,
                           Z63Noc *noc)
{
    h->words = words;
    h->noc = noc;
    for (unsigned c = 0; c < Z63_HDMAC_CHANS; c++) {
        h->irq[c] = qdev_get_gpio_in(gic, Z63_GIC_SPI(Z63_SPI_HDMAC0_0 + c));
    }
    memory_region_init_io(&h->mr, owner, &z63_hdmac_ops, h, "HDMAC",
                          Z63_HDMAC_SIZE);
    memory_region_add_subregion(sysmem, Z63_HDMAC_BASE, &h->mr);
}
