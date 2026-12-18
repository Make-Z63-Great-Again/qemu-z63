// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


/* Captured objects a02cac4f8 + ch*0x40; native setup 40c0a440.
 * Only parameter retention here; no DSP core, ready bit or command execution. */
int dsp_init_channel(NikonZ9State *s, hwaddr addr, unsigned size)
{
    static const hwaddr bases[] = { 0x1c800000, 0x1d800000, 0x1fc00000 };
    if (!s->bootstrap_fixtures || size != 4 || (addr & 3)) {
        return -1;
    }
    for (int ch = 0; ch < ARRAY_SIZE(bases); ch++) {
        if (addr >= bases[ch] && addr <= bases[ch] + 0x40) {
            unsigned off = addr - bases[ch];
            if (off == 0 || off == 4 || off == 8 || off == 0x20 ||
                off == 0x24 || off == 0x28 || off == 0x40) {
                return ch;
            }
        }
    }
    return -1;
}
