// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


bool control1380_read(NikonZ9State *s, hwaddr addr, unsigned size,
                             uint64_t *value)
{
    if (!s->control1380_model || !s->control1380_input_valid || size != 4) {
        return false;
    }
    for (unsigned i = 0; i < 4; i++) {
        if (addr == control1380_status[i]) {
            *value = (s->control1380_busy >> i) & 1;
            s->control1380_reads[i]++;
            return true;
        }
    }
    return false;
}
