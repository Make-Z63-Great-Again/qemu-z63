// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"


void z63_set_irq(qemu_irq line, int level, const char *name)
{
    Z63IrqStat *st = NULL;

    for (unsigned i = 0; i < z63_irq_stat_used; i++) {
        if (!strcmp(z63_irq_stat[i].name, name)) {
            st = &z63_irq_stat[i];
            break;
        }
    }
    if (!st && z63_irq_stat_used < ARRAY_SIZE(z63_irq_stat)) {
        st = &z63_irq_stat[z63_irq_stat_used++];
        st->name = name;
    }
    if (st) {
        if (level) {
            st->asserts++;
            if (!st->seen_high) {
                st->seen_high = true;
                error_report("Z63_IRQ: %s asserted (first time)", name);
            }
        } else if (!st->seen_low) {
            st->seen_low = true;
            error_report("Z63_IRQ: %s deasserted (first time), %u asserts so"
                         " far", name, st->asserts);
        }
    }
    qemu_set_irq(line, level);
}


void z63_dma_fail(unsigned bank, hwaddr offset, const char *what,
                         uint64_t value)
{
    ARMCPU *cpu = ARM_CPU(current_cpu);
    error_report("Z63_DMA %s bank=0x%08" HWADDR_PRIx " offset=+0x%" HWADDR_PRIx
                 " value=0x%" PRIx64 " pc=0x%09" PRIx64
                 " -- stopping (unsupported transfer?)",
                 what, (hwaddr)z63_dma_bases[bank], offset, value,
                 cpu ? cpu->env.pc : 0);
    qemu_system_shutdown_request_with_code(SHUTDOWN_CAUSE_GUEST_PANIC, 3);
}


bool z63_dma_reg(unsigned offset, unsigned size, unsigned *channel,
                        unsigned *reg)
{
    if (size != 4 || offset % 4 || offset >= Z63_DMA_BANK_SIZE) {
        return false;
    }
    *channel = offset / Z63_DMA_CH_STRIDE;
    *reg = offset % Z63_DMA_CH_STRIDE;
    /* The two source-address words are write-only; nothing reads them back. */
    return *reg <= 0x44 && *reg != 0x2c;
}


/* Perform the programmed transfer for real. The Z8 model paces itself in
 * 4096-byte bursts on a timer and publishes completion at the end; both the
 * boot path here and the later HAL path only ever observe completion via
 * +0x10/+0x08, so completing inline is equivalent and deterministic. */
void z63_dma_start(NikonZ63State *s, unsigned channel, unsigned bank)
{
    uint32_t *r = s->dma_regs[channel];
    bool fill = r[0x14 / 4] == 0x21;
    uint32_t row_bytes = r[0x24 / 4] ? r[0x24 / 4] : 0x8000;
    uint32_t rows = r[0x28 / 4] ? r[0x28 / 4] : 0x4000;
    uint32_t src_pitch = r[0x1c / 4];
    uint32_t dst_pitch = r[0x20 / 4];
    uint64_t src = r[0x30 / 4] | ((uint64_t)r[0x34 / 4] << 32);
    uint64_t dst = r[0x38 / 4] | ((uint64_t)r[0x3c / 4] << 32);
    uint8_t pattern = r[0x18 / 4] & 0xff;
    uint64_t span;
    int row;

    if ((!fill && r[0x14 / 4] != 0x20) ||
        (fill && r[0x18 / 4] > 0xff) ||
        (!fill && r[0x18 / 4] != 0) ||
        !dst_pitch || dst_pitch < row_bytes ||
        (!fill && (!src_pitch || src_pitch < row_bytes)) ||
        (uint64_t)row_bytes * rows > Z63_DMA_MAX_SPAN) {
        z63_dma_fail(bank, 0x14, "unsupported transfer tuple", r[0x14 / 4]);
        return;
    }

    span = (uint64_t)(rows - 1) * dst_pitch + row_bytes;
    {
        g_autofree uint8_t *buf = g_malloc(row_bytes);

        for (row = 0; row < rows; row++) {
            uint64_t dst_row = dst + (uint64_t)row * dst_pitch;
            uint64_t src_row = src + (uint64_t)row * src_pitch;

            if (fill) {
                memset(buf, pattern, row_bytes);
            } else {
                cpu_physical_memory_read(src_row, buf, row_bytes);
            }
            /* Row at a time; a bad address lands in the unmodeled trap. */
            cpu_physical_memory_write(dst_row, buf, row_bytes);
        }
    }

    (void)span;
    r[0x10 / 4] = 2;
    /*
     * Bit 0 was the model's completion flag. The installed handler tests a
     * different one: sub_40C1878C reads +0x08 and only treats it as a
     * completion when 0x10 is set, then reads +0x0c for the cause. Both are
     * set here -- 0x10 because that is what the handler reads, bit 0 because
     * it was already here and no evidence says to remove it.
     */
    r[0x08 / 4] |= 0x11;
}


uint64_t z63_dma_read(void *opaque, hwaddr offset, unsigned size)
{
    Z63DmaBank *b = opaque;
    NikonZ63State *s = b->s;
    unsigned channel, reg;

    if (!z63_dma_reg(offset, size, &channel, &reg)) {
        z63_dma_fail(b->bank, offset, "unsupported read", 0);
        return 0;
    }
    return s->dma_regs[b->bank * 2 + channel][reg / 4];
}


/* ------------------------------------------------------------------ */
/* The channel's interrupt follows status & mask.                      */
/*                                                                    */
/* The transfer itself was already modelled: z63_dma_start copies or   */
/* fills and sets the completion bit in +0x08. What was missing is the */
/* line, and without it the firmware's own "main DMA complete phase-1  */
/* hardware and interrupt entry" (0x40C18CE8) registers handlers for   */
/* channels that can never fire, so anything waiting on a DMA event    */
/* flag waits forever even though the bytes arrived. That is where the */
/* boot stopped: nothing labelled ran after it.                        */
/*                                                                    */
/* SPI numbers come from the image's own name table, so they are not a */
/* guess: HDMAC0_0..7 are 149..156, HDMAC1_0..7 157..164, HDMAC2_0..7  */
/* 165..172, and this board models two channels per bank.              */
/*                                                                    */
/* DECLARED CHOICE: the line is driven as a level, asserted while an   */
/* unmasked status bit is set and deasserted when the guest clears it.  */
/* The firmware clears +0x08 write-1-to-clear in its handler, which is  */
/* consistent with a level, but whether the real block pulses instead   */
/* is unmeasured. Masking is taken from +0x04, whose accepted bits the  */
/* board already restricts to Z63_DMA_IRQ_MASK.                        */
/* ------------------------------------------------------------------ */

