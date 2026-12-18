// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"

void z63_ispfam_init(Object *owner, MemoryRegion *sysmem,
                            Z63RegWindow *w)
{
    for (size_t d = 0; d < ARRAY_SIZE(z63_ispfam_devs); d++) {
        const Z63IspFamDev *dev = &z63_ispfam_devs[d];
        uint16_t *offs = g_new(uint16_t, ARRAY_SIZE(z63_dev199_offsets));
        size_t n = 0;

        for (size_t i = 0; i < ARRAY_SIZE(z63_dev199_offsets); i++) {
            if (z63_dev199_offsets[i] < dev->size) {
                offs[n++] = z63_dev199_offsets[i];
            }
        }
        z63_regwindow_init(owner, sysmem, &w[d],
                           g_strdup_printf("ISP-APB-DEV-0x%x", dev->id),
                           dev->base, dev->size, offs, n);
        g_free(offs);
    }
}
