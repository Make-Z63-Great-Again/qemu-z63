/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_Z9_PCIE_PUBLIC_H
#define HW_ARM_NIKON_Z9_PCIE_PUBLIC_H

/* SPDX-License-Identifier: GPL-2.0-or-later
 * Opt-in port2 functional DBI/unrolled-ATU adapter for upstream DesignWare.
 * Native initialization matches these interfaces; physical IP identity and
 * Nikon interrupt routing are unproved. No IRQ is wired to a guessed GIC pin.
 */
#define Z9_PCIE_DBI UINT64_C(0x1a800000)
#define Z9_PCIE_ATU (Z9_PCIE_DBI + 0x300000)
#define Z9_PCIE_CPU_WINDOW UINT64_C(0x600000000)

void z9_pcie_intx_update(NikonZ9State *s);

void z9_pcie_intx_input(void *opaque, int pin, int level);

PCIDevice *z9_pcie_root(NikonZ9State *s);

uint32_t z9_pcie_wrapper_link_input(NikonZ9State *s);

uint64_t z9_pcie_dbi_read(void *opaque, hwaddr addr, unsigned size);

void z9_pcie_dbi_write(void *opaque, hwaddr addr, uint64_t value,
                              unsigned size);

bool z9_pcie_atu_select(NikonZ9State *s, hwaddr addr, unsigned size,
                                unsigned *reg, unsigned *selection);

uint64_t z9_pcie_atu_read(void *opaque, hwaddr addr, unsigned size);

void z9_pcie_atu_write(void *opaque, hwaddr addr, uint64_t value,
                              unsigned size);

static const MemoryRegionOps z9_pcie_dbi_ops = {
    .read = z9_pcie_dbi_read, .write = z9_pcie_dbi_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4, .unaligned = true },
    .impl = { .min_access_size = 1, .max_access_size = 4, .unaligned = true },
};

static const MemoryRegionOps z9_pcie_atu_ops = {
    .read = z9_pcie_atu_read, .write = z9_pcie_atu_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4, .unaligned = true },
    .impl = { .min_access_size = 1, .max_access_size = 4, .unaligned = true },
};

/* Native port2 setup4028ca18..cb84 programs local32-bit ATU offsets; the
 * endpoint accessor4028d6e8 uses the separate 0x600000000 CPU aperture.
 * CFG0 addresses the device on this link, without enumerating the synthetic
 * upstream root bridge. Ordinary absolute upstream windows remain available
 * for controlled tests. Physical IP identity/routing are still unproved. */
uint64_t z9_pcie_cpu_access(NikonZ9State *s, hwaddr addr,
                                    uint64_t value, unsigned size, bool write);

uint64_t z9_pcie_cpu_read(void *opaque, hwaddr addr, unsigned size);

void z9_pcie_cpu_write(void *opaque, hwaddr addr, uint64_t value, unsigned size);

static const MemoryRegionOps z9_pcie_cpu_ops = {
    .read = z9_pcie_cpu_read, .write = z9_pcie_cpu_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 8, .unaligned = true },
    .impl = { .min_access_size = 1, .max_access_size = 8, .unaligned = true },
};

bool get_pcie_dbi_model(Object *obj, Error **errp);

void set_pcie_dbi_model(Object *obj, bool value, Error **errp);

bool get_pcie_ram_dma_input(Object *obj, Error **errp);

void set_pcie_ram_dma_input(Object *obj, bool value, Error **errp);

bool get_pcie_image_ram_dma_input(Object *obj, Error **errp);

void set_pcie_image_ram_dma_input(Object *obj, bool value, Error **errp);

bool get_pcie_intx_model(Object *obj, Error **errp);

void set_pcie_intx_model(Object *obj, bool value, Error **errp);

char *get_pcie_dbi_state(Object *obj, Error **errp);

void z9_pcie_init(NikonZ9State *s, MemoryRegion *mem, DeviceState *gic);

#endif /* HW_ARM_NIKON_Z9_PCIE_PUBLIC_H */
