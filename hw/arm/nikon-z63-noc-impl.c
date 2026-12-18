// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"

uint32_t *z63_noc_slot(Z63Noc *n, unsigned group, unsigned bank,
                              unsigned slot)
{
    hwaddr a = z63_noc_groups[group].bank[bank] + slot * 0x20;

    assert(a >= n->base && a + 0x18 <= n->base + n->size);
    return &n->words[(a - n->base) / 4];
}

uint64_t z63_noc_word(const uint32_t *w, unsigned i)
{
    return w[2 * i] | ((uint64_t)w[2 * i + 1] << 32);
}

void z63_noc_provision(Z63Noc *n)
{
    for (unsigned g = 0; g < ARRAY_SIZE(z63_noc_groups); g++) {
        unsigned paired = z63_noc_groups[g].paired;
        unsigned slots = z63_noc_groups[g].slots << paired;

        for (unsigned bank = 0; bank < 2; bank++) {
            if (!z63_noc_groups[g].bank[bank]) {
                continue;
            }
            for (unsigned e = 0; e < slots; e++) {
                bool bank0_only = g == 16 || (g == 1 && e < 4);
                uint64_t start = 0x40000000 + (e >> paired) * 0x08000000ULL;
                uint64_t size = 0x08000000;
                uint32_t *w = z63_noc_slot(n, g, bank, e);

                if (g == 1 || g == 2 || g == 15) {
                    start = 0x40000000 + (e / 2) * 0x20000000ULL;
                    size = 0x20000000;
                }
                if (g == 16) {
                    start = 0x80000000;
                    size = 0x40000000;
                }
                if (bank == 0 && !bank0_only) {
                    start |= 0x10;
                }
                w[0] = start;
                w[1] = start >> 32;
                w[2] = (uint32_t)-size;
                w[3] = (-size >> 32) & 0xf;        /* a 36-bit field */
                if (g == 0 || (g >= 3 && g <= 5)) {     /* see above */
                    w[4] = (((start & ~0x3fULL) - 0x40000000) >> 28) << 27;
                    w[5] = 0;
                }
            }
        }
    }
}

bool z63_noc_window(Z63Noc *n, unsigned group, bool write,
                           uint32_t bus, hwaddr *pa, uint64_t *left)
{
    unsigned paired = z63_noc_groups[group].paired;
    unsigned slots = z63_noc_groups[group].slots << paired;

    for (unsigned e = write; e < slots; e += 2) {
        bool hi = ((0xf87c >> group) & 1) || !z63_noc_groups[group].bank[0] ||
                  (z63_noc_word(z63_noc_slot(n, group, 0, e), 0) & 0x10);
        const uint32_t *w;
        uint32_t start, span;

        if (hi && !z63_noc_groups[group].bank[1]) {
            hi = false;
        }
        w = z63_noc_slot(n, group, hi, e);
        start = z63_noc_word(w, 0) & 0xffffffc0;
        span = -(uint32_t)(z63_noc_word(w, 1) & 0xffffffc0);
        if (span && bus >= start && bus - start < span) {
            *pa = (hi ? 0x800000000ULL : 0xc00000000ULL) +
                  (z63_noc_word(w, 2) & 0xfffffffc0ULL) + (bus - start);
            *left = span - (bus - start);
            return true;
        }
    }
    return false;
}

bool z63_noc_translate(Z63Noc *n, unsigned group, bool write,
                              uint32_t bus, uint64_t len, hwaddr *pa)
{
    uint64_t at = bus, left;
    hwaddr first, next;

    if (!z63_noc_window(n, group, write, bus, &first, &left)) {
        return false;
    }
    next = first;
    while (left < len) {
        hwaddr p;

        at += left;
        next += left;
        len -= left;
        if (at > UINT32_MAX ||
            !z63_noc_window(n, group, write, at, &p, &left) || p != next) {
            return false;
        }
    }
    *pa = first;
    return true;
}
