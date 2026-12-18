// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"

Z63DspIpc z63_dspipc[3];

bool z63_dspipc_known(hwaddr off)
{
    hwaddr r;

    if (off == 0x000 || off == Z63_IPCU_STATUS(0) ||
        off == Z63_IPCU_STATUS(1) || off == Z63_IPCU_CLAIMED) {
        return true;
    }
    if (off < Z63_IPCU_MBOX(0) || off >= Z63_IPCU_MBOX(Z63_IPCU_MBOXES)) {
        return false;
    }
    r = (off - Z63_IPCU_MBOX(0)) % 0x80;
    switch (r) {
    case Z63_IPCU_SRC: case Z63_IPCU_MODE: case Z63_IPCU_SEND:
    case Z63_IPCU_DEST: case Z63_IPCU_RACK: case 0x20: case 0x24:
    case 0x28: case 0x30: case Z63_IPCU_ACLR: case Z63_IPCU_ASTAT:
        return true;
    default:
        return r >= Z63_IPCU_DATA && r < Z63_IPCU_DATA + 4 * Z63_IPCU_WORDS;
    }
}

uint32_t *z63_dspipc_reg(Z63DspIpc *d, unsigned k, unsigned r)
{
    return &d->regs[(Z63_IPCU_MBOX(k) + r) / 4];
}

void z63_dspipc_ack_update(Z63DspIpc *d)
{
    uint32_t status = 0;

    for (unsigned k = 0; k < Z63_IPCU_MBOXES && !status; k++) {
        if (*z63_dspipc_reg(d, k, Z63_IPCU_ASTAT)) {
            status = Z63_IPCU_MBOX(k);
        }
    }
    d->regs[Z63_IPCU_STATUS(0) / 4] = status;
    qemu_set_irq(d->irq[0], status != 0);
}

void z63_dspipc_post(Z63DspIpc *d, const uint32_t *w, unsigned n)
{
    unsigned k = Z63_DSPIPC_BOOT_MBOX;

    *z63_dspipc_reg(d, k, Z63_IPCU_SRC) = Z63_DSPIPC_DSP_BIT;
    *z63_dspipc_reg(d, k, Z63_IPCU_DEST) = 1;
    for (unsigned i = 0; i < Z63_IPCU_WORDS; i++) {
        *z63_dspipc_reg(d, k, Z63_IPCU_DATA + 4 * i) = i < n ? w[i] : 0;
    }
    d->regs[Z63_IPCU_STATUS(1) / 4] = Z63_IPCU_MBOX(k);
    qemu_set_irq(d->irq[1], 1);
}

bool z63_dspipc_busy(Z63DspIpc *d)
{
    return d->regs[Z63_IPCU_STATUS(1) / 4] != 0;
}

void z63_dspipc_next(Z63DspIpc *d)
{
    uint32_t w[3];

    if (z63_dspipc_busy(d) || !d->reply_count) {
        return;
    }
    w[0] = d->reply[d->reply_head][0];
    w[1] = 0;
    w[2] = d->reply[d->reply_head][1];
    d->reply_head = (d->reply_head + 1) % ARRAY_SIZE(d->reply);
    d->reply_count--;
    if (d->replied++ < Z63_DSPIPC_NAMED) {
        error_report("Z63_DSPIPC: %s: job %#x (slot %u) finished, result 0, "
                     "nothing written (DECLARED)", d->name, w[0], w[2]);
    }
    z63_dspipc_post(d, w, 3);
}

void z63_dspipc_boot(void *opaque)
{
    Z63DspIpc *d = opaque;
    static const uint32_t ready = 0xffffffff;

    if (z63_dspipc_busy(d)) {
        timer_mod(d->boot_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                  Z63_DSPIPC_BOOT_NS);
        return;
    }
    d->booted = true;
    d->state = Z63_DSP_RUNNING;
    d->reply_count = 0;
    if (d->boots++ < Z63_DSPIPC_NAMED) {
        error_report("Z63_DSPIPC: %s released from reset; its boot message "
                     "(word 0xffffffff, mailbox %u) is DECLARED -- no DSP "
                     "core runs here (nikon-z63-dspipc.h)", d->name,
                     Z63_DSPIPC_BOOT_MBOX);
    }
    z63_dspipc_post(d, &ready, 1);
}

void z63_dspipc_core_write(void *opaque, hwaddr off, uint32_t value)
{
    Z63DspIpc *d = opaque;

    if (off == 0x024 && value == 1) {
        d->booted = false;
        d->state = Z63_DSP_STARTING;
        timer_del(d->boot_timer);
    } else if (off == 0x028 && value == 0 && !d->booted &&
               d->core->words[0x024 / 4] == 1) {
        timer_mod(d->boot_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                  Z63_DSPIPC_BOOT_NS);
    }
}

uint64_t z63_dspipc_read(void *opaque, hwaddr off, unsigned size)
{
    Z63DspIpc *d = opaque;

    if (size != 4 || (off & 3) || !z63_dspipc_known(off)) {
        z63_stop_read(d->name, d->base + off, size);
        return 0;
    }
    if (off == Z63_IPCU_CLAIMED) {
        uint32_t v = 0;

        for (unsigned k = 0; k < Z63_IPCU_MBOXES; k++) {
            v |= (*z63_dspipc_reg(d, k, Z63_IPCU_SRC) != 0) << k;
        }
        return v;
    }
    return d->regs[off / 4];
}

