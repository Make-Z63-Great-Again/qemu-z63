// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"

void z63_wlsd_init(Object *owner, MemoryRegion *sysmem,
                          DeviceState *gic, Z63RegWindow *vendor)
{
    DeviceState *sd = qdev_new(TYPE_SYSBUS_SDHCI);

    qdev_prop_set_uint8(sd, "sd-spec-version", 3);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(sd), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(sd), 0, Z63_WLSD_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(sd), 0,
                       qdev_get_gpio_in(gic, Z63_GIC_SPI(Z63_WLSD_SPI)));
    z63_regwindow_init(owner, sysmem, vendor, "WLSD-VENDOR",
                       Z63_WLSD_BASE + Z63_WLSD_STD, Z63_WLSD_VENDOR,
                       z63_wlsd_vendor_offsets,
                       ARRAY_SIZE(z63_wlsd_vendor_offsets));
}
