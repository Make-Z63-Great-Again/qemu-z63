// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"

bool z63_regwindow_has(Z63RegWindow *w, hwaddr addr, unsigned size)
{
    hwaddr off = w->stride ? addr % w->stride : addr;

    if (size != 4 || (addr & 3) || addr >= w->size) {
        return false;
    }
    return w->dense || test_bit(off / 4, w->modelled);
}

uint64_t z63_regwindow_read(void *opaque, hwaddr addr, unsigned size)
{
    Z63RegWindow *w = opaque;
    uint64_t value;

    if (z63_front_read(w->base + addr, size, &value)) {
        return value;
    }
    if (!z63_regwindow_has(w, addr, size)) {
        z63_stop_read(w->name, w->base + addr, size);
        return 0;
    }
    return w->words[addr / 4];
}

void z63_regwindow_write(void *opaque, hwaddr addr, uint64_t value,
                                unsigned size)
{
    Z63RegWindow *w = opaque;
    bool taken = z63_front_write(w->base + addr, value, size);

    if (!z63_regwindow_has(w, addr, size)) {
        if (!taken) {
            z63_stop_write(w->name, w->base + addr, size, value);
        }
        return;
    }
    w->words[addr / 4] = value;
    if (w->write_hook) {
        w->write_hook(w->write_hook_opaque, addr, value);
    }
}

void z63_regwindow_init_ops(Object *owner, MemoryRegion *sysmem,
                                   Z63RegWindow *w, const char *name,
                                   hwaddr base, unsigned size,
                                   unsigned stride,
                                   const uint16_t *offsets, size_t n,
                                   const MemoryRegionOps *ops)
{
    unsigned span = stride ? stride : size;

    w->name = name;
    w->base = base;
    w->size = size;
    w->stride = stride;
    w->words = g_new0(uint32_t, size / 4);
    w->modelled = bitmap_new(span / 4);

    for (size_t i = 0; i < n; i++) {
        assert(offsets[i] < span && !(offsets[i] & 3));
        set_bit(offsets[i] / 4, w->modelled);
    }
    memory_region_init_io(&w->mr, owner, ops, w, name, size);
    memory_region_add_subregion(sysmem, base, &w->mr);
}

void z63_regwindow_init_strided(Object *owner, MemoryRegion *sysmem,
                                       Z63RegWindow *w, const char *name,
                                       hwaddr base, unsigned size,
                                       unsigned stride,
                                       const uint16_t *offsets, size_t n)
{
    z63_regwindow_init_ops(owner, sysmem, w, name, base, size, stride,
                           offsets, n, &z63_regwindow_ops);
}

void z63_regwindow_init(Object *owner, MemoryRegion *sysmem,
                               Z63RegWindow *w, const char *name,
                               hwaddr base, unsigned size,
                               const uint16_t *offsets, size_t n)
{
    z63_regwindow_init_strided(owner, sysmem, w, name, base, size, 0,
                               offsets, n);
}
