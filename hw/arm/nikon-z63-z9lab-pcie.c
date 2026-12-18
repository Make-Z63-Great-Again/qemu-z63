// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


bool pcie_wrapper_init_write(NikonZ9State *s, hwaddr addr,
                                    uint64_t value, unsigned size)
{
    /* Native writes at 4028bcac/bd1c/bd60. No retained status or ready bit,
     * no IRQ or transfer. Reads and other values remain strict. */
    if (!s->bootstrap_fixtures || !s->pcie_link_diagnostic_mask || size != 4) {
        return false;
    }
    for (unsigned bank = 0; bank < 2; bank++) {
        hwaddr base = 0x17b00000 + bank * 0x80000;
        if ((addr == base + 0xe4 || addr == base + 0x2e4) && value == 0xfe010000) {
            return true;
        }
        if ((addr == base + 0xe8 || addr == base + 0x2e8) && value == 0xf0000000) {
            return true;
        }
    }
    return false;
}
