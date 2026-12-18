// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"

Object * z63_z9lab;

bool z63_z9lab_pcie;

unsigned long * z63_z9lab_named;

bool z63_z9lab_range(hwaddr addr)
{
    if (addr >= Z63_Z9LAB_MIO_LO && addr < Z63_Z9LAB_MIO_HI) {
        return true;
    }
    if (z63_z9lab_pcie && addr >= Z63_Z9LAB_PCIEW_LO &&
        addr < Z63_Z9LAB_PCIEW_HI) {
        return true;                /* the PCIe link wrappers */
    }
    if (addr >= Z63_Z9LAB_VRES_LO && addr < Z63_Z9LAB_VRES_HI) {
        return true;                /* video reset / peripheral select */
    }
    return addr >= Z63_Z9LAB_LO && addr < Z63_Z9LAB_HI &&
           !(addr >= 0x15480000 && addr < 0x154c0000) &&
           !(addr >= 0x15540000 && addr < 0x15560000);
}

void z63_z9lab_name(hwaddr addr, bool write, uint64_t value)
{
    unsigned capture = (Z63_Z9LAB_HI - Z63_Z9LAB_LO) >> 12;
    unsigned mio = (Z63_Z9LAB_MIO_HI - Z63_Z9LAB_MIO_LO) >> 12;
    unsigned vres = (Z63_Z9LAB_VRES_HI - Z63_Z9LAB_VRES_LO) >> 12;
    unsigned page = addr >= Z63_Z9LAB_PCIEW_LO ?
                        capture + mio + vres +
                        ((addr - Z63_Z9LAB_PCIEW_LO) >> 12) :
                    addr >= Z63_Z9LAB_LO ? (addr - Z63_Z9LAB_LO) >> 12 :
                    addr >= Z63_Z9LAB_MIO_LO ?
                        capture + ((addr - Z63_Z9LAB_MIO_LO) >> 12) :
                    capture + mio + ((addr - Z63_Z9LAB_VRES_LO) >> 12);

    if (!test_and_set_bit(page, z63_z9lab_named)) {
        error_report("Z63_Z9LAB: page 0x%" HWADDR_PRIx " answered by "
                     "../z9-qemu's model (first: %s 0x%" HWADDR_PRIx
                     " = 0x%" PRIx64 ", pc=0x%" PRIx64 ")",
                     addr & ~(hwaddr)0xfff, write ? "write" : "read", addr,
                     value, current_cpu ? ARM_CPU(current_cpu)->env.pc : 0);
    }
}

bool z63_front_read(hwaddr addr, unsigned size, uint64_t *value)
{
    if (!z63_z9lab || !z63_z9lab_range(addr) ||
        !z63_z9lab_read(z63_z9lab, addr, size, value)) {
        return false;
    }
    z63_z9lab_name(addr, false, *value);
    return true;
}

bool z63_front_write(hwaddr addr, uint64_t value, unsigned size)
{
    if (!z63_z9lab || !z63_z9lab_range(addr) ||
        !z63_z9lab_write(z63_z9lab, addr, value, size)) {
        return false;
    }
    z63_z9lab_name(addr, true, value);
    return true;
}

bool z63_z9lab_init(Object *owner, DeviceState *gic, uint64_t ram_size,
                           MemoryRegion *dram, MemoryRegion *buffer_ext,
                           bool cfexpress, const char *props,
                           const char *raw, Error **errp)
{
    g_autofree char *all = g_strdup_printf("%s;%sstatistics-raw=%s",
                                           props && *props ? props :
                                           z63_z9lab_default_props,
                                           cfexpress ?
                                           z63_z9lab_cfexpress_props : "",
                                           raw ? raw : "");

    if (!raw || !*raw) {
        error_setg(errp, "z9-capture=on needs z9-capture-raw=<NZ9RAW1 file> "
                   "(z63-tools/make_raw.py writes one)");
        return false;
    }
    z63_z9lab = z63_z9lab_new(owner, gic, ram_size, dram, buffer_ext, all,
                              errp);
    if (!z63_z9lab) {
        return false;
    }
    z63_z9lab_pcie = cfexpress;
    z63_z9lab_named = bitmap_new(Z63_Z9LAB_PAGES);
    return true;
}
