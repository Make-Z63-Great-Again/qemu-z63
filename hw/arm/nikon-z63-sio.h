/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_Z63_SIO_PUBLIC_H
#define HW_ARM_NIKON_Z63_SIO_PUBLIC_H

/*
 * Nikon Z 6III -- programmed-I/O behaviour of the serial-bus controllers.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The twelve controllers at 0x0e700000 (nikon-z63-spibus.h) have been a
 * register file: every offset the drivers name is storage, anything else
 * stops. That was enough while nothing waited on a transfer. The external
 * MCU does: it is wired to instances 0 and 1, the firmware runs both in
 * PIO mode, and the MCU, not the EXPEED, supplies the clock. So the
 * FIFOs, the status word and the interrupt causes become behaviour here;
 * every other offset is still the same storage and the same tripwire.
 *
 * The behaviour follows this image's driver, which is the same driver
 * ../z9-qemu (WonderLantern, GPL-2.0-or-later) traced on the Z 9 -- its
 * serial model is the reference and is credited for it, and each register
 * was re-read here rather than taken over:
 *
 *   start (sub_40C147F0, transfer type 1, 0x40c14adc..0x40c14cdc)
 *     +0x3c &= ~1 and wait for bit 0 to read back clear (disable)
 *     +0x0c &= ~0x400 (PIO; the DMA entries set it), +0x28 = 0x1ff
 *     +0x4c low byte = RX threshold, +0x10 |= 8, +0x20 = 0x86 or 2
 *     +0x3c |= 1 (enable), +0x64 |= 1 (start, unless +0x0c bit 5)
 *   fill (sub_40C1538C)   16-bit words to +0x00 while +0x14 bit 4 is clear
 *   drain (sub_40C15598)  words from +0x04 while +0x14 bit 5 is clear
 *   ISR (sub_40C15134 for instance 0, INTID 0xd3 = SPI 179):
 *                         reads +0x24, writes it to +0x28, masks with
 *                         +0x20; bit 1 TX, bit 2 RX, bit 7 error
 *   stop (sub_40C14FB8 / 0x40c14d68): +0x20 = 0, +0x64 &= ~1, +0x3c &= ~1
 *
 * So, as in z9's model: +0x14 reads 0x20 when the RX FIFO is empty, 0x10
 * when the TX FIFO is full and 0x04 when it is empty; +0x24 latches cause
 * bit 0 (TX empty), 1 (TX at or below the +0x4c byte-1 threshold) and 2 (RX
 * at or above the byte-0 threshold, at least one word) on a false->true
 * change, and +0x28 clears them; the line is SPI 179 + n, high while a
 * latched cause is unmasked in +0x20.
 *
 * DECLARED CHOICES. +0x48 (FIFO depth, read once per instance at boot by
 * the loop at 40c14420 into the driver's config) answers 64, the depth z9
 * provisioned -- not a measurement; it used to read 0, which left the
 * drivers' thresholds at 0. Words are moved only by an attached peer
 * (z63_sio_clock); an instance without one keeps its TX words, which is
 * what an unclocked slave does -- and says so once per instance, because
 * a task waiting on such a transfer is otherwise invisible.
 *
 * DMA mode (+0x0c bit 10 at enable, sub_40C147F0's transfer types 2 and
 * 4) runs through the same FIFOs: at enable the instance looks up the
 * armed HDMAC pair whose fixed ends are its FIFOs (nikon-z63-hdmac.h), then
 * the TX FIFO is refilled from memory and the RX FIFO drained to memory as
 * the peer clocks, each channel's count and completion kept by the HDMAC.
 * That is ../z9-qemu's serial_enable / serial_refill / its RX path. With
 * no peer the words wait, as in PIO; with no pair that fits, the enable is
 * reported once with the reason and the transfer waits.
 *
 * Write-only sinks
 * ----------------
 * Some instances drive a device that only listens. Instance 9 is the rear
 * panel's: TFTEVFSR (task 11) sends it one 9-bit word at a time in
 * interrupt PIO (transfer type 1, +0x10 word size 9, +0x20 = 0x84), the
 * first one 0x036 -- MIPI DCS set_address_mode, with the D/C bit (bit 8)
 * clear for a command -- and waits for the word that a full-duplex shift
 * brings back, which it then discards. Unclocked, that task waited for
 * ever. A sink clocks such an instance: every word out is logged (the first
 * Z63_SIO_SINK_LOG of them) and a zero word comes back in its place.
 *
 * This is ../z9-qemu's WritePeer (tools/service_serial8.py, channels 8 and
 * 9 on the Z 9: "dummy RX only to complete a physical full-duplex
 * exchange"), moved into the board. DECLARED CHOICES: the zero RX word,
 * and the time a word takes (Z63_SIO_SINK_NS). Nothing here claims the
 * panel accepted anything; a driver that read the RX word as data would be
 * reading an invented zero, which is why sinks are only attached where the
 * request has been checked to be write-only (-machine sio-sink=, default
 * "9:8" -- 8 is the image sensor's control port, see nikon-z63.c -- several
 * as "9:8:7"; an empty list attaches none).
 */

