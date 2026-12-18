/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_Z63_I2C_PUBLIC_H
#define HW_ARM_NIKON_Z63_I2C_PUBLIC_H

/*
 * Nikon Z 6III -- the I2C masters at 0x0e005000.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Four Cadence-style I2C masters, 0x400 apart, interrupts SPI 137..140
 * (I2C_0..3 in the image's name table). Until now this was part of the
 * plain-storage window EMIO-E0, so a transfer was written and never
 * happened: the posture task (POSTSERV) never got an accelerometer sample,
 * CameraState's device readiness lacked its orientation bit, CAPST never
 * reported ready and APPCTL stayed in state 1 -- the chain is in
 * docs/plan.md.
 *
 * The controller below is ../n-research/z8-qemu's src/i2c-controller.h
 * (GPL-2.0-or-later), ported with only renames and this board's stop
 * reporting; its notes (docs/native-i2c-controller.md) give the Z 8
 * driver evidence (40c16df8/40c16f68/40c17134). Re-checked here: the
 * posture task's handle is 0x00030080, bank 3 (0x0e005c00) as on the Z 8,
 * and the registers this image had left in that bank -- control 0x0b6e,
 * address 0x68, timeout 0x1f, mask 0x2e7, disable 0x2ff -- are that
 * controller's layout and bits. What is attached to a bank is the
 * board's (nikon-z63-imu.h); an address nothing answers NACKs, never
 * invented data, and each such address is reported once.
 */

#ifndef HW_ARM_NIKON_Z63_I2C_H
#define HW_ARM_NIKON_Z63_I2C_H


/* Functional Cadence master controller; original 40c16df8/40c16f68/40c17134.
 * Four banks, IRQ a9..ac, FIFO16. The 100us boundary is virtual timing, not
 * a measured I2C rate (-machine i2c-byte-ns= changes it; the driver's
 * divisors, DIV_A 0 / DIV_B 11, give pclk/264, about 24 us a byte at an
 * unmeasured 100 MHz pclk). No endpoint means address NACK, never invented data.
 * See docs/native-i2c-controller.md for native ISR and callback evidence. */
#define Z63_I2C_BASE 0x0e005000ULL
#define Z63_I2C_BANKS 4
#define Z63_I2C_LENGTH 0x1000
#define Z63_I2C_FIFO_DEPTH 16
#define Z63_I2C_STEP_NS 100000
#define Z63_I2C_CR_RW 0x01U
#define Z63_I2C_CR_MS 0x02U
#define Z63_I2C_CR_NEA 0x04U
#define Z63_I2C_CR_ACK 0x08U
#define Z63_I2C_CR_HOLD 0x10U
#define Z63_I2C_CR_CLR_FIFO 0x40U
/* Original 40c16d74 uses bit7 only for object+4 == 3 and config+10 == 1.
 * Its electrical meaning is unproven; configuration can latch it, but an
 * active transfer in this special mode is not implemented. Bit5 is retained
 * for the observed ordinary native 0x22 master configuration. */
#define Z63_I2C_CR_UNSUPPORTED_BANK3_MODE 0x80U
#define Z63_I2C_IRQ_COMP 0x01U
#define Z63_I2C_IRQ_DATA 0x02U
#define Z63_I2C_IRQ_NACK 0x04U
#define Z63_I2C_IRQ_MASK 0x2ffU

/* Explicit board bus router. start/write return the addressed device ACK;
 * read supplies its byte or a bus failure. stop is used only after an ACKed
 * start. These are electrical endpoint methods, never firmware callbacks. */
typedef struct Z63I2cEndpoint {
    bool (*start)(void *opaque, unsigned bank, uint16_t address,
                  bool receive, bool repeated);
    bool (*write)(void *opaque, unsigned bank, uint8_t byte);
    bool (*read)(void *opaque, unsigned bank, uint8_t *byte);
    void (*stop)(void *opaque, unsigned bank);
} Z63I2cEndpoint;

typedef struct Z63I2c Z63I2c;
typedef struct Z63I2cBlock {
    Z63I2c *owner;
    unsigned index;
    QEMUTimer *timer;
    uint32_t control, address, slave_pause, timeout;
    uint32_t isr, imr, receive_left;
    uint8_t tx[Z63_I2C_FIFO_DEPTH], rx[Z63_I2C_FIFO_DEPTH];
    unsigned tx_head, tx_count, rx_head, rx_count;
    bool active, address_pending, bus_started, repeated;
    bool segment_done, tx_empty_announced, irq_level;
    uint64_t starts, tx_bytes, rx_bytes, completions, nacks;
    int64_t step_due;             /* virtual time the pending step is for */
} Z63I2cBlock;

struct Z63I2c {
    MemoryRegion mmio;
    void *owner;
    Z63I2cBlock blocks[Z63_I2C_BANKS];
    qemu_irq irqs[Z63_I2C_BANKS];
    const Z63I2cEndpoint *endpoint;
    void *peripheral;
    uint32_t configuration_writes, acknowledgements, rejected_accesses;
    bool halted;
    uint32_t step_ns;          /* virtual time per bus step, 0: the default */
};

void z63_i2c_schedule(Z63I2cBlock *b);

void z63_i2c_update_irq(Z63I2c *s, unsigned bank);

void z63_i2c_fault(Z63I2c *s, const char *kind, hwaddr offset,
                         uint64_t value, unsigned size);

bool z63_i2c_register(hwaddr offset, unsigned size);

void z63_i2c_stop_bus(Z63I2cBlock *b);

void z63_i2c_nack(Z63I2cBlock *b);

void z63_i2c_complete(Z63I2cBlock *b);

/* Held TX empty first requests refill. At the following boundary, retained
 * HOLD completes this segment while preserving the bus for a repeated start.
 * Original software decides whether to refill, release HOLD or start RX. */
void z63_i2c_advance(Z63I2cBlock *b);

bool z63_i2c_needs_step(const Z63I2cBlock *b);

void z63_i2c_timer_tick(void *opaque);

void z63_i2c_init_timers(Z63I2c *s);

uint64_t z63_i2c_read(void *opaque, hwaddr offset, unsigned size);

bool z63_i2c_endpoint_complete(const Z63I2c *s);

void z63_i2c_write(void *opaque, hwaddr offset, uint64_t value,
                          unsigned size);

static const MemoryRegionOps z63_i2c_ops = {
    .read = z63_i2c_read, .write = z63_i2c_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1, .valid.max_access_size = 8,
    .valid.unaligned = true,
    .impl.min_access_size = 1, .impl.max_access_size = 8,
    .impl.unaligned = true,
};

void z63_i2c_reset(Z63I2c *s);


void z63_i2c_init(Object *owner, MemoryRegion *sysmem, DeviceState *gic,
                         Z63I2c *s, const Z63I2cEndpoint *ep, void *peripheral);

#endif /* HW_ARM_NIKON_Z63_I2C_H */

#endif /* HW_ARM_NIKON_Z63_I2C_PUBLIC_H */
