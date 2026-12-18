// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


int dma_extra_offset(hwaddr addr, unsigned size)
{
    if (size != 4 || (addr & 3) || (addr & 0x7f) > 0x44) {
        return -1;
    }
    if (addr >= 0x15600000 && addr < 0x15600100) {
        return 0x100 + addr - 0x15600000;
    }
    if (addr >= 0x15680000 && addr < 0x15680100) {
        return 0x200 + addr - 0x15680000;
    }
    return -1;
}


bool dma_ram_range(NikonZ9State *s, uint64_t addr, uint64_t bytes)
{
    if (s->image_bank_model) {
        unsigned count;
        const ImageBankRange *ranges = image_bank_layout(OBJECT(s), &count);
        for (unsigned i = 0; i < count; i++) {
            uint64_t base = ranges[i].base;
            uint64_t end = ranges[i].end;
            if (bytes && addr >= base && addr < end && bytes <= end - addr) {
                return true;
            }
        }
    }
    for (unsigned i = 0; i < ARRAY_SIZE(dsp_load_ram); i++) {
        uint64_t base = dsp_load_ram[i].base;
        uint64_t end = base + dsp_load_ram[i].bytes;
        if (bytes && addr >= base && addr < end && bytes <= end - addr) {
            return true;
        }
    }
    return bytes && ((addr >= 0x08201000 && addr < 0x08202000 &&
                     bytes <= 0x08202000 - addr) ||
                    (addr >= 0x0821e000 && addr < 0x0821f000 &&
                     bytes <= 0x0821f000 - addr) ||
                    (addr >= 0x40000000 && addr < 0x48000000 &&
                     bytes <= 0x48000000 - addr) ||
                    (addr >= UINT64_C(0xa00000000) &&
                     addr < UINT64_C(0xa00000000) + s->ram_size &&
                     bytes <= UINT64_C(0xa00000000) + s->ram_size - addr));
}


uint64_t dma_read(void *opaque, hwaddr addr, unsigned size)
{
    NikonZ9State *s = opaque;
    return s->dma[addr / 0x80][(addr % 0x80) / 4];
}


/* The boot engine is the first of three two-channel row DMA banks.
 * 40c18ea4 configures descriptors; 40c18684..40c18980 acknowledge six ISRs.
 * Byte-fill format 0 follows the memset wrapper 40ca8038 (byte masked at
 * 40ca8158). Other fill formats and linked descriptors remain unsupported.
 */
void dma_irq_update(NikonZ9State *s, unsigned ch)
{
    qemu_set_irq(s->dma_irq[ch], (s->dma[ch][1] & s->dma[ch][2]) != 0);
}


void dma_write(void *opaque, hwaddr addr, uint64_t value, unsigned size)
{
    NikonZ9State *s = opaque;
    unsigned ch = addr / 0x80, off = addr % 0x80;
    static const hwaddr bases[] = {0x155c0000, 0x15600000, 0x15680000};
    hwaddr physical_reg = bases[ch / 2] + (ch % 2) * 0x80 + off;
    uint32_t *r = s->dma[ch];
    if (off == 8) {
        r[2] &= ~value;
        dma_irq_update(s, ch);
        return;
    }
    if (off > 0x44 || (off == 0x44 && value)) {
        unknown_access(s, physical_reg, value, size, true);
        return;
    }
    r[off / 4] = value;
    if (off == 4) {
        dma_irq_update(s, ch);
    }
    if (off != 0x10) {
        return;
    }
    if (!value) {
        r[0x10 / 4] = 2; /* synchronous model is idle; native stop waits bit1 */
        return;
    }
    uint64_t src = r[0x30/4] | ((uint64_t)(r[0x34/4] & 15) << 32);
    uint64_t dst = r[0x38/4] | ((uint64_t)(r[0x3c/4] & 15) << 32);
    uint64_t rows = r[0x28/4] ? r[0x28/4] : 4096;
    /* Native rectangle: source pitch, destination pitch, width, row count.
     * Equal-pitch full frames hid the old width/destination-pitch swap.
     * Narrow tiles need +24 width (zero encodes32768), not +20 pitch. */
    uint64_t width = r[0x24/4] ? r[0x24/4] : 32768;
    uint64_t src_stride = r[0x1c/4];
    uint64_t dst_stride = r[0x20/4];
    uint64_t bytes = rows * width;
    uint64_t src_span = (rows - 1) * src_stride + width;
    uint64_t dst_span = (rows - 1) * dst_stride + width;
    bool fill = r[0x14/4] == 0x21;
    uint8_t page[4096];
    r[0] = 0;
    r[2] = 0;
    dma_irq_update(s, ch);
    g_autofree uint8_t *main_source=NULL;
    uint64_t main_backing=0,main_stored=0;
    bool plain=r[0x14/4]==0x20 || (s->video_main_model && r[0x14/4]==0);
    int main_read=0;
    if (!fill && plain && src_stride>=width && src_span<=64*MiB &&
        !(r[0x34/4]&~15u) && value==1) {
        main_read=video_main_dma_snapshot(s,src,src_span,&main_source,&main_backing,&main_stored);
    }
    if (value != 1 || (!plain && !fill) ||
        !width || width > 32768 || dst_stride < width ||
        (fill && (r[0x18/4] & ~255u)) ||
        bytes > 64 * MiB || !dma_ram_range(s, dst, dst_span) ||
        (r[0x34/4] & ~15u) || (r[0x3c/4] & ~15u) ||
        (!fill && (src_stride < width || main_read<0 ||
                   (main_read==0 && (!dma_ram_range(s,src,src_span) ||
                    (src<dst+dst_span && dst<src+src_span))) ||
                   (main_read>0 && (main_overlap(main_backing,main_stored,dst,dst_span) ||
                    video_main_locked(s,dst,dst_span)))))) {
        unknown_access(s, physical_reg, value, size, true);
        fprintf(stderr, "Z9_DMA rejected ch=%u mode=%x src=%" PRIx64
                " dst=%" PRIx64 " width=%" PRIu64 " rows=%" PRIu64 "\n",
                ch, r[0x14/4], src, dst, width, rows);
        return;
    }
    memset(page, r[0x18/4] & 255, sizeof(page));
    for (uint64_t row = 0; row < rows; row++) {
        for (uint64_t n = 0; n < width; n += sizeof(page)) {
            size_t count = MIN(width - n, sizeof(page));
            if (main_source) { memcpy(page,main_source+row*src_stride+n,count); }
            if ((!fill && !main_source && address_space_read(&address_space_memory,
                    src + row * src_stride + n, MEMTXATTRS_UNSPECIFIED,
                    page, count) != MEMTX_OK) ||
                address_space_write(&address_space_memory,
                    dst + row * dst_stride + n, MEMTXATTRS_UNSPECIFIED,
                    page, count) != MEMTX_OK) {
                unknown_access(s, physical_reg, value, size, true);
                return;
            }
        }
    }
    r[0x10 / 4] = 2;
    r[2] |= 1;
    dma_irq_update(s, ch);
    fprintf(stderr, "Z9_DMA completed ch=%u mode=%s src=0x%" PRIx64
            " dst=0x%" PRIx64 " bytes=0x%" PRIx64 " width=%" PRIu64
            " rows=%" PRIu64 " pattern=%02x\n",
            ch, fill ? "fill" : "copy", src, dst, bytes, width, rows, r[6] & 255);
}
