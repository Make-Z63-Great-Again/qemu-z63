// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


/* Original 40c1b248 descriptor writer and 40c1b400 ISR. Two banks of
 * four channels, 0x30-byte stride, INTIDs 0x22..25 and 0x7d..80.
 * Observed linear copy and repeated-byte fill modes only. No arbitrary
 * MMIO DMA or unverified aperture translation is treated as ordinary RAM.
 */

int general_dma_channel(hwaddr addr, unsigned size, unsigned *word)
{
    if (size != 4 || (addr & 3)) {
        return -1;
    }
    for (unsigned bank = 0; bank < 2; bank++) {
        hwaddr base = bank ? 0x16808010 : 0x0c850010;
        if (addr >= base && addr < base + 4 * 0x30) {
            unsigned off = (addr - base) % 0x30;
            if (off <= 0x18 || off == 0x20) {
                *word = off / 4;
                return bank * 4 + (addr - base) / 0x30;
            }
        }
    }
    return -1;
}


bool general_dma_address(NikonZ9State *s, unsigned ch, unsigned direction,
                                uint32_t local, uint64_t bytes, uint64_t *phys)
{
    /* Native 40cabb40 passes 32-bit addresses through unchanged; the first
     * group-1 copies read the main image directly. Keep that observed path.
     * Group 2's apertures overlap the image range: never apply this bypass
     * to that unobserved case. This decode precedence is a lab hypothesis.
     */
    if ((ch < 4 || local < 0x40000000) && dma_ram_range(s, local, bytes)) {
        *phys = local;
        return true;
    }
    if (!s->bus_window_fixture) {
        return false;
    }
    unsigned group = ch < 4 ? 1 : 2;
    for (unsigned entry = direction; entry < 12; entry += 2) {
        unsigned bank = group == 2 || (s->bus_windows[group][0][entry][0] & 0x10);
        uint64_t *w = s->bus_windows[group][bank][entry];
        uint32_t start = w[0] & 0xffffffc0;
        uint32_t span = -(uint32_t)(w[1] & 0xffffffc0);
        if (local >= start && (uint64_t)local - start < span &&
            bytes <= span - ((uint64_t)local - start)) {
            uint64_t base = bank ? UINT64_C(0x800000000) : UINT64_C(0xc00000000);
            *phys = ((base + (w[2] & UINT64_C(0xfffffffc0))) &
                     UINT64_C(0xfffffffc0)) + local - start;
            return dma_ram_range(s, *phys, bytes);
        }
    }
    return false;
}


void general_dma_write(NikonZ9State *s, unsigned ch, unsigned word,
                              hwaddr addr, uint32_t value)
{
    uint32_t *r = s->general_dma[ch];
    if (word == 0x20 / 4) {
        /* Native ISR clears low four bits with a read/AND/write, not W1C.
         * Restrict to observed zero acknowledgement; never create status.
         */
        if (value) {
            unknown_access(s, addr, value, 4, true);
            return;
        }
        r[word] = 0;
        qemu_set_irq(s->general_dma_irq[ch], 0);
        return;
    }
    r[word] = value;
    if (word != 0x18 / 4 || !(value & 3)) {
        return;
    }
    uint64_t bytes = (uint64_t)r[0] + 1;
    uint64_t src = r[1], dst = r[2];
    uint8_t buf[4096];
    bool fill = r[3] == 0x30f04;
    bool source_ok;
    uint8_t fill_byte = 0;
    if (fill) {
        /* 40cab714 stores eight copies of one byte in its channel slot,
         * then sets source address-mode bit 2 through 40c1b248. Other
         * fixed-source widths/patterns are not inferred from that path. */
        source_ok = s->bootstrap_fixtures && src == 0x16807f00 + ch * 8;
        if (source_ok) {
            uint64_t pattern = s->general_dma_fill[ch];
            fill_byte = pattern;
            source_ok = pattern == UINT64_C(0x0101010101010101) * fill_byte;
        }
    } else {
        source_ok = r[3] == 0x30f00 &&
                    general_dma_address(s, ch, 0, r[1], bytes, &src);
    }
    if (value != 0x11109003 || !source_ok || r[4] != 0x30f00 ||
        r[5] != 0 || bytes > 64 * MiB ||
        !general_dma_address(s, ch, 1, r[2], bytes, &dst) ||
        (!fill && src < dst + bytes && dst < src + bytes)) {
        fprintf(stderr, "Z9_GDMA rejected ch=%u src=%" PRIx64
                " dst=%" PRIx64 " bytes=%" PRIx64
                " cfg=%08x,%08x,%08x,%08x\n",
                ch, src, dst, bytes, r[3], r[4], r[5], r[6]);
        unknown_access(s, addr, value, 4, true);
        return;
    }
    for (uint64_t n = 0; n < bytes; n += sizeof(buf)) {
        size_t count = MIN(bytes - n, sizeof(buf));
        if (fill) {
            memset(buf, fill_byte, count);
        } else if (address_space_read(&address_space_memory, src + n,
                                      MEMTXATTRS_UNSPECIFIED, buf, count) != MEMTX_OK) {
            unknown_access(s, addr, value, 4, true);
            return;
        }
        if (address_space_write(&address_space_memory, dst + n,
                                MEMTXATTRS_UNSPECIFIED, buf, count) != MEMTX_OK) {
            unknown_access(s, addr, value, 4, true);
            return;
        }
    }
    /* Keep the programmed count: post-transfer count semantics unmeasured.
     * Completion 8 is required by original SDK 40caac6c. Synchronous copy,
     * level IRQ; no cycle timing or unsupported transfer modes claimed.
     */
    r[0x20 / 4] = 8;
    qemu_set_irq(s->general_dma_irq[ch], 1);
    fprintf(stderr, "Z9_GDMA completed ch=%u src=0x%" PRIx64
            " dst=0x%" PRIx64 " bytes=0x%" PRIx64
            " local=%08x,%08x mode=%s\n", ch, src, dst, bytes, r[1], r[2],
            fill ? "byte-fill" : "copy");
}
