// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


/* Explicit virtual blank NAND geometry, not a dump or measured Z9 part.
 * Register meanings follow 40c5e4c0, not upstream Cadence's different layout.
 */
void nand_reset(NikonZ9State *s)
{
    memset(s->nand_regs, 0, sizeof(s->nand_regs));
    s->nand_regs[0x808 / 4] = 0x00da00ec; /* virtual device IDs */
    s->nand_regs[0x80c / 4] = 0x40000000; /* native interface-kind selector */
    s->nand_regs[0x424 / 4] = 0x00100040; /* 1 LUN, 64 pages/block */
    s->nand_regs[0x428 / 4] = 0x00400800; /* main 2048, spare 64 */
    s->nand_regs[0x818 / 4] = 2048;       /* blocks/LUN: 256 MiB main */
    qemu_set_irq(s->nand_irq, 0);
}


bool nand_config_word(unsigned off)
{
    switch (off) {
    case 4: case 8: case 0xc: case 0x10:
    case 0x114: case 0x130: case 0x140: case 0x154:
    case 0x400: case 0x404: case 0x410: case 0x424: case 0x428:
    case 0x42c: case 0x43c: case 0x440:
    case 0x1000: case 0x1008: case 0x100c: case 0x1010:
    case 0x1014: case 0x1018: case 0x101c: case 0x1020:
    case 0x1024: case 0x1028: case 0x102c: case 0x1030: case 0x1034:
    case 0x2000: case 0x2004: case 0x2008: case 0x200c: case 0x2010:
    case 0x2080: case 0x2084:
        return true;
    default:
        return false;
    }
}


void nand_irq_update(NikonZ9State *s)
{
    uint32_t *r = s->nand_regs;
    /* PIO's per-command bit20 requests completion IRQ. There is no separate
     * completion mask in the observed native initialization. */
    bool pending = r[0x138 / 4] || (r[0x128 / 4] & r[0x130 / 4]) ||
                   (r[0x14c / 4] & r[0x154 / 4]) ||
                   (r[0x110 / 4] & r[0x114 / 4] & 0x00770000);
    qemu_set_irq(s->nand_irq, (r[0x114 / 4] & 0x80000000) && pending);
}


/* 4118d108..4118d1a8 converts a04da3800 into 44da3800; 4118d1dc
 * consumes 2048+24 bytes at the original 64-bit address. NAND has its own
 * fixed aperture; it must not use GDMA's direct-image decode precedence.
 * Only this working-RAM segment is currently backed, no other bank aliases.
 */
bool nand_ram_address(NikonZ9State *s, uint64_t local, size_t bytes, uint64_t *phys)
{
    if (local < 0x40000000 || local >= 0x60000000 ||
        bytes > 0x60000000 - local) {
        return false;
    }
    *phys = UINT64_C(0xa00000000) + local - 0x40000000;
    return dma_ram_range(s, *phys, bytes);
}


bool nand_command(NikonZ9State *s, uint32_t command)
{
    uint32_t *r = s->nand_regs;
    uint32_t op = command & ~0x00100000u;
    uint64_t physical = 0;
    size_t amount = 0;
    bool ok = true;
    r[0x14 / 4] = 0;
    if (s->control_17a032c != 1 || s->reset_17a0300 != 7) {
        return false;
    }
    if (op == 0x40000100 && r[1] == 1 && r[2] <= 5 && !r[3]) {
        s->nand_features[1] = r[2]; /* ONFI virtual timing mode */
    } else if (op == 0x40001100 && r[1] == 0) {
        s->nand_features[1] = 0; /* flash reset, media unaffected */
    } else if (command == 0x80000201) {
        /* Original 40c5ec80 command-thread reset. Synchronous requests cannot
         * be partly active here. Clear only command status/IRQ, retain media. */
        r[0x110 / 4] = r[0x128 / 4] = r[0x138 / 4] = r[0x14c / 4] = 0;
    } else if (op == 0x40001000) {
        uint32_t page = r[1];
        ok = page < Z9_NAND_PAGES && !(page % Z9_NAND_PPB);
        if (ok) {
            for (uint32_t n = page; n < page + Z9_NAND_PPB; n++) {
                g_hash_table_remove(s->nand_pages, GUINT_TO_POINTER(n + 1));
            }
        }
    } else if ((op & ~255u) == 0x40202100 ||
               (op & ~255u) == 0x40202200) {
        ok = nand_transfer(s, command, &physical, &amount);
    } else {
        return false;
    }
    r[0] = command;
    r[0x14 / 4] = ok ? 0x8000 : 0xc000;
    if (command & 0x00100000) {
        r[(ok ? 0x138 : 0x128) / 4] |= 1;
    }
    nand_irq_update(s);
    s->nand_operations++;
    /* Bound repetitive blank-media scans while preserving initial requests. */
    if (s->nand_operations <= 80 || !(s->nand_operations % 1024) || !ok) {
        fprintf(stderr, "Z9_NAND %s n=%" PRIu64 " command=%08x flash=%08x buffer=%08x:%08x phys=%" PRIx64 " bytes=%zu status=%08x\n",
                ok ? "completed" : "failed", s->nand_operations, command,
                r[1], r[3], r[2], physical, amount, r[0x14 / 4]);
    }
    return true;
}


bool nand_register_read(NikonZ9State *s, hwaddr addr, unsigned size,
                               uint64_t *value)
{
    if (!s->nand_fixture || size != 4 || (addr & 3) ||
        addr < 0x17800000 || addr >= 0x17802100) {
        return false;
    }
    unsigned off = addr - 0x17800000;
    if (off == 0x118) {
        *value = s->control_17a032c == 1 && s->reset_17a0300 == 7 ? 0x200 : 0;
        return true;
    }
    if (nand_config_word(off) || off == 0x14 || off == 0x110 ||
        off == 0x120 || off == 0x128 || off == 0x138 || off == 0x14c ||
        off == 0x808 || off == 0x80c || off == 0x814 || off == 0x818 || off == 0x81c) {
        *value = s->nand_regs[off / 4];
        return true;
    }
    return false;
}


bool nand_register_write(NikonZ9State *s, hwaddr addr, unsigned size,
                                uint32_t value)
{
    if (!s->nand_fixture || size != 4 || (addr & 3) ||
        addr < 0x17800000 || addr >= 0x17802100) {
        return false;
    }
    unsigned off = addr - 0x17800000;
    if (nand_config_word(off)) {
        if ((off == 0x424 && value != 0x00100040) ||
            (off == 0x428 && value != 0x00400800) ||
            (off == 0x10 && value != 0)) {
            return false; /* fixed geometry and only command thread zero */
        }
        s->nand_regs[off / 4] = value;
        if (off == 0x1034) {
            /* 40c5e948 applies DLL configuration then polls bit25. Timing
             * is instantaneous for the virtual part, no physical training. */
            s->nand_regs[off / 4] &= ~0x02000000u;
        }
        nand_irq_update(s);
        return true;
    }
    if (off == 0x110 || off == 0x128 || off == 0x138 || off == 0x14c) {
        s->nand_regs[off / 4] &= ~value; /* original ISR 40c5e30c */
        nand_irq_update(s);
        return true;
    }
    if (off == 0) {
        if (nand_command(s, value)) {
            return true;
        }
        fprintf(stderr, "Z9_NAND unsupported command=%08x flash=%08x buffer=%08x:%08x cfg=%08x,%08x\n",
                value, s->nand_regs[1], s->nand_regs[3], s->nand_regs[2],
                s->nand_regs[0x400 / 4], s->nand_regs[0x404 / 4]);
    }
    return false;
}
