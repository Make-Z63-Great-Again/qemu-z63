// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"

size_t z63_yuvcomp_offsets(uint16_t *out, size_t max)
{
    size_t n = 0;

    for (size_t i = 0; i < ARRAY_SIZE(z63_yuvcomp_top) && n < max; i++) {
        out[n++] = z63_yuvcomp_top[i];
    }
    for (unsigned k = 0; k < 4; k++) {
        unsigned g = 0x1000 + 0x400 * k;

        for (size_t i = 0; i < ARRAY_SIZE(z63_yuvcomp_group) && n < max;
             i++) {
            out[n++] = g + z63_yuvcomp_group[i];
        }
        for (unsigned u = 0x200; u <= 0x300; u += 0x100) {
            for (size_t i = 0; i < ARRAY_SIZE(z63_yuvcomp_sub) && n < max;
                 i++) {
                out[n++] = g + u + z63_yuvcomp_sub[i];
            }
        }
    }
    return n;
}
