// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"

uint32_t *z63_sio_reg(Z63Sio *s, unsigned inst, unsigned off)
{
    return &s->win.words[(inst * Z63_SPI_STRIDE + off) / 4];
}

void z63_sio_update(Z63Sio *s, unsigned inst)
{
    Z63SioPio *p = &s->pio[inst];
    uint32_t thr = *z63_sio_reg(s, inst, 0x4c);
    unsigned rx_thr = thr & 0xff, tx_thr = (thr >> 8) & 0xff;
    uint32_t c = 0;

    if (p->active) {
        c = (!p->tx_queued ? 1 : 0) |
            (p->tx_queued <= tx_thr ? 2 : 0) |
            (p->rx_queued && p->rx_queued >= MAX(1u, rx_thr) ? 4 : 0);
    }
    p->pending |= c & ~p->conditions;
    p->conditions = c;
    qemu_set_irq(s->irq[inst], p->active &&
                 (p->pending & *z63_sio_reg(s, inst, 0x20)));
}

void z63_sio_dma_pump(Z63Sio *s, unsigned inst)
{
    Z63SioPio *p = &s->pio[inst];
    unsigned received = p->received, sent = p->sent;

    while (p->rx_queued && p->received < p->units) {
        uint8_t b[2] = { p->rx[p->rx_head], p->rx[p->rx_head] >> 8 };

        cpu_physical_memory_write(p->dst + 2 * p->received, b, 2);
        p->rx_head = (p->rx_head + 1) % Z63_SIO_FIFO;
        p->rx_queued--;
        p->received++;
    }
    while (p->tx_queued < Z63_SIO_FIFO && p->sent < p->units) {
        uint8_t b[2];

        cpu_physical_memory_read(p->src + 2 * p->sent, b, 2);
        p->tx[(p->tx_head + p->tx_queued) % Z63_SIO_FIFO] = b[0] | (b[1] << 8);
        p->tx_queued++;
        p->sent++;
    }
    if (p->sent != sent) {
        z63_hdmac_progress(s->hdmac, p->txch, p->units - p->sent);
    }
    if (p->received != received) {
        z63_hdmac_progress(s->hdmac, p->rxch, p->units - p->received);
    }
}

unsigned z63_sio_clock(Z63Sio *s, unsigned inst, unsigned max,
                              uint16_t (*fn)(void *, unsigned, uint16_t),
                              void *opaque)
{
    Z63SioPio *p = &s->pio[inst];
    unsigned n = 0;

    while (p->active && n < max && p->tx_queued &&
           p->rx_queued < Z63_SIO_FIFO) {
        uint16_t out = p->tx[p->tx_head];

        p->tx_head = (p->tx_head + 1) % Z63_SIO_FIFO;
        p->tx_queued--;
        p->rx[(p->rx_head + p->rx_queued) % Z63_SIO_FIFO] = fn(opaque, inst, out);
        p->rx_queued++;
        n++;
    }
    if (n && p->dma) {
        z63_sio_dma_pump(s, inst);
    }
    if (n) {
        z63_sio_update(s, inst);
    }
    if (n && p->dma) {
        z63_sio_kick(s, inst);          /* the rest of the transfer */
    }
    return n;
}

void z63_sio_kick(Z63Sio *s, unsigned inst)
{
    if (!s->pio[inst].active || !s->pio[inst].tx_queued ||
        s->pio[inst].rx_queued >= Z63_SIO_FIFO) {
        return;
    }
    if (s->kick[inst]) {
        s->kick[inst](s->kick_opaque[inst], inst);
    } else if (!s->idle_reported[inst]) {
        s->idle_reported[inst] = true;
        error_report("Z63_SIO: instance %u has TX words and no peer to clock "
                     "them; the transfer waits (first word 0x%x, pc=0x%"
                     PRIx64 "); see nikon-z63-sio.h", inst,
                     s->pio[inst].tx[s->pio[inst].tx_head], z63_current_pc());
    }
}

