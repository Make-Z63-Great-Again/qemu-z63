// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


bool ipu_init_write(NikonZ9State *s, hwaddr addr, uint64_t value,
                           unsigned size)
{
    if (!s->bootstrap_fixtures || size != 4 || (addr & 3) ||
        addr < 0x15d80000 || addr >= 0x15d800a0) {
        return false;
    }
    unsigned off = addr - 0x15d80000;
    switch (off) {
    case 0x10:
        if (value != 0x1c04) {
            return false; /* exact observed FIFO threshold setup */
        }
        break;
    case 0x18:
        return value == UINT32_MAX || !(value & ~UINT32_C(0x3f));
    case 0x1c:
        if (value & ~UINT32_C(0x3f)) {
            return false;
        }
        break;
    case 0x20:
        if (value != 0x4e20) {
            return false; /* observed timeout setting, no clock measured */
        }
        break;
    case 0x84:
        if (value > 1) {
            return false;
        }
        break;
    case 0x88: case 0x94:
        if (value > 15) {
            return false; /* high four bits of the original 36-bit windows */
        }
        /* fall through */
    case 0x8c: case 0x90: case 0x98: case 0x9c:
        if (s->ipu_config[0x84 / 4] != 1) {
            return false;
        }
        break;
    default:
        return false;
    }
    s->ipu_config[off / 4] = value;
    fprintf(stderr, "Z9_IPU_INIT offset=%x value=%x; no command execution\n",
            off, (uint32_t)value);
    return true;
}