void z63_dma_update_irq(NikonZ63State *s, unsigned channel)
{
    const uint32_t *r = s->dma_regs[channel];
    /*
     * The 0x10 term is not gated by the mask at +0x04, because the firmware
     * only ever writes values within 0x0b there and the handler nonetheless
     * tests 0x10. Whether real silicon gates it is unmeasured; this is a
     * DECLARED CHOICE and the handler's own test is the whole evidence.
     */
    bool level = (r[0x08 / 4] & 0x10) != 0 ||
                 (r[0x08 / 4] & r[0x04 / 4] & Z63_DMA_IRQ_MASK) != 0;

    if (s->dma_irq[channel]) {
        z63_set_irq(s->dma_irq[channel], level, "dma");
    } else if (level && !s->dma_irq_unwired_reported) {
        s->dma_irq_unwired_reported = true;
        error_report("Z63_DMA: channel %u would raise its completion "
                     "interrupt, but this controller has no interrupt line "
                     "in the firmware's descriptors -- see the comment at "
                     "the dma_irq wiring. Nothing is delivered.", channel);
    }
}


void z63_dma_write(void *opaque, hwaddr offset, uint64_t value,
                          unsigned size)
{
    Z63DmaBank *b = opaque;
    NikonZ63State *s = b->s;
    unsigned lchannel, reg, channel;
    uint32_t *r;
    bool allowed = value <= UINT32_MAX;

    if (!z63_dma_reg(offset, size, &lchannel, &reg)) {
        z63_dma_fail(b->bank, offset, "unsupported write", value);
        return;
    }
    channel = b->bank * 2 + lchannel;
    r = s->dma_regs[channel];

    switch (reg) {
    case 0x00:
    case 0x10:
        allowed &= value <= 1;
        break;
    case 0x04:
        allowed &= !(value & ~(uint64_t)Z63_DMA_IRQ_MASK);
        break;
    case 0x08:
        /* 0x10 joins the accepted set because the model now raises it; the
         * firmware's own writes here have only ever been within 0x0b. */
        allowed &= !(value & ~(uint64_t)(Z63_DMA_IRQ_MASK | 0x10));
        break;
    case 0x0c:
    case 0x44:
        allowed = false; /* meaning unresolved: never guess */
        break;
    case 0x14:
        allowed &= value == 0x20 || value == 0x21;
        break;
    case 0x18:
        allowed &= value <= 0xff;
        break;
    case 0x1c:
    case 0x20:
        allowed &= value <= 0x8000;
        break;
    case 0x24:
        allowed &= value < 0x8000;
        break;
    case 0x28:
        allowed &= value < 0x4000;
        break;
    case 0x34:
    case 0x3c:
        allowed &= value <= 0xf;
        break;
    case 0x40:
        allowed &= value <= 1; /* written by the HAL, never by boot code */
        break;
    default:
        break; /* full 32-bit pitches and address low words */
    }

    if (!allowed) {
        z63_dma_fail(b->bank, offset, "unsupported value", value);
        return;
    }

    if (reg == 0x10 && value == 1) {
        z63_dma_start(s, channel, b->bank);
        z63_dma_update_irq(s, channel);
    } else if (reg == 0x00) {
        memset(r, 0, 0x48);
        r[0] = value;
        r[0x10 / 4] = 2; /* idle */
        z63_dma_update_irq(s, channel);
    } else if (reg == 0x10) {
        r[reg / 4] = 2; /* idle */
    } else if (reg == 0x08) {
        r[reg / 4] &= ~(uint32_t)value; /* write 1 to clear */
        z63_dma_update_irq(s, channel);
    } else if (reg == 0x04) {
        r[reg / 4] = value;
        z63_dma_update_irq(s, channel);
    } else {
        r[reg / 4] = value;
    }
}


uint64_t z63_unmapped_read(void *opaque, hwaddr addr, unsigned size)
{
    ARMCPU *cpu = ARM_CPU(current_cpu);
    uint64_t value;

    if (z63_front_read(addr, size, &value)) {
        return value;
    }
    if (z63_ramdmp_load("unmapped space", addr)) {
        return 0;
    }
    error_report("Z63_UNMAPPED read  addr=0x%09" HWADDR_PRIx " size=%u pc=0x%09" PRIx64
                 " -- stopping (unmodeled device?)", addr, size,
                 cpu ? cpu->env.pc : 0);
    qemu_system_shutdown_request_with_code(SHUTDOWN_CAUSE_GUEST_PANIC, 3);
    return 0;
}


void z63_unmapped_write(void *opaque, hwaddr addr, uint64_t value,
                               unsigned size)
{
    ARMCPU *cpu = ARM_CPU(current_cpu);

    if (z63_front_write(addr, value, size)) {
        return;
    }
    error_report("Z63_UNMAPPED write addr=0x%09" HWADDR_PRIx " size=%u value=0x%" PRIx64
                 " pc=0x%09" PRIx64 " -- stopping (unmodeled device?)",
                 addr, size, value, cpu ? cpu->env.pc : 0);
    qemu_system_shutdown_request_with_code(SHUTDOWN_CAUSE_GUEST_PANIC, 3);
}


/* Every device model stops the VM on an access it cannot justify, and always
 * reports the offending PC: finding the guest instruction that made the
 * access is what turns a stop into the next device to model. current_cpu is
 * whichever vCPU is executing, so the PC is the one that actually trapped. */
void z63_stop_read(const char *block, hwaddr addr, unsigned size)
{
    ARMCPU *cpu = ARM_CPU(current_cpu);

    if (z63_ramdmp_load(block, addr)) {
        return;
    }
    error_report("Z63 %s unmodeled read  addr=0x%09" HWADDR_PRIx
                 " size=%u pc=0x%09" PRIx64 " -- stopping",
                 block, addr, size, cpu ? cpu->env.pc : 0);
    qemu_system_shutdown_request_with_code(SHUTDOWN_CAUSE_GUEST_PANIC, 3);
}


void z63_stop_write(const char *block, hwaddr addr, unsigned size,
                           uint64_t value)
{
    ARMCPU *cpu = ARM_CPU(current_cpu);

    error_report("Z63 %s unmodeled write addr=0x%09" HWADDR_PRIx
                 " size=%u value=0x%" PRIx64 " pc=0x%09" PRIx64
                 " -- stopping", block, addr, size, value,
                 cpu ? cpu->env.pc : 0);
    qemu_system_shutdown_request_with_code(SHUTDOWN_CAUSE_GUEST_PANIC, 3);
}


uint64_t z63_latch_read(void *opaque, hwaddr offset, unsigned size)
{
    return *(uint32_t *)opaque;
}


void z63_int_latch_write(void *opaque, hwaddr offset, uint64_t value,
                                unsigned size)
{
    *(uint32_t *)opaque = value;
}


/* The I2C banks' devices: the touch panel at bank 0 address 0x55
 * (nikon-z63-touch.h), everything else the posture sensor's endpoint,
 * which answers its own address and NACKs and names the rest. */