uint64_t z63_sio_read(void *opaque, hwaddr addr, unsigned size)
{
    Z63Sio *s = opaque;
    unsigned inst = addr / Z63_SPI_STRIDE, off = addr % Z63_SPI_STRIDE;
    Z63SioPio *p = &s->pio[inst];

    if (!z63_regwindow_has(&s->win, addr, size)) {
        return z63_regwindow_read(&s->win, addr, size);
    }
    switch (off) {
    case 0x04:
        if (p->active && p->rx_queued) {
            uint16_t v = p->rx[p->rx_head];

            p->rx_head = (p->rx_head + 1) % Z63_SIO_FIFO;
            p->rx_queued--;
            z63_sio_update(s, inst);
            z63_sio_kick(s, inst);
            return v;
        }
        break;
    case 0x14:
        if (p->active) {
            return (!p->rx_queued ? 0x20 : 0) |
                   (p->tx_queued == Z63_SIO_FIFO ? 0x10 : 0) |
                   (!p->tx_queued ? 0x04 : 0);
        }
        break;
    case 0x24:
        return p->pending;
    case 0x48:
        return Z63_SIO_FIFO;
    }
    return z63_regwindow_read(&s->win, addr, size);
}

void z63_sio_write(void *opaque, hwaddr addr, uint64_t value,
                          unsigned size)
{
    Z63Sio *s = opaque;
    unsigned inst = addr / Z63_SPI_STRIDE, off = addr % Z63_SPI_STRIDE;
    Z63SioPio *p = &s->pio[inst];
    uint32_t old;

    if (!z63_regwindow_has(&s->win, addr, size)) {
        z63_regwindow_write(&s->win, addr, value, size);
        return;
    }
    old = *z63_sio_reg(s, inst, off);
    z63_regwindow_write(&s->win, addr, value, size);

    switch (off) {
    case 0x00:
        if (p->active && p->tx_queued < Z63_SIO_FIFO) {
            p->tx[(p->tx_head + p->tx_queued) % Z63_SIO_FIFO] = value;
            p->tx_queued++;
            z63_sio_update(s, inst);
            z63_sio_kick(s, inst);
        }
        break;
    case 0x20:
    case 0x4c:
        z63_sio_update(s, inst);
        break;
    case 0x28:
        p->pending &= ~(uint32_t)value;
        z63_sio_update(s, inst);
        break;
    case 0x3c:
        if ((value & 1) && !(old & 1)) {
            if (*z63_sio_reg(s, inst, 0x0c) & 0x400) {
                Z63SioPio next = { .active = true, .dma = true };
                const char *why = s->hdmac ? NULL : "no HDMAC";

                if (!why) {
                    why = z63_hdmac_pair(s->hdmac,
                                         Z63_SPI_BASE + inst * Z63_SPI_STRIDE,
                                         &next.txch, &next.rxch, &next.units,
                                         &next.src, &next.dst);
                }
                if (why) {
                    if (s->dma_refused[inst] < Z63_SIO_DMA_REPORTS) {
                        s->dma_refused[inst]++;
                        error_report("Z63_SIO: instance %u enabled in DMA "
                                     "mode, but %s -- the transfer waits "
                                     "(pc=0x%" PRIx64 "); see "
                                     "nikon-z63-sio.h", inst, why,
                                     z63_current_pc());
                    }
                } else {
                    *p = next;
                    z63_sio_dma_pump(s, inst);
                    if (s->dma_reported[inst] < Z63_SIO_DMA_REPORTS) {
                        s->dma_reported[inst]++;
                        error_report("Z63_SIO: instance %u in DMA mode: "
                                     "%u words, HDMAC channels %u/%u, "
                                     "buffers 0x%" HWADDR_PRIx " / 0x%"
                                     HWADDR_PRIx, inst, next.units,
                                     next.txch, next.rxch, next.src,
                                     next.dst);
                    }
                }
            } else {
                memset(p, 0, sizeof(*p));
                p->active = true;
            }
        } else if (!(value & 1) && (old & 1)) {
            if (p->dma && p->received < p->units) {
                /* Cancelled: no completion, the channels stop (z9's
                 * serial_abort). */
                z63_hdmac_ch(s->hdmac, p->txch)[0] &= ~Z63_HDMAC_A_EB;
                z63_hdmac_ch(s->hdmac, p->rxch)[0] &= ~Z63_HDMAC_A_EB;
            }
            memset(p, 0, sizeof(*p));
        }
        z63_sio_update(s, inst);
        z63_sio_kick(s, inst);
        break;
    }
}