void z63_dspipc_write(void *opaque, hwaddr off, uint64_t value,
                             unsigned size)
{
    Z63DspIpc *d = opaque;
    unsigned k, r;

    if (size != 4 || (off & 3) || !z63_dspipc_known(off) ||
        off == Z63_IPCU_CLAIMED || off == Z63_IPCU_STATUS(0) ||
        off == Z63_IPCU_STATUS(1)) {
        z63_stop_write(d->name, d->base + off, size, value);
        return;
    }
    d->regs[off / 4] = value;
    if (off < Z63_IPCU_MBOX(0)) {
        return;
    }
    k = (off - Z63_IPCU_MBOX(0)) / 0x80;
    r = (off - Z63_IPCU_MBOX(0)) % 0x80;
    switch (r) {
    case Z63_IPCU_SEND:
        if (value & 1) {
            /* The ARM sent; the DSP takes it and acknowledges. */
            uint32_t dest = *z63_dspipc_reg(d, k, Z63_IPCU_DEST);
            uint32_t *w = z63_dspipc_reg(d, k, Z63_IPCU_DATA);

            *z63_dspipc_reg(d, k, Z63_IPCU_ASTAT) = dest ? dest : 1;
            if (d->sent++ < Z63_DSPIPC_NAMED) {
                error_report("Z63_DSPIPC: %s: ARM message on mailbox %u "
                             "(to 0x%x): %08x %08x %08x %08x -- acknowledged "
                             "(DECLARED)", d->name, k, dest,
                             w[0], w[1], w[2], w[3]);
            }
            if (d->reply_count < ARRAY_SIZE(d->reply)) {
                unsigned t = (d->reply_head + d->reply_count) %
                             ARRAY_SIZE(d->reply);

                d->reply[t][0] = w[0];
                d->reply[t][1] = w[3] <= 1 ? w[3] : 0;
                d->reply_count++;
            }
            z63_dspipc_ack_update(d);
            z63_dspipc_next(d);
        }
        break;
    case Z63_IPCU_ACLR:
        *z63_dspipc_reg(d, k, Z63_IPCU_ASTAT) &= ~(uint32_t)value;
        d->acked++;
        z63_dspipc_ack_update(d);
        break;
    case Z63_IPCU_RACK:
        /* The ARM has read a message of the DSP's: the DSP releases it. */
        if (*z63_dspipc_reg(d, k, Z63_IPCU_SRC) == Z63_DSPIPC_DSP_BIT &&
            d->regs[Z63_IPCU_STATUS(1) / 4] == Z63_IPCU_MBOX(k)) {
            memset(z63_dspipc_reg(d, k, 0), 0, 0x80);
            d->regs[Z63_IPCU_STATUS(1) / 4] = 0;
            qemu_set_irq(d->irq[1], 0);
            z63_dspipc_next(d);
        }
        break;
    default:
        break;
    }
}

uint64_t z63_dsp_run_read(void *opaque, hwaddr off, unsigned size)
{
    Z63DspIpc *d = opaque;
    hwaddr addr = d->core->base + Z63_DSP_RUN_OFFSET + off;

    if (size == 4 && off == 0) {
        return d->run;
    }
    if (size == 2 && (off == 0 || off == 2)) {
        return extract32(d->run, 8 * off, 16);
    }
    if (size == 4 && off == Z63_DSP_STATE) {
        return d->state;
    }
    z63_stop_read(d->core->name, addr, size);
    return 0;
}

void z63_dsp_run_write(void *opaque, hwaddr off, uint64_t value,
                              unsigned size)
{
    Z63DspIpc *d = opaque;

    if (size != 4 || off != 0) {
        z63_stop_write(d->core->name, d->core->base + Z63_DSP_RUN_OFFSET + off,
                       size, value);
        return;
    }
    d->run = value;
    if (d->booted) {
        d->state = (value & 1) ? Z63_DSP_RUNNING : Z63_DSP_STOPPED;
    }
    if (d->runs++ < Z63_DSPIPC_NAMED) {
        error_report("Z63_DSPIPC: %s +0x050 = 0x%x: %s at once (DECLARED, "
                     "nikon-z63-dspipc.h)", d->core->name, (uint32_t)value,
                     !d->booted ? "not booted, state unchanged" :
                     (value & 1) ? "running" : "stopped");
    }
}

void z63_dspipc_init(Object *owner, MemoryRegion *sysmem,
                            DeviceState *gic, Z63RegWindow *cores)
{
    for (unsigned i = 0; i < ARRAY_SIZE(z63_dspipc); i++) {
        Z63DspIpc *d = &z63_dspipc[i];

        d->core = &cores[i];
        d->base = cores[i].base + Z63_IPCU_OFFSET;
        d->name = g_strdup_printf("IPCU-0x%" HWADDR_PRIX, d->base);
        d->irq[0] = qdev_get_gpio_in(gic, Z63_GIC_SPI(z63_dspipc_spi[i][0]));
        d->irq[1] = qdev_get_gpio_in(gic, Z63_GIC_SPI(z63_dspipc_spi[i][1]));
        d->boot_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, z63_dspipc_boot, d);
        cores[i].write_hook = z63_dspipc_core_write;
        cores[i].write_hook_opaque = d;
        memory_region_init_io(&d->mr, owner, &z63_dspipc_ops, d, d->name,
                              Z63_IPCU_SIZE);
        memory_region_add_subregion_overlap(sysmem, d->base, &d->mr, 1);
        memory_region_init_io(&d->run_mr, owner, &z63_dsp_run_ops, d,
                              "dsp-run", Z63_DSP_RUN_SIZE);
        memory_region_add_subregion_overlap(sysmem,
                                            cores[i].base + Z63_DSP_RUN_OFFSET,
                                            &d->run_mr, 1);
    }
}
