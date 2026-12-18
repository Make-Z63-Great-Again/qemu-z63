// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"


/* ------------------------------------------------------------------ */
/* Configuration bank at 0x0d157000                                    */
/*                                                                    */
/* 40c2f024 works on +0x010: it reads the word, ORs in bit 0 and        */
/* writes it back, then does the same to +0x004, and folds two bits of  */
/* its argument into +0x008. 40c2f088 and 40c2f0ac do the same around   */
/* +0x790 and +0x794. Those read-modify-write sequences only behave if  */
/* the read returns what was last written, so this is plain storage     */
/* with no seed value: a word that was never written reads back 0, and  */
/* the model does not claim that 0 is what silicon reports.             */
/* ------------------------------------------------------------------ */

bool z63_cfg7_is_word(hwaddr addr)
{
    switch (addr) {
    case 0x010: case 0x014: case 0x018:
    case 0x790: case 0x794:
        return true;
    default:
        return false;
    }
}


uint64_t z63_cfg7_read(void *opaque, hwaddr addr, unsigned size)
{
    NikonZ63State *s = opaque;

    if (size != 4 || (addr & 3) || !z63_cfg7_is_word(addr)) {
        z63_stop_read("CFG7", Z63_CFG7_BASE + addr, size);
        return 0;
    }
    return s->cfg7_words[addr / 4];
}


void z63_cfg7_write(void *opaque, hwaddr addr, uint64_t value,
                           unsigned size)
{
    NikonZ63State *s = opaque;

    if (size != 4 || (addr & 3) || !z63_cfg7_is_word(addr)) {
        z63_stop_write("CFG7", Z63_CFG7_BASE + addr, size, value);
        return;
    }
    s->cfg7_words[addr / 4] = value;
}


const MemoryRegionOps z63_cfg7_ops = {
    .read = z63_cfg7_read,
    .write = z63_cfg7_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};