bool z63_bus_start(void *opaque, unsigned bank, uint16_t address,
                          bool receive, bool repeated)
{
    NikonZ63State *s = opaque;

    s->i2c_to_touch[bank] = bank == Z63_TOUCH_BANK &&
                            address == Z63_TOUCH_ADDRESS;
    if (s->i2c_to_touch[bank]) {
        return z63_touch_start(&s->touch, receive);
    }
    return z63_imu_start(&s->imu, bank, address, receive, repeated);
}


bool z63_bus_write(void *opaque, unsigned bank, uint8_t byte)
{
    NikonZ63State *s = opaque;

    return s->i2c_to_touch[bank] ? z63_touch_write(&s->touch, byte)
                                 : z63_imu_write(&s->imu, bank, byte);
}


bool z63_bus_read(void *opaque, unsigned bank, uint8_t *byte)
{
    NikonZ63State *s = opaque;

    return s->i2c_to_touch[bank] ? z63_touch_read(&s->touch, byte)
                                 : z63_imu_read(&s->imu, bank, byte);
}


void z63_bus_stop(void *opaque, unsigned bank)
{
    NikonZ63State *s = opaque;

    if (s->i2c_to_touch[bank]) {
        s->touch.selected = false;
    } else {
        z63_imu_stop(&s->imu, bank);
    }
}


/* ------------------------------------------------------------------ */
/* TOP block at 0x0d150000                                             */
/*                                                                    */
/* Offset 0 is the SoC identity word -- bits 0..4 a chip id, bits      */
/* 28..31 the silicon revision. This body's own getters read it the    */
/* same way the Z8 sibling project documents: 0x40c2eb44 returns       */
/* {word & 0x1f, word >> 28}, and 0x40c2eb88 picks offset 0x0c when    */
/* the revision is below 3 and 0x10 otherwise, then returns             */
/* {(w >> 16) & 0x1f, w & 0x1f}. So 0x0c and 0x10 are the identity     */
/* selector pair, and all three reads below are read-only.             */
/*                                                                    */
/* The revision nibble is NOT measured. The BSP variant getter at      */
/* 0x41188eac stores ((id >> 28) - 1) to 0x0a04ceedec, and no dump we  */
/* hold reaches that address, so the value is a declared virtual board  */
/* choice exposed as the soc-revision machine property rather than a    */
/* silently invented constant.                                         */
/*                                                                    */
/* Everything else the firmware touches in this page is a plain 32-bit  */
/* configuration word: the TOP init loop at 0x41187b00 does and/or/orr */
/* read-modify-writes on the 0x2xx words, which only round-trip if the  */
/* register stores what was written, and 0x40c2ebc8 builds 0x180..0x188 */
/* from a byte array. No completion, lock or clock status is invented.  */
/* ------------------------------------------------------------------ */

bool z63_top_is_config(hwaddr addr)
{
    switch (addr) {
    case 0x004: /* mode selector written with 8 by the TOP init loop */
    case 0x008: /* 3-bit selector written by 0x40c2eb6c */
    case 0x180: case 0x184: case 0x188: /* pin/display clock setup */
    case 0x208: case 0x20c: case 0x210: case 0x214:
    case 0x21c: case 0x220: case 0x224:
    case 0x234: case 0x23c: case 0x240: case 0x248:
        return true;
    default:
        return false;
    }
}


void z63_top_write(void *opaque, hwaddr addr, uint64_t value,
                          unsigned size)
{
    NikonZ63State *s = opaque;

    if (size != 4 || (addr & 3) || !z63_top_is_config(addr)) {
        z63_stop_write("TOP", Z63_TOP_BASE + addr, size, value);
        return;
    }
    s->top_words[addr / 4] = value;
}


/* ------------------------------------------------------------------ */
/* Clock / power configuration bank at 0x0d152000                      */
/*                                                                    */
/* This firmware programs it as a table of constant 32-bit words:      */
/* 0x41186ec0 writes 0x0d152090/094 and then 0x0d1520a0..0x0d1520dc    */
/* straight from immediate values, and 0x401950d0 writes the same bank  */
/* again from base 0x0d1520a0. Neither reads anything back, and the     */
/* Z 6III Linux DTB calls this page CGN (clock generator).             */
/*                                                                    */
/* The Z8 sibling project models the 0xa0..0xe0 stretch as 2-bit gate   */
/* command fields taken from the official clk-cgn.c. That protocol is   */
/* deliberately NOT applied here: this body's writes are whole-word     */
/* constants, not the pair-encoded commands clk-cgn.c describes, and    */
/* nothing reads them back, so the minimal model that satisfies the     */
/* observed accesses is plain storage. The whitelist is the union of    */
/* the offsets this firmware is seen to write and the ones the sibling  */
/* project documents for the same bank; everything else still stops.    */
/* ------------------------------------------------------------------ */

bool z63_cgn_is_config(hwaddr addr)
{
    if (addr >= 0x0a0 && addr <= 0x0e0) {
        return true;
    }
    switch (addr) {
    case 0x000: case 0x008: case 0x010: case 0x014: case 0x018:
    case 0x040: case 0x044: case 0x048: case 0x04c:
    case 0x060: case 0x064: case 0x068: case 0x06c:
    case 0x070: case 0x074: case 0x078:
    case 0x080: /* 41187034 reads it into wzr as a flush */
    case 0x090: case 0x094:
    case 0x0d8: /* 41842158, 4184221c */
        return true;
    default:
        return false;
    }
}


uint64_t z63_cgn_read(void *opaque, hwaddr addr, unsigned size)
{
    NikonZ63State *s = opaque;

    if (size != 4 || (addr & 3) || !z63_cgn_is_config(addr)) {
        z63_stop_read("CGN", Z63_CGN_BASE + addr, size);
        return 0;
    }
    return s->cgn_words[addr / 4];
}


void z63_cgn_write(void *opaque, hwaddr addr, uint64_t value,
                          unsigned size)
{
    NikonZ63State *s = opaque;

    if (size != 4 || (addr & 3) || !z63_cgn_is_config(addr)) {
        z63_stop_write("CGN", Z63_CGN_BASE + addr, size, value);
        return;
    }
    s->cgn_words[addr / 4] = value;
}


bool z63_pctl_word(hwaddr addr, unsigned size, uint64_t value,
                          bool write)
{
    if (size != 4 || (addr & 3) || addr / 4 >= Z63_PCTL_WORDS) {
        return false;
    }
    if (!z63_pctl_masks[addr / 4]) {
        return false;
    }
    return !write || !(value & ~(uint64_t)z63_pctl_masks[addr / 4]);
}


uint64_t z63_pctl_read(void *opaque, hwaddr addr, unsigned size)
{
    NikonZ63State *s = opaque;

    if (!z63_pctl_word(addr, size, 0, false)) {
        z63_stop_read("PCTL", Z63_PCTL_BASE + addr, size);
        return 0;
    }
    return s->pctl_words[addr / 4];
}