#ifndef HW_ARM_NIKON_Z63_SIO_H
#define HW_ARM_NIKON_Z63_SIO_H

#define Z63_SIO_FIFO    64
#define Z63_SIO_DMA_REPORTS 8    /* DMA enables named per instance */

typedef struct Z63SioPio {
    bool active;
    uint16_t tx[Z63_SIO_FIFO], rx[Z63_SIO_FIFO];
    unsigned tx_head, tx_queued, rx_head, rx_queued;
    uint32_t conditions, pending;
    /* DMA mode: the linked HDMAC pair and how far it has got. */
    bool dma;
    unsigned txch, rxch, units, sent, received;
    hwaddr src, dst;
} Z63SioPio;

typedef struct Z63Sio {
    MemoryRegion mr;
    Z63RegWindow win;                   /* storage and tripwire */
    Z63SioPio pio[Z63_SPI_INST];
    qemu_irq irq[Z63_SPI_INST];
    unsigned dma_reported[Z63_SPI_INST];  /* DMA enables reported so far */
    unsigned dma_refused[Z63_SPI_INST];   /* ... and refusals */
    Z63Hdmac *hdmac;                    /* for DMA mode */
    bool idle_reported[Z63_SPI_INST];
    /* The peer that clocks an instance, if any: told when words wait. */
    void (*kick[Z63_SPI_INST])(void *opaque, unsigned inst);
    void *kick_opaque[Z63_SPI_INST];
    /* Write-only sinks (above). */
    QEMUTimer *sink_timer[Z63_SPI_INST];
    unsigned sink_words[Z63_SPI_INST];
} Z63Sio;

#define Z63_SIO_SINK_NS     2000    /* per word, a choice */
#define Z63_SIO_SINK_LOG    64

uint32_t *z63_sio_reg(Z63Sio *s, unsigned inst, unsigned off);

void z63_sio_update(Z63Sio *s, unsigned inst);

void z63_sio_kick(Z63Sio *s, unsigned inst);

/* DMA mode: RX words to memory, TX words from memory, counts to the
 * HDMAC channels. */
void z63_sio_dma_pump(Z63Sio *s, unsigned inst);

/* Called by a peer: exchange up to `max` words. `fn` sees each word the
 * EXPEED shifted out and returns the word shifted in. Returns the count. */
unsigned z63_sio_clock(Z63Sio *s, unsigned inst, unsigned max,
                              uint16_t (*fn)(void *, unsigned, uint16_t),
                              void *opaque);

uint64_t z63_sio_read(void *opaque, hwaddr addr, unsigned size);

void z63_sio_write(void *opaque, hwaddr addr, uint64_t value,
                          unsigned size);

uint16_t z63_sio_sink_word(void *opaque, unsigned inst, uint16_t out);

void z63_sio_sink_clock(void *opaque);

void z63_sio_sink_kick(void *opaque, unsigned inst);

/* Attach write-only sinks to the instances named in `list` ("9", "8:9" --
 * a colon, since -machine splits on commas; empty for none). */
void z63_sio_sinks(Z63Sio *s, const char *list);

static const MemoryRegionOps z63_sio_ops = {
    .read = z63_sio_read,
    .write = z63_sio_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

void z63_sio_init(Object *owner, MemoryRegion *sysmem,
                         DeviceState *gic, Z63Sio *s);

#endif /* HW_ARM_NIKON_Z63_SIO_H */

#endif /* HW_ARM_NIKON_Z63_SIO_PUBLIC_H */
