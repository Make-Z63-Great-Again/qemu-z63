// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


void clock_update_irq(NikonZ9State *s)
{
    qemu_set_irq(s->clock_irq,
                 !!(s->syscon[0x800c / 4] & s->syscon[0x8008 / 4] & 0x30));
}