void z63_pctl_write(void *opaque, hwaddr addr, uint64_t value,
                           unsigned size)
{
    NikonZ63State *s = opaque;

    if (!z63_pctl_word(addr, size, value, true)) {
        z63_stop_write("PCTL", Z63_PCTL_BASE + addr, size, value);
        return;
    }
    s->pctl_words[addr / 4] = value;
}


/* Accepted offsets, each one taken from an instruction that builds it:
 *
 *   000  40c2f450, 41186f98   command register (handshake below)
 *   008  40c2f1dc             `str wzr, [0d158008]` after copying 00c into 010
 *   00c  41186f98             status; this is the word the handshake polls
 *   010  40c2f1dc             ack
 *   018  40c2f3b8, 41187098   read for its bits and read into wzr as a flush
 *   020  40c2f494             `str w9, [x21, #0x20]` with x21 = 0d158000,
 *                             the first of four consecutive stores into the
 *                             block -- 020, 040, 010, 008 -- followed by the
 *                             command word at 000. The first value the boot
 *                             puts here is 0x08000000 (bit 27).
 *   040  41186f98             config written before the command; also the
 *                             second of those four stores (w10)
 *   050  40c2f254             byte-order word, written from a per-unit pair
 *   080..09c  41186f98, 40c2f254  eight words; 40c2f254 fills them with
 *                             00010203, 04050607 ... 1c1d1e1f, i.e. the
 *                             identity byte order of a 32-byte lane table
 *
 * Anything else in the block, and every width other than 4, still stops. */
bool z63_seq_is_word(hwaddr addr)
{
    switch (addr) {
    case 0x000: case 0x008: case 0x00c: case 0x010: case 0x018:
    case 0x020: case 0x040: case 0x050:
        return true;
    default:
        return addr >= 0x080 && addr <= 0x09c;
    }
}


uint64_t z63_seq_read(void *opaque, hwaddr addr, unsigned size)
{
    NikonZ63State *s = opaque;
    uint32_t value;

    if (size != 4 || (addr & 3) || !z63_seq_is_word(addr)) {
        z63_stop_read("SEQ", Z63_SEQ_BASE + addr, size);
        return 0;
    }
    value = s->seq_words[addr / 4];
    if (addr == 0x00c && s->seq_done) {
        value |= Z63_SEQ_DONE;
    }
    return value;
}


/* ------------------------------------------------------------------ */
/* Identification block at 0x0d153000                                  */
/*                                                                    */
/* 40d6f9b0 reads +0x00 and compares it with 0x53; only if it matches   */
/* does 40d6f9bc read +0x04 and compare it with 0x00030001; only if     */
/* that also matches does 40d6f9d0 read +0x40 and throw the result      */
/* away. This is the same conditional diagnostic the Z8 notes describe  */
/* at their 40d69678, down to both constants, so the sibling project    */
/* reached the same conclusion: it is a diagnostic, and the constants   */
/* are what the code compares against, not a measured reset value.      */
/*                                                                    */
/* The model returns 0, i.e. "does not match". That is a declaration,   */
/* not a measurement: no dump in this project covers this block. The    */
/* consequence is bounded and visible -- the firmware skips one read    */
/* whose only effect is a bus flush -- and choosing 0x53 would be       */
/* fabricating a value to reach a branch nothing in the code depends    */
/* on. The block is read-only; a write stops.                           */
/* ------------------------------------------------------------------ */

uint64_t z63_id_read(void *opaque, hwaddr addr, unsigned size)
{
    if (size != 4 || (addr & 3) ||
        (addr != 0x000 && addr != 0x004 && addr != 0x040)) {
        z63_stop_read("ID", Z63_ID_BASE + addr, size);
        return 0;
    }
    return 0;
}


void z63_id_write(void *opaque, hwaddr addr, uint64_t value,
                         unsigned size)
{
    z63_stop_write("ID", Z63_ID_BASE + addr, size, value);
}





/* ------------------------------------------------------------------ */
/* Three flat register windows in 0x0e000000..0x0e210000                */
/*                                                                    */
/* These are reached by the driver-init chain 40c13f98 calls:           */
/*   40c140cc, 40c143f8, 40c157d4, 40c164e8, 40c16c24, 40c173b8,        */
/*   40c18ce8, 40c19a7c, 40c1b454                                       */
/* The two already handled from that chain are the auxiliary pair at    */
/* 0x0c86e000 (40c157d4) and the SPI block at 0x0e700000 (40c14408).    */
/*                                                                    */
/* A constant sweep of the image bounds where these banks are but NOT   */
/* which offsets live in them, and the run proved that: the first       */
/* version of this model accepted only movz/movk constants and stopped  */
/* at 0x0e005028, which 40c16ca8 forms as `add x23, x21, #0x28` on a    */
/* base that walks 0x400 at a time. An offset reached as base+offset    */
/* never appears as a constant, so no whitelist can be complete, and    */
/* the same reason is why the video array at 0x14000000 has none.       */
/*                                                                    */
/* So each bank is a plain register file over the span its own bases     */
/* bound, and no individual register is claimed to mean anything:       */
/*                                                                    */
/*   E0  0x0e000000..0x0e005fff   6 bases at +n*0x1000, from 40c19638,   */
/*                                0x40c14100, 40c19328, 40c1af98;       */
/*                                40c16c24 walks a further 4 sub-blocks  */
/*                                of 0x400 inside the last one.          */
/*   E1  0x0e100000..0x0e12ffff   3 bases at +n*0x10000, built by        */
/*                                40c16534/40c16538/40c16554, which set  */
/*                                bit 28 then bit 31 of each.            */
/*   E2  0x0e200000..0x0e2005ff   6 bases at +n*0x100, built by          */
/*                                40c173bc/40c17574/40c175f8.           */
/*                                                                    */
/* What the banks ARE is not established. They are not in the Linux      */
/* device tree and neither local analysis nor the Z8 notes name them.    */
/* Reads return the last write, unwritten words read 0, and every        */
/* address outside the three spans still stops with its PC.              */
/* ------------------------------------------------------------------ */

uint64_t z63_win_read(void *opaque, hwaddr addr, unsigned size)
{
    Z63Win *w = opaque;
    uint64_t value;

    /* The multi-IO timer block inside E0 is ../z9-qemu's model when
     * z9-capture=on (nikon-z63-z9lab.h); everything else here stays a
     * plain register file. */
    if (z63_front_read(w->base + addr, size, &value)) {
        return value;
    }
    if (size != 4 || (addr & 3) || addr >= w->size) {
        z63_stop_read(w->name, w->base + addr, size);
        return 0;
    }
    return w->words[addr / 4];
}


