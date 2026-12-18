// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


bool bus_retention(hwaddr addr, unsigned size)
{
    return size == 8 && addr >= 0x14000000 && addr < 0x14200000 &&
           ((addr & 0x3fff) == 0x3f60 || (addr & 0x3fff) == 0x3f68);
}
