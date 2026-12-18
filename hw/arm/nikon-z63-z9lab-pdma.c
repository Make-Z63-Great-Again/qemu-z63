// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


void pdma_irq_update(NikonZ9State *s, unsigned ch)
{
    uint32_t cb = s->peripheral24[ch][1];
    /* Native 41f81850 maps SS=5 to success; native ISR clears SS with RMW.
     * Milbeaut HDMAC primary driver confirms CI bit19 and SS bits18..16. */
    qemu_set_irq(s->peripheral24_irq[ch],
                 (cb & 0x00080000) && ((cb >> 16) & 7) == 5);
}


bool pdma_ram_address(NikonZ9State *s, unsigned direction,
                             uint32_t local, size_t bytes, uint64_t *phys)
{
    if (!s->bus_window_fixture) {
        return false;
    }
    for (unsigned entry = direction; entry < 16; entry += 2) {
        unsigned bank = !!(s->bus_windows[0][0][entry][0] & 0x10);
        uint64_t *w = s->bus_windows[0][bank][entry];
        uint32_t start = w[0] & 0xffffffc0;
        uint32_t span = -(uint32_t)(w[1] & 0xffffffc0);
        if (local >= start && (uint64_t)local - start < span &&
            bytes <= span - ((uint64_t)local - start)) {
            *phys = ((bank ? UINT64_C(0x800000000) : UINT64_C(0xc00000000)) +
                     (w[2] & UINT64_C(0xfffffffc0))) & UINT64_C(0xfffffffc0);
            *phys += local - start;
            return dma_ram_range(s, *phys, bytes);
        }
    }
    return false;
}


void pdma_progress(NikonZ9State *s, unsigned ch, unsigned remaining)
{
    uint32_t *r = s->peripheral24[ch];
    r[0] = (r[0] & ~0xffffu) | ((remaining - 1) & 0xffff);
    if (!remaining) {
        r[0] &= ~0x80000000u;
        r[1] = (r[1] & ~0x00070000u) | 0x00050000;
    }
    pdma_irq_update(s, ch);
}


bool pdma_write(NikonZ9State *s, unsigned ch, unsigned word, uint32_t value)
{
    uint32_t *r = s->peripheral24[ch];
    for (unsigned i = 0; i < 11; i++) {
        Z9SerialTransfer *t = &s->serial_transfer[i];
        if (!t->linked || t->received == t->units ||
            (t->txch != ch && t->rxch != ch)) {
            continue;
        }
        if (word == 0 && !(value & 0x80000000)) {
            serial_abort(s, i);
        } else if (value != r[word] &&
                   !(word == 1 && !((value ^ r[word]) & ~0x001f0000u))) {
            return false; /* active link reconfiguration is unsupported */
        }
    }
    if (word == 1) {
        /* SS is device status. Native ISR clears it by read/AND/write;
         * guest configuration cannot manufacture a completion. */
        value = (value & ~0x00070000u) | (r[1] & value & 0x00070000u);
    }
    r[word] = value;
    pdma_irq_update(s, ch);
    return true;
}