void z63_win_write(void *opaque, hwaddr addr, uint64_t value,
                           unsigned size)
{
    Z63Win *w = opaque;

    if (z63_front_write(w->base + addr, value, size)) {
        return;
    }
    if (size != 4 || (addr & 3) || addr >= w->size) {
        z63_stop_write(w->name, w->base + addr, size, value);
        return;
    }
    w->words[addr / 4] = value;
}

/* ------------------------------------------------------------------ */
/* Video pipeline register array at 0x14000000                         */
/*                                                                    */
/* sub_41187344 (a driver entry reached only through a registration     */
/* table -- it has no direct caller) sweeps this block writing 0x880000 */
/* to channel registers, then small mode words. Instances are 0x4000    */
/* apart and all of its addresses land on +0x3080, +0x3f60 or +0x3f68.  */
/*                                                                    */
/* The offsets are NOT enumerable from code, which is why there is no   */
/* whitelist here. sub_41187994 picks its target out of a runtime table */
/* (`mul x14, x8, x10; ldr w14, [x9, x14]; add w15, w14, #0x10`), and  */
/* the observed access at 0x14154050 is instance 85 offset 0x50 -- not  */
/* any offset any immediate in the image mentions. The instance count   */
/* is likewise table-driven, so the bound comes from the firmware's own */
/* 40-entry channel table at ROM 0x44b15614: every entry is            */
/* `0x14000000 + n*0x4000 + 0x3080` and the highest n is 109.          */
/*                                                                    */
/* The neighbouring interrupt-source table calls this stretch of the    */
/* SoC the video pipeline (SIF_0..7, PPC_0..4, PERSUIT_0..31, MIPU, ...);*/
/* the block is not in the Linux device tree, i.e. Linux never touches  */
/* it. Which instance is which channel is not established, and no       */
/* individual register is claimed to mean anything: this is a plain     */
/* register file over one 0x4000-byte window per instance, and every    */
/* offset outside those windows still stops.                            */
/*                                                                    */
/* The 0x3f60/0x3f68 registers are written eight bytes wide; the impl   */
/* access size is 4 so QEMU splits those into the two halves.           */
/* ------------------------------------------------------------------ */

uint64_t z63_vpipe_read(void *opaque, hwaddr addr, unsigned size)
{
    NikonZ63State *s = opaque;

    if (size != 4 || (addr & 3) || addr >= Z63_VPIPE_SIZE) {
        z63_stop_read("VPIPE", Z63_VPIPE_BASE + addr, size);
        return 0;
    }
    return s->vpipe[addr / 4];
}


void z63_vpipe_write(void *opaque, hwaddr addr, uint64_t value,
                            unsigned size)
{
    NikonZ63State *s = opaque;

    if (size != 4 || (addr & 3) || addr >= Z63_VPIPE_SIZE) {
        z63_stop_write("VPIPE", Z63_VPIPE_BASE + addr, size, value);
        return;
    }
    s->vpipe[addr / 4] = value;
}


/* ------------------------------------------------------------------ */
/* Five sibling blocks at 0x11800000 + n * 0x800000                     */
/*                                                                    */
/* This family was found by reading the immediates of the video         */
/* driver rather than by a trap, and it is the reason a single          */
/* 0x1180002c gate guards two separate functions:                       */
/*                                                                    */
/*   401951b8  polls +0x8c8 on 0x11800000, 0x12000000, 0x12800000,      */
/*             0x13000000 and 0x13800000 in turn -- instantiating the   */
/*             same register offset on five consecutive bases           */
/*   40c312dc  builds a base 0x1180f018 and then                     */
/*   40c312e0  `add w0, w8, w19, lsl #23` -- +n*0x800000, the stride    */
/*   40c30258  loads 0x11800000 alongside the constant 0x800004         */
/*   411870c8  `cmp w0, #4` selects the instance for the upload path    */
/*                                                                    */
/* The same 64 KB window covers every 0x138xxxxx address the firmware   */
/* is known to touch (0x0000, 0x5000, 0x5100, 0x5400, 0x5500, 0x5800,   */
/* 0x7458, 0x7d00, 0x7d20) because 0x13800000 is instance 4. That the   */
/* 40-entry channel table in the upload path also lands entirely inside */
/* instance 4 is a consistency check the family model passes.           */
/*                                                                    */
/* What the blocks ARE is not established: they are not in the Linux    */
/* device tree and neither the Z8 notes nor the local analysis names    */
/* 0x11800000. So this is a plain register file, and offset 0x02c is    */
/* the one exception the firmware forces: 411870d8 and 41187458 both    */
/* `cbz` on it, and 41187458's zero branch silently skips the whole     */
/* video upload. It is therefore modelled as a read-only capability     */
/* word that reads back 1, i.e. "present" -- the only thing either      */
/* consumer distinguishes. The value is a declared board choice, like   */
/* soc-revision, not a measured register; nothing claims bit meanings,  */
/* and a write there stops rather than being absorbed.                  */
/* ------------------------------------------------------------------ */

/*
 * Instances 0..3 are the four DDR channels and instance 4 writes to all of
 * them: the two routines that take DRAM through self-refresh program
 * 0x138xxxxx only and wait on the same offsets of 0x11800000, 0x12000000,
 * 0x12800000 and 0x13000000. They are the frequency change sub_418422B8
 * and the standby power-down sub_4019502C (from 0x401951c0):
 *
 *   +0x7800 = 0x100  enter      channels' +0x7940 reads 0x10
 *                               (sub_418422B8 waits == 0x10, the
 *                               power-down for bit 4)
 *   +0x7800 = 0x200  leave      +0x7940 reads 0 (0x41842560..80)
 *   +0x7458 bit 16   request    the frequency change waits for the
 *                               channels' +0x7458 == 0x80010001 after
 *                               writing 0x80010000; the power-down
 *                               writes (old | 0x80010000), waits for
 *                               bit 0 clear, drops bit 16 and waits for
 *                               bit 0 set
 *
 * So bit 0 of a channel's +0x7458 is an acknowledge that goes down while
 * a request is taken and up when it is done. DECLARED: every handshake
 * completes at once -- +0x7940 answers the 0x7800 command on the write,
 * and +0x7458 reads the written word with bit 0 = bit 31 (enable), except
 * that the first read of each channel after a write with bit 16 set shows
 * bit 0 clear. +0x7d20 and +0x7900, which the same routines wait to read
 * 0, read what they hold, 0. Nothing else is copied to the channels.
 */
void z63_ddr_broadcast(NikonZ63State *s, hwaddr off, uint32_t value)
{
    for (unsigned ch = 0; ch < Z63_DDR_CHANNELS; ch++) {
        if (off == 0x7800 && value == 0x100) {
            s->sib[ch][0x7940 / 4] = 0x10;
        } else if (off == 0x7800 && value == 0x200) {
            s->sib[ch][0x7940 / 4] = 0;
        } else if (off == 0x7458) {
            s->sib[ch][0x7458 / 4] = (value & ~1u) | (value >> 31);
            s->ddr_req_busy[ch] = value & 0x10000;
        }
    }
}


