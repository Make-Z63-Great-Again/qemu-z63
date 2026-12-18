// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"


/* The PC of whichever core is making the current access, for diagnostics. */
uint64_t z63_current_pc(void)
{
    CPUState *cs = current_cpu;

    return cs ? ARM_CPU(cs)->env.pc : 0;
}


void z63_counter_write(void *opaque, hwaddr offset, uint64_t value,
                              unsigned size)
{
    if (offset || value != 1) {
        error_report("Z63_COUNTER unmodeled write offset=+0x%" HWADDR_PRIx
                     " value=0x%" PRIx64 " -- stopping", offset, value);
        qemu_system_shutdown_request_with_code(SHUTDOWN_CAUSE_GUEST_PANIC, 3);
        return;
    }
    *(uint32_t *)opaque = value;
}


const MemoryRegionOps z63_counter_ops = {
    .read = z63_latch_read,
    .write = z63_counter_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};


void z63_start_secondary(CPUState *cs, run_on_cpu_data data)
{
    ARMCPU *cpu = ARM_CPU(cs);
    uint64_t entry = data.host_ulong;

    cpu_reset(cs);
    cpu->env.pc = entry;
    cpu->power_state = PSCI_ON;
    cs->halted = false;
    error_report("Z63: released CPU%d at pc=0x%08" PRIx64, cs->cpu_index, entry);
}


uint64_t z63_cpustat_read(void *opaque, hwaddr addr, unsigned size)
{
    NikonZ63State *s = opaque;
    uint32_t value = 0;

    if (addr != Z63_CPUSTAT_WFI || size != 4) {
        z63_stop_read("CPUSTAT", Z63_CPUSTAT_BASE + addr, size);
        return 0;
    }
    for (unsigned i = 0; i < Z63_NUM_CPU; i++) {
        if (!s->cpu[i] || qatomic_read(&CPU(s->cpu[i])->halted) ||
            s->cpu[i]->power_state == PSCI_OFF) {
            value |= 1U << i;
        }
    }
    if (value != s->cpustat_last && s->cpustat_logged < Z63_CPUSTAT_LOGGED) {
        s->cpustat_logged++;
        error_report("Z63_CPUSTAT: cores in WFI or off = 0x%x (pc=0x%" PRIx64
                     ")", value, z63_current_pc());
    }
    s->cpustat_last = value;
    return value;
}


void z63_cpustat_write(void *opaque, hwaddr addr, uint64_t value,
                              unsigned size)
{
    z63_stop_write("CPUSTAT", Z63_CPUSTAT_BASE + addr, size, value);
}


const MemoryRegionOps z63_cpustat_ops = {
    .read = z63_cpustat_read,
    .write = z63_cpustat_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 8 },
};
