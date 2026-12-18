// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"

void z63_extint_update(Z63ExtInt *e, unsigned bank)
{
    for (unsigned bit = 0; bit < 32; bit++) {
        unsigned line = bank * Z63_EXTINT_PER_BANK + bit;
        uint32_t m = 1u << bit;

        if (bit >= Z63_EXTINT_PER_BANK || line >= Z63_EXTINT_LINES) {
            continue;
        }
        if ((e->configured[bank] & m) && !(e->edge[bank] & m) &&
            !!(e->level[bank] & m) == !!(e->polarity[bank] & m)) {
            e->pending[bank] |= m;      /* level-triggered, still asserted */
        }
        qemu_set_irq(e->irq[line], (e->pending[bank] & ~e->mask[bank] & m) != 0);
    }
}

void z63_extint_set(Z63ExtInt *e, unsigned line, bool level)
{
    unsigned bank = line / Z63_EXTINT_PER_BANK;
    uint32_t m = 1u << (line % Z63_EXTINT_PER_BANK);
    bool was = e->level[bank] & m;

    if (was == level) {
        return;
    }
    e->level[bank] = level ? (e->level[bank] | m) : (e->level[bank] & ~m);
    if ((e->configured[bank] & m) && (e->edge[bank] & m) &&
        level == !!(e->polarity[bank] & m)) {
        e->pending[bank] |= m;          /* the edge the line waits for */
    }
    z63_extint_update(e, bank);
}

uint64_t z63_extint_read(void *opaque, hwaddr addr, unsigned size)
{
    Z63ExtIntBank *w = opaque;
    Z63ExtInt *e = w->e;
    unsigned bank = w->bank;

    switch (addr) {
    case 0x00: return e->mask[bank];
    case 0x04: return e->r04[bank];
    case 0x08: return e->pending[bank];
    case 0x0c: return e->r0c[bank];
    case 0x10: return 0;
    case 0x14: return e->polarity[bank];
    case 0x18: return e->edge[bank];
    }
    z63_stop_read("EXTINT", Z63_EXTINT_BASE + bank * 0x1000 + addr, size);
    return 0;
}

void z63_extint_write(void *opaque, hwaddr addr, uint64_t value,
                             unsigned size)
{
    Z63ExtIntBank *w = opaque;
    Z63ExtInt *e = w->e;
    unsigned bank = w->bank;

    switch (addr) {
    case 0x00: e->mask[bank] = value; break;
    case 0x04: e->r04[bank] = value; break;
    case 0x0c: e->r0c[bank] = value; break;
    case 0x10:
        e->pending[bank] &= ~(uint32_t)value;
        break;
    case 0x14:
        e->configured[bank] |= e->polarity[bank] ^ (uint32_t)value;
        e->polarity[bank] = value;
        break;
    case 0x18:
        e->configured[bank] |= e->edge[bank] ^ (uint32_t)value;
        e->edge[bank] = value;
        break;
    default:
        z63_stop_write("EXTINT", Z63_EXTINT_BASE + bank * 0x1000 + addr,
                       size, value);
        return;
    }
    z63_extint_update(e, bank);
}

void z63_extint_init(Object *owner, MemoryRegion *sysmem,
                            DeviceState *gic, Z63ExtInt *e)
{
    for (unsigned line = 0; line < Z63_EXTINT_LINES; line++) {
        e->irq[line] = qdev_get_gpio_in(gic,
                                        Z63_GIC_SPI(Z63_SPI_EXT_INT_0 + line));
    }
    for (unsigned bank = 0; bank < Z63_EXTINT_BANKS; bank++) {
        Z63ExtIntBank *w = &e->win[bank];

        w->e = e;
        w->bank = bank;
        memory_region_init_io(&w->mr, owner, &z63_extint_ops, w,
                              bank ? "EXTINT1" : "EXTINT0", Z63_EXTINT_SPAN);
        memory_region_add_subregion_overlap(sysmem,
                                            Z63_EXTINT_BASE + bank * 0x1000,
                                            &w->mr, 1);
    }
}
