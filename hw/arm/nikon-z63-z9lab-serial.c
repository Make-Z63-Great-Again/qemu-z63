// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


bool serial_refill(NikonZ9State *s, unsigned ch)
{
    Z9SerialTransfer *t = &s->serial_transfer[ch];
    unsigned before = t->sent;
    while (t->queued < ARRAY_SIZE(t->tx_fifo) && t->sent < t->units) {
        uint8_t word[2];
        if (address_space_read(&address_space_memory, t->src + 2 * t->sent,
                              MEMTXATTRS_UNSPECIFIED, word, 2) != MEMTX_OK) {
            return false;
        }
        t->tx_fifo[(t->head + t->queued) % ARRAY_SIZE(t->tx_fifo)] =
            word[0] | ((uint16_t)word[1] << 8);
        t->queued++;
        t->sent++;
    }
    if (t->sent != before) {
        pdma_progress(s, t->txch, t->units - t->sent);
    }
    return true;
}


void serial_pio_update(NikonZ9State *s, unsigned ch)
{
    Z9SerialPIO *p = &s->serial_pio[ch];
    uint32_t conditions = 0;
    unsigned rx_threshold = s->serial_config[ch][8] & 255;
    unsigned tx_threshold = (s->serial_config[ch][8] >> 8) & 255;
    if (p->active) {
        /* 40c15090 consumes interrupt bit1 as TX, bit2 as RX; bit7 is
         * an error, NOT RX completion. Threshold events latch until +28
         * W1C and rearm on a later false->true condition. Functional model;
         * exact edge/level timing is not a measured hardware property. */
        conditions = (!p->tx_queued ? 1 : 0) |
                     (p->tx_queued <= tx_threshold ? 2 : 0) |
                     (p->rx_queued && p->rx_queued >= MAX(1, rx_threshold) ? 4 : 0);
    }
    p->pending |= conditions & ~p->conditions;
    p->conditions = conditions;
    qemu_set_irq(s->serial_irq[ch], p->active &&
                 (p->pending & s->serial_config[ch][9]));
}


void serial_abort(NikonZ9State *s, unsigned ch)
{
    if (ch == 8 && s->serial8_write_peer_timer) { timer_del(s->serial8_write_peer_timer); }
    if (ch == 2 && s->serial_write_peer_timer) { timer_del(s->serial_write_peer_timer); }
    memset(&s->serial_pio[ch], 0, sizeof(s->serial_pio[ch]));
    qemu_set_irq(s->serial_irq[ch], 0);
    Z9SerialTransfer *t = &s->serial_transfer[ch];
    if (t->linked) {
        /* Preserve already-transferred RAM and latched completion status.
         * A cancelled transfer never creates a success or another IRQ. */
        s->peripheral24[t->txch][0] &= ~0x80000000u;
        s->peripheral24[t->rxch][0] &= ~0x80000000u;
        memset(t, 0, sizeof(*t));
    }
}


void serial_write_peer_schedule(NikonZ9State *s, unsigned ch)
{
    serial8_write_peer_schedule(s, ch);
    Z9SerialPIO *p = &s->serial_pio[2];
    if (ch == 2 && s->serial_write_peer_enabled && !s->serial_write_peer_fault &&
            p->active && p->tx_queued && p->rx_queued < 64 &&
            !timer_pending(s->serial_write_peer_timer)) {
        timer_mod(s->serial_write_peer_timer,
                  qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 1000);
    }
}