uint64_t z63_sib_read(void *opaque, hwaddr addr, unsigned size)
{
    NikonZ63State *s = opaque;
    unsigned inst;
    hwaddr off;

    if (size != 4 || (addr & 3) ||
        addr >= (hwaddr)Z63_BLK_INST * Z63_BLK_STRIDE) {
        z63_stop_read("SIBLING", Z63_BLK_BASE + addr, size);
        return 0;
    }
    inst = addr / Z63_BLK_STRIDE;
    off = addr % Z63_BLK_STRIDE;
    if (off == Z63_BLK_CAP) {
        return 1;
    }
    if (off >= Z63_BLK_WINDOW) {
        z63_stop_read("SIBLING", Z63_BLK_BASE + addr, size);
        return 0;
    }
    if (inst < Z63_DDR_CHANNELS && off == 0x7458 && s->ddr_req_busy[inst]) {
        s->ddr_req_busy[inst] = false;
        return s->sib[inst][off / 4] & ~1u;
    }
    return s->sib[inst][off / 4];
}


void z63_sib_write(void *opaque, hwaddr addr, uint64_t value,
                          unsigned size)
{
    NikonZ63State *s = opaque;
    unsigned inst;
    hwaddr off;

    if (size != 4 || (addr & 3) ||
        addr >= (hwaddr)Z63_BLK_INST * Z63_BLK_STRIDE) {
        z63_stop_write("SIBLING", Z63_BLK_BASE + addr, size, value);
        return;
    }
    inst = addr / Z63_BLK_STRIDE;
    off = addr % Z63_BLK_STRIDE;
    if (off >= Z63_BLK_WINDOW) {
        z63_stop_write("SIBLING", Z63_BLK_BASE + addr, size, value);
        return;
    }
    if (off == Z63_BLK_CAP) {
        z63_stop_write("SIBLING", Z63_BLK_BASE + addr, size, value);
        return;
    }
    s->sib[inst][off / 4] = value;
    if (inst == Z63_DDR_CHANNELS) {
        z63_ddr_broadcast(s, off, value);
    }
}


/* ------------------------------------------------------------------ */
/* Driver upload window at 0x14c00000                                   */
/*                                                                    */
/* sub_411870c8 fills exactly two 0x1ac-byte tables here, from ROM      */
/* 0x44b13d78 + n*0x1ac into +0x0000 and 0x44b145d4 + n*0x1ac into      */
/* +0x1000, where n is the same 0..4 instance selector. Both targets    */
/* are fixed, so this is a flat window and not an indexed array. The    */
/* region is sized to 0x2000, which covers both tables with slack; a    */
/* read of what was written returns it, and anything else stops.        */
/* ------------------------------------------------------------------ */

uint64_t z63_upk_read(void *opaque, hwaddr addr, unsigned size)
{
    NikonZ63State *s = opaque;

    if (size != 4 || (addr & 3) || addr >= Z63_UPK_SIZE) {
        z63_stop_read("UPLOAD", Z63_UPK_BASE + addr, size);
        return 0;
    }
    return s->upk[addr / 4];
}


void z63_upk_write(void *opaque, hwaddr addr, uint64_t value,
                          unsigned size)
{
    NikonZ63State *s = opaque;

    if (size != 4 || (addr & 3) || addr >= Z63_UPK_SIZE) {
        z63_stop_write("UPLOAD", Z63_UPK_BASE + addr, size, value);
        return;
    }
    s->upk[addr / 4] = value;
}


void z63_release_write(void *opaque, hwaddr offset, uint64_t value,
                              unsigned size)
{
    NikonZ63State *s = opaque;

    unsigned win, idx, i;

    if (z63_front_write(Z63_RELEASE_BASE + offset, value, size)) {
        return;             /* a video reset or peripheral select, above */
    }

    if (offset >= 0x240 && offset < 0x24c && !(offset & 3)) {
        win = 0;
    } else if (offset >= 0x340 && offset < 0x34c && !(offset & 3)) {
        win = 1;
    } else {
        z63_stop_write("RESET", Z63_RELEASE_BASE + offset, size, value);
        return;
    }
    idx = (offset - (win ? 0x340 : 0x240)) / 4;

    if (value & ~(uint64_t)z63_reset_masks[idx]) {
        z63_stop_write("RESET-ROUTE", Z63_RELEASE_BASE + offset, size, value);
        return;
    }
    s->reset_word[win * 3 + idx] = value;

    if (win == 1) {
        /* Writing a core bit in the set window holds that core in reset.
         * Two paths do, each after 0x0c86a010 shows the core in WFI (see
         * z63_cpustat_read): the power-down sub_4019502C holds cores 1 and
         * 2 (0x40195170, 0xf0007fb6) and the CPU3 off routine at
         * 0x40179f50 holds core 3 (0x40179f80, 8). The core is switched
         * off as PSCI CPU_OFF does, and its release bit drops, so a later
         * clear of the same bit starts it afresh from the mailbox. The
         * core bits are bits 1..3 of the offset-4 word only: the same bits
         * of words 0 and 2 are other routes of the table at 0x4184BD5C
         * (word 0 bit 1 is route 1), which are latched like every other
         * route. */
        for (i = 1; idx == 1 && i < Z63_NUM_CPU; i++) {
            if (!(value & (1U << i)) || !s->cpu[i] ||
                s->cpu[i]->power_state == PSCI_OFF) {
                continue;
            }
            error_report("Z63_RESET: CPU%u held in reset (+0x%" PRIx64
                         " = 0x%" PRIx64 ", pc=0x%" PRIx64 ")%s", i,
                         (uint64_t)offset, value, z63_current_pc(),
                         CPU(s->cpu[i])->halted ? ", from WFI" :
                         " while running");
            arm_set_cpu_off(i);
            s->release_status &= ~(1U << i);
        }
        return;
    }
    if (idx != 1) {
        return; /* only the offset-4 clear word carries core releases */
    }

    for (i = 1; i < 4; i++) {
        uint32_t magic = 0;
        uint64_t entry = 0;

        if (!(value & (1U << i))) {
            continue;
        }
        cpu_physical_memory_read(Z63_MAILBOX_MAGIC, &magic, sizeof(magic));
        cpu_physical_memory_read(Z63_MAILBOX_ENTRY + (i - 1) * 8, &entry,
                                 sizeof(entry));
        magic = le32_to_cpu(magic);
        entry = le64_to_cpu(entry);

        if (magic != Z63_BOOT_MAGIC || !entry) {
            error_report("Z63_RELEASE CPU%d: bad mailbox magic=0x%08x entry=0x%"
                         PRIx64 " -- stopping", i, magic, entry);
            qemu_system_shutdown_request_with_code(SHUTDOWN_CAUSE_GUEST_PANIC,
                                                   3);
            return;
        }
        if (s->release_status & (1U << i)) {
            /*
             * The firmware now gets far enough to release CPU3 itself.
             *
             * That release is the real RTOS->Linux hand-off; the li-boot
             * path above is a stand-in for it, and it ran earlier because
             * the firmware used to die long before this point. Reaching
             * here is therefore progress, not a fault -- provided the
             * firmware wants CPU3 where the stand-in already put it.
             *
             * So compare, and only stop if they disagree. Restarting CPU3
             * is not an option either way: it is running Linux by now, and
             * resetting its PC would destroy a booted kernel to re-do a
             * hand-off that has already happened.
             */
            if (i == 3 && s->cpu3_entry != 0) {
                static bool reported;

                if (entry == s->cpu3_entry) {
                    if (!reported) {
                        error_report("Z63_RELEASE CPU3: the firmware released "
                                     "it at 0x%" PRIx64 ", which is where "
                                     "-machine cpu3-entry put it. The "
                                     "stand-in was right and CPU3 is left "
                                     "running; the hand-off is now the "
                                     "firmware's own.", entry);
                        reported = true;
                    }
                    continue;
                }
                /*
                 * They disagree, and the firmware's answer is the
                 * interesting one: it asks for CPU3 at the RTOS image
                 * entry, i.e. it is claiming CPU3 as a fourth RTOS core,
                 * not handing it to Linux. So -machine cpu3-entry is
                 * early, and whatever the body really does to start Linux
                 * happens later and by some other means -- that is an open
                 * question, written up in docs/plan.md.
                 *
                 * The stand-in is kept rather than obeyed, because it is
                 * the only thing that gets Linux booted at all today and a
                 * booted Linux is worth more than a tidier hand-off. This
                 * is a DECLARED CHOICE and the one place this board lets a
                 * stand-in outrank the firmware, so it says so every time
                 * and names both addresses.
                 */
                if (!reported) {
                    error_report("Z63_RELEASE CPU3: the firmware asked for "
                                 "0x%" PRIx64 " -- the RTOS image entry, so "
                                 "it wants CPU3 as a fourth RTOS core -- "
                                 "while -machine cpu3-entry already started "
                                 "it at 0x%" PRIx64 " for Linux. DECLARED "
                                 "CHOICE: the stand-in is kept and CPU3 "
                                 "stays in Linux. What the body really does "
                                 "to start Linux is not known; see "
                                 "docs/plan.md. Drop cpu3-entry to watch "
                                 "the firmware's own release instead.",
                                 entry, s->cpu3_entry);
                    reported = true;
                }
                continue;
            }
            error_report("Z63_RELEASE CPU%d released twice -- stopping", i);
            qemu_system_shutdown_request_with_code(SHUTDOWN_CAUSE_GUEST_PANIC,
                                                   3);
            return;
        }
        async_run_on_cpu(CPU(s->cpu[i]), z63_start_secondary,
                         RUN_ON_CPU_HOST_ULONG(entry));
        s->release_status |= 1U << i;
    }
}