uint16_t z63_sio_sink_word(void *opaque, unsigned inst, uint16_t out)
{
    Z63Sio *s = opaque;
    unsigned n = s->sink_words[inst]++;

    if (n < Z63_SIO_SINK_LOG) {
        error_report("Z63_SIO: sink %u word %u: 0x%03x", inst, n, out);
    } else if (n == Z63_SIO_SINK_LOG) {
        error_report("Z63_SIO: sink %u: further words not logged", inst);
    }
    return 0;
}

void z63_sio_sink_clock(void *opaque)
{
    Z63Sio *s = opaque;

    for (unsigned i = 0; i < Z63_SPI_INST; i++) {
        if (s->sink_timer[i] && !timer_pending(s->sink_timer[i]) &&
            s->pio[i].tx_queued) {
            z63_sio_clock(s, i, Z63_SIO_FIFO, z63_sio_sink_word, s);
        }
    }
}

void z63_sio_sink_kick(void *opaque, unsigned inst)
{
    Z63Sio *s = opaque;
    unsigned words = s->pio[inst].tx_queued;

    if (!timer_pending(s->sink_timer[inst])) {
        timer_mod(s->sink_timer[inst], qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                  (int64_t)words * Z63_SIO_SINK_NS);
    }
}

void z63_sio_sinks(Z63Sio *s, const char *list)
{
    g_auto(GStrv) parts = g_strsplit_set(list ? list : "", ",:", -1);

    for (char **p = parts; *p; p++) {
        unsigned long inst;

        if (!**p) {
            continue;
        }
        if (qemu_strtoul(*p, NULL, 0, &inst) || inst >= Z63_SPI_INST ||
            s->kick[inst]) {
            error_report("Z63_SIO: sio-sink: '%s' is not a free serial "
                         "instance", *p);
            exit(1);
        }
        s->sink_timer[inst] = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                           z63_sio_sink_clock, s);
        s->kick[inst] = z63_sio_sink_kick;
        s->kick_opaque[inst] = s;
        error_report("Z63_SIO: write-only sink on serial instance %lu -- "
                     "words out are logged, zero words come back; see "
                     "nikon-z63-sio.h (-machine sio-sink=)", inst);
    }
}

void z63_sio_init(Object *owner, MemoryRegion *sysmem,
                         DeviceState *gic, Z63Sio *s)
{
    Z63RegWindow *w = &s->win;
    unsigned size = (unsigned)Z63_SPI_INST * Z63_SPI_STRIDE;

    /* The storage half, exactly as z63_regwindow_init_strided builds it,
     * but behind this file's ops instead of the plain ones. */
    w->name = "SPI-BUS";
    w->base = Z63_SPI_BASE;
    w->size = size;
    w->stride = Z63_SPI_STRIDE;
    w->words = g_new0(uint32_t, size / 4);
    w->modelled = bitmap_new(Z63_SPI_STRIDE / 4);
    for (size_t i = 0; i < ARRAY_SIZE(z63_spibus_offsets); i++) {
        set_bit(z63_spibus_offsets[i] / 4, w->modelled);
    }
    for (unsigned i = 0; i < Z63_SPI_INST; i++) {
        s->irq[i] = qdev_get_gpio_in(gic, Z63_GIC_SPI(Z63_SPI_SPI_0 + i));
    }
    memory_region_init_io(&s->mr, owner, &z63_sio_ops, s, "SPI-BUS", size);
    memory_region_add_subregion(sysmem, Z63_SPI_BASE, &s->mr);
}