void serial_write_peer_tick(void *opaque)
{
    NikonZ9State *s = opaque;
    Z9SerialPIO *p = &s->serial_pio[2];
    if (!s->serial_write_peer_enabled || s->serial_write_peer_fault ||
            !p->active || !p->tx_queued || p->rx_queued == 64) { return; }
    unsigned n = MIN(p->tx_queued, 64 - p->rx_queued);
    uint8_t descriptor[0x68], source[128], packet[4];
    const char *fault = NULL;
    uint64_t tx = 0, rx = 0;
    unsigned total = 0;
    if (p->word_bits != 16 || s->serial_transfer[2].linked ||
            !(s->serial_config[2][7] & 1)) {
        fault = "unsupported-controller-mode";
    } else if (!dma_ram_range(s, s->serial_write_peer_descriptor, sizeof(descriptor)) ||
            address_space_read(&address_space_memory, s->serial_write_peer_descriptor,
                MEMTXATTRS_UNSPECIFIED, descriptor, sizeof(descriptor)) != MEMTX_OK) {
        fault = "descriptor-outside-ram";
    } else {
        tx = ldq_le_p(descriptor + 0x20);
        rx = ldq_le_p(descriptor + 0x30);
        total = ldl_le_p(descriptor + 0x28);
        if (ldl_le_p(descriptor + 8) != 2 || (rx && !s->audio_register_retention) || !tx || (tx & 1) ||
                !total || total > 65536 || p->clocked > total ||
                n > total - p->clocked ||
                !dma_ram_range(s, tx, (uint64_t)total * 2)) {
            fault = "not-bounded-discarded-rx-request";
        } else if (n > s->serial_write_peer_limit - s->serial_write_peer_words) {
            fault = "explicit-word-budget-exhausted";
        } else if (address_space_read(&address_space_memory, tx + 2 * p->clocked,
                MEMTXATTRS_UNSPECIFIED, source, n * 2) != MEMTX_OK) {
            fault = "original-source-read-failed";
        } else {
            for (unsigned i = 0; i < n; i++) {
                if (lduw_le_p(source + 2 * i) !=
                        p->tx[(p->tx_head + i) % ARRAY_SIZE(p->tx)]) {
                    fault = "fifo-differs-from-original-source";
                    break;
                }
            }
        }
    }
    if (!fault && s->audio_register_retention) {
        if (total>2 || (rx && ((rx & 1) || ldl_le_p(descriptor+0x38)!=2 ||
                !dma_ram_range(s,rx,4))) ||
                address_space_read(&address_space_memory,tx,MEMTXATTRS_UNSPECIFIED,packet,total*2)!=MEMTX_OK ||
                !audio_register_packet(s,packet,total,rx!=0,false)) {
            fault="unsupported-audio-register-packet";
        }
    }
    if (fault) {
        s->serial_write_peer_fault = fault;
        fprintf(stderr, "Z9_SERIAL_WRITE_PEER rejected=%s; no clocks or success\n", fault);
        return;
    }
    char clocks[2 + 64 * 4 + 1];
    clocks[0] = '2'; clocks[1] = ':';
    memset(clocks + 2, '0', n * 4); clocks[2 + n * 4] = 0;
    if (rx) {
        uint16_t response=GPOINTER_TO_UINT(g_hash_table_lookup(s->audio_register_map,GUINT_TO_POINTER(s->audio_register_address)));
        for (unsigned i=0;i<n;i++) {
            uint16_t word=p->clocked+i==1 ? response : 0;
            snprintf(clocks+2+i*4,5,"%02x%02x",word&255,word>>8);
        }
    }
    Error *error = NULL;
    set_serial_clock(OBJECT(s), clocks, &error);
    if (error) {
        error_free(error);
        s->serial_write_peer_fault = "existing-clock-rejected";
        return;
    }
    /* Source was independently checked against every actual FIFO word;
     * hash the separately encoded wire output, not a copied source buffer. */
    uint8_t wire[128];
    for (unsigned i = 0; i < n * 2; i++) {
        wire[i] = (g_ascii_xdigit_value(s->serial_last_tx[i * 2]) << 4) |
                   g_ascii_xdigit_value(s->serial_last_tx[i * 2 + 1]);
    }
    if (s->audio_register_retention && p->clocked==total) {
        audio_register_packet(s,packet,total,rx!=0,true);
    }
    g_checksum_update(s->serial_write_peer_source_hash, source, n * 2);
    g_checksum_update(s->serial_write_peer_wire_hash, wire, n * 2);
    s->serial_write_peer_words += n;
    s->serial_write_peer_batches++;
    serial_write_peer_schedule(s, 2);
}