void z63_gic_release_ppis_to_nonsecure(unsigned cpu)
{
    const hwaddr sgi = Z63_GIC_REDIST_BASE + (hwaddr)cpu * 0x20000 + 0x10000;
    const uint32_t group1 = 0xffffffffU;   /* IGROUPR0  = 1 for all 32 */
    const uint32_t grpmod = 0x00000000U;   /* IGRPMODR0 = 0 -> Group 1 NS */
    const MemTxAttrs secure = { .secure = 1 };
    MemTxResult r;

    r = address_space_write(&address_space_memory,
                            sgi + Z63_GICR_SGI_IGROUPR0,
                            secure, &group1, sizeof(group1));
    if (r != MEMTX_OK) {
        error_report("Z63_LI_BOOT: GICR_IGROUPR0 for CPU%u did not accept the "
                     "secure hand-over (MemTxResult %d)", cpu, r);
        return;
    }
    r = address_space_write(&address_space_memory,
                            sgi + Z63_GICR_SGI_IGRPMODR0,
                            secure, &grpmod, sizeof(grpmod));
    if (r != MEMTX_OK) {
        error_report("Z63_LI_BOOT: GICR_IGRPMODR0 for CPU%u did not accept the "
                     "secure hand-over (MemTxResult %d)", cpu, r);
        return;
    }
    error_report("Z63_LI_BOOT: CPU%u's 32 SGIs/PPIs moved to Group 1 "
                 "Non-secure from the secure side -- a labelled stand-in for "
                 "the part of mask ROM service 0x082013e0 that hands the "
                 "non-secure core its own interrupts", cpu);
}


/* ------------------------------------------------------------------ */
/* The image window is NOR, and NOR is read-only at run time.          */
/*                                                                    */
/* The eg module is executed in place from this window -- its own      */
/* patcher calls 0x40160000 XIP_BASE -- and the RTOS's initial         */
/* translation table agrees: the 1 GiB block covering 0x40000000 is    */
/* the only one in the whole table with AP=2, EL1 read-only, while     */
/* every DRAM block above 0x800000000 is AP=0.                         */
/*                                                                    */
/* Mapping it as plain RAM let a guest store to 0x4016xxxx succeed     */
/* here and fail on the body, which is the worst kind of difference:   */
/* it only shows up after flashing. A ROM device keeps reads at RAM    */
/* speed, still allows the machine's own memcpy into the backing, and  */
/* stops on a guest write with the offending PC.                       */
/* ------------------------------------------------------------------ */

void z63_image_window_write(void *opaque, hwaddr addr, uint64_t value,
                                   unsigned size)
{
    z63_stop_write("IMAGE-WINDOW (NOR is read-only)",
                   Z63_IMAGE_WINDOW_BASE + addr, size, value);
}


void z63_prop_get_soc_chip_id(Object *obj, Visitor *v, const char *name,
                                     void *opaque, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);
    uint8_t value = s->soc_chip_id;

    visit_type_uint8(v, name, &value, errp);
}


void z63_prop_set_soc_chip_id(Object *obj, Visitor *v, const char *name,
                                     void *opaque, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);
    uint8_t value;

    if (!visit_type_uint8(v, name, &value, errp)) {
        return;
    }
    if (value > 31) {
        error_setg(errp, "soc-chip-id is bits 0..4 of the identity word, "
                         "so it must be 0..31");
        return;
    }
    s->soc_chip_id = value;
}


void z63_prop_set_li_image(Object *obj, const char *value, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    g_free(s->li_image);
    s->li_image = g_strdup(value);
}


void z63_prop_set_nand(Object *obj, const char *value, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    g_free(s->nand_file);
    s->nand_file = g_strdup(value);
}


bool z63_prop_get_noc_windows(Object *obj, Error **errp)
{
    return NIKON_Z63(obj)->noc_windows;
}


