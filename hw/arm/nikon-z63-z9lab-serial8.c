// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"



/* Explicit functional channel2 write-only peer. Firmware-specific descriptor
 * address is external profile input, never baked into this shared device.
 * SPI wire RX zero is discarded by the original request (RX pointer MUST0).
 * This clocks real FIFO words and normal IRQs, never software flags/PC/PCM.
 * The1us delay is functional, not a measured physical clock/codec property. */
void serial8_write_peer_schedule(NikonZ9State *s, unsigned ch)
{
    Z9SerialPIO *p = &s->serial_pio[8];
    if (ch == 8 && s->serial8_write_peer_enabled && !s->serial8_write_peer_fault &&
            p->active && p->tx_queued && p->rx_queued < 64 &&
            !timer_pending(s->serial8_write_peer_timer)) {
        timer_mod(s->serial8_write_peer_timer,
                  qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 1000);
    }
}


void serial8_write_peer_tick(void *opaque)
{
    NikonZ9State *s = opaque;
    Z9SerialPIO *p = &s->serial_pio[8];
    if (!s->serial8_write_peer_enabled || s->serial8_write_peer_fault ||
            !p->active || !p->tx_queued || p->rx_queued == 64) { return; }
    unsigned n = MIN(p->tx_queued, 64 - p->rx_queued);
    uint8_t descriptor[0x68], source[128];
    const char *fault = NULL;
    uint64_t tx = 0, rx = 0;
    unsigned total = 0;
    if (p->word_bits != 8 || s->serial_transfer[8].linked ||
            !(s->serial_config[8][7] & 1)) {
        fault = "unsupported-controller-mode";
    } else if (!dma_ram_range(s, s->serial8_write_peer_descriptor, sizeof(descriptor)) ||
            address_space_read(&address_space_memory, s->serial8_write_peer_descriptor,
                MEMTXATTRS_UNSPECIFIED, descriptor, sizeof(descriptor)) != MEMTX_OK) {
        fault = "descriptor-outside-ram";
    } else {
        tx = ldq_le_p(descriptor + 0x20);
        rx = ldq_le_p(descriptor + 0x30);
        total = ldl_le_p(descriptor + 0x28);
        if (ldl_le_p(descriptor + 8) != 8 || rx || !tx || (tx & 1) ||
                !total || total > 65536 || p->clocked > total ||
                n > total - p->clocked ||
                !dma_ram_range(s, tx, (uint64_t)total * 2)) {
            fault = "not-bounded-discarded-rx-request";
        } else if (n > s->serial8_write_peer_limit - s->serial8_write_peer_words) {
            fault = "explicit-word-budget-exhausted";
        } else if (address_space_read(&address_space_memory, tx + 2 * p->clocked,
                MEMTXATTRS_UNSPECIFIED, source, n * 2) != MEMTX_OK) {
            fault = "original-source-read-failed";
        } else {
            for (unsigned i = 0; i < n; i++) {
                if ((lduw_le_p(source + 2 * i) & 255) !=
                        (p->tx[(p->tx_head + i) % ARRAY_SIZE(p->tx)] & 255)) {
                    fault = "fifo-differs-from-original-source";
                    break;
                }
            }
        }
    }
    if (fault) {
        s->serial8_write_peer_fault = fault;
        fprintf(stderr, "Z9_SERIAL8_WRITE_PEER rejected=%s; no clocks or success\n", fault);
        return;
    }
    char clocks[2 + 64 * 4 + 1];
    clocks[0] = '8'; clocks[1] = ':';
    memset(clocks + 2, '0', n * 4); clocks[2 + n * 4] = 0;
    Error *error = NULL;
    set_serial_clock(OBJECT(s), clocks, &error);
    if (error) {
        error_free(error);
        s->serial8_write_peer_fault = "existing-clock-rejected";
        return;
    }
    /* Source was independently checked against every actual FIFO word;
     * hash the separately encoded wire output, not a copied source buffer. */
    uint8_t wire[128];
    for (unsigned i = 0; i < n * 2; i++) {
        wire[i] = (g_ascii_xdigit_value(s->serial_last_tx[i * 2]) << 4) |
                   g_ascii_xdigit_value(s->serial_last_tx[i * 2 + 1]);
    }
    /* Descriptor containers are16-bit, but only the low8 bits go on wire. */
    for (unsigned i=0;i<n;i++) { source[2*i+1]=0; }
    g_checksum_update(s->serial8_write_peer_source_hash, source, n * 2);
    g_checksum_update(s->serial8_write_peer_wire_hash, wire, n * 2);
    s->serial8_write_peer_words += n;
    s->serial8_write_peer_batches++;
    serial8_write_peer_schedule(s, 8);
}