void z63_prop_set_noc_windows(Object *obj, bool value, Error **errp)
{
    NIKON_Z63(obj)->noc_windows = value;
}


void z63_prop_set_scanout_dump(Object *obj, const char *value,
                                      Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    g_free(s->scanout_dump);
    s->scanout_dump = g_strdup(value);
}


void z63_prop_set_scanout_live(Object *obj, const char *value,
                                      Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    g_free(s->scanout_live);
    s->scanout_live = g_strdup(value);
}


void z63_prop_set_toplcd_live(Object *obj, const char *value,
                                     Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    g_free(s->toplcd_live);
    s->toplcd_live = g_strdup(value);
}


bool z63_prop_get_service_core_events(Object *obj, Error **errp)
{
    return NIKON_Z63(obj)->service_core_events;
}


void z63_prop_set_service_core_events(Object *obj, bool value,
                                             Error **errp)
{
    NIKON_Z63(obj)->service_core_events = value;
}


bool z63_prop_get_cfexpress(Object *obj, Error **errp)
{
    return NIKON_Z63(obj)->cfexpress;
}


void z63_prop_set_cfexpress(Object *obj, bool value, Error **errp)
{
    NIKON_Z63(obj)->cfexpress = value;
}


/* The slot's detect line, which a run may change: taking the card out and
 * putting it back is the one thing about this slot the firmware watches
 * for by itself. */
bool z63_prop_get_cfexpress_card(Object *obj, Error **errp)
{
    return !NIKON_Z63(obj)->usb.cfexpress_card_out;
}


void z63_prop_set_cfexpress_card(Object *obj, bool value, Error **errp)
{
    NIKON_Z63(obj)->usb.cfexpress_card_out = !value;
}


void z63_prop_set_imu_mg(Object *obj, const char *value, Error **errp)
{
    z63_imu_set_mg(&NIKON_Z63(obj)->imu, value, errp);
}


void z63_prop_set_imu_dps(Object *obj, const char *value, Error **errp)
{
    z63_imu_set_dps(&NIKON_Z63(obj)->imu, value, errp);
}


void z63_prop_get_i2c_ns(Object *obj, Visitor *v, const char *name,
                                void *opaque, Error **errp)
{
    uint32_t value = NIKON_Z63(obj)->i2c.step_ns;

    if (!value) {
        value = Z63_I2C_STEP_NS;
    }
    visit_type_uint32(v, name, &value, errp);
}


void z63_prop_set_i2c_ns(Object *obj, Visitor *v, const char *name,
                                void *opaque, Error **errp)
{
    uint32_t value;

    if (!visit_type_uint32(v, name, &value, errp)) {
        return;
    }
    if (value < 1000 || value > 1000000) {
        error_setg(errp, "i2c-byte-ns: %u is not in 1000..1000000", value);
        return;
    }
    NIKON_Z63(obj)->i2c.step_ns = value;
}


void z63_prop_get_imu_ppm(Object *obj, Visitor *v, const char *name,
                                 void *opaque, Error **errp)
{
    int32_t value = NIKON_Z63(obj)->imu.clock_ppm;

    visit_type_int32(v, name, &value, errp);
}


void z63_prop_set_imu_ppm(Object *obj, Visitor *v, const char *name,
                                 void *opaque, Error **errp)
{
    int32_t value;

    if (!visit_type_int32(v, name, &value, errp)) {
        return;
    }
    if (value < -100000 || value > 100000) {
        error_setg(errp, "imu-clock-ppm: %d is not in -100000..100000", value);
        return;
    }
    NIKON_Z63(obj)->imu.clock_ppm = value;
}


void z63_prop_set_movie_out(Object *obj, const char *value,
                                   Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    g_free(s->movie_out);
    s->movie_out = g_strdup(value);
}


bool z63_prop_get_lens(Object *obj, Error **errp)
{
    return NIKON_Z63(obj)->lens_on;
}


bool z63_prop_get_usb_cable(Object *obj, Error **errp)
{
    return NIKON_Z63(obj)->usb_cable;
}


void z63_prop_set_usb_cable(Object *obj, bool value, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    if (s->usbhost && value != s->usb_cable) {
        error_report("Z63_USB: USB cable %s", value ? "plugged in"
                                                     : "pulled out");
    }
    s->usb_cable = value;
    s->usb_cable_set = true;
}


bool z63_prop_get_body_resume(Object *obj, Error **errp)
{
    return NIKON_Z63(obj)->body_resume;
}


void z63_prop_set_body_resume(Object *obj, bool value, Error **errp)
{
    NIKON_Z63(obj)->body_resume = value;
}


void z63_prop_set_usbip(Object *obj, const char *value, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    g_free(s->usbip);
    s->usbip = g_strdup(value);
}


void z63_prop_set_power_off(Object *obj, const char *value,
                                   Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    if (strcmp(value, "shutdown") && strcmp(value, "continue")) {
        error_setg(errp, "power-off: '%s' is not shutdown or continue",
                   value);
        return;
    }
    g_free(s->power_off);
    s->power_off = g_strdup(value);
}


void z63_prop_set_touch(Object *obj, const char *value, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    if (!s->touch.timer) {
        error_setg(errp, "touch: settable only while the machine runs "
                   "(qom-set /machine touch x:y)");
        return;
    }
    if (!z63_touch_set(&s->touch, value, errp)) {
        return;
    }
    g_free(s->touch_points);
    s->touch_points = g_strdup(value);
}


bool z63_prop_get_audio_codec(Object *obj, Error **errp)
{
    return NIKON_Z63(obj)->audio_codec;
}


void z63_prop_set_audio_codec(Object *obj, bool value, Error **errp)
{
    NIKON_Z63(obj)->audio_codec = value;
}


bool z63_prop_get_storage_caps_stub(Object *obj, Error **errp)
{
    return NIKON_Z63(obj)->storage_caps_stub;
}


void z63_prop_set_storage_caps_stub(Object *obj, bool value,
                                           Error **errp)
{
    NIKON_Z63(obj)->storage_caps_stub = value;
}


bool z63_prop_get_li_wait_ipc(Object *obj, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    return s->li_wait_ipc;
}


void z63_prop_set_li_wait_ipc(Object *obj, bool value, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    s->li_wait_ipc = value;
}


bool z63_prop_get_gfx_skip(Object *obj, Error **errp)
{
    return NIKON_Z63(obj)->gfx_skip_unmodelled;
}


void z63_prop_set_gfx_skip(Object *obj, bool value, Error **errp)
{
    NIKON_Z63(obj)->gfx_skip_unmodelled = value;
}


bool z63_prop_get_image_in_dram(Object *obj, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    return s->image_in_dram;
}


void z63_prop_set_image_in_dram(Object *obj, bool value, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    s->image_in_dram = value;
}


void z63_prop_set_loader(Object *obj, const char *value, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    g_free(s->loader_file);
    s->loader_file = g_strdup(value);
}
