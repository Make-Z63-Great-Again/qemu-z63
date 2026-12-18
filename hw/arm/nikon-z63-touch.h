/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_Z63_TOUCH_PUBLIC_H
#define HW_ARM_NIKON_Z63_TOUCH_PUBLIC_H

/*
 * Nikon Z 6III -- the rear monitor's touch panel controller.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The driver is 0x40cc1aa0-0x40cc3300; its readings go to the touch input
 * service TPIS (0x40d2bf70.., objects TPISFLG/TPISMTX/TPISCYC1/2, which
 * turns points into TouchOn/Slide/Flick/Pinch/...). Board wiring, from
 * the driver's init sub_40CC20A8 and the runtime tables:
 *
 *   I2C          handle sub_40C00460(0) = 0x00000001 -> bank 0 (0x0e005000);
 *                slave 0x55 (normal mode; 0x41 is a flash-update mode the
 *                service menu uses, not modelled)
 *   interrupt    resource 0x2d, pin descriptor 0xa02809300 = {0x2d, port
 *                3, bit 14}: EXT_INT_14, installed mode 0 with config word
 *                0 -- the edge detector's falling edge (nikon-z63-extint.h)
 *                -- callback 0x40cc21c8, which sets flag bit 0 of 0xa030582e8
 *   power        resource 0x8c, {0x8c, port 9, bit 15}: an output, 1 = on
 *                (the task sets it at start-up; sub_40CC27A0 and the power
 *                hook sub_40CC21F8 clear it; sub_40CC2660 sets it)
 *
 * The protocol (register addresses are one byte; a read is "write the
 * register, repeated START, read"; message lengths from sub_40CA709C):
 *
 *   0x10, read 2     {S0 records, S1 flags}. The first interrupt after
 *                    power-on is taken only with S1 bit 7 set
 *                    (0x40cc1e64); after it the driver writes 02/01, the
 *                    four configuration pairs and a block, and is
 *                    configured. On later interrupts S1 bit 4 drops the
 *                    event and bit 3 means no finger (0x40cc1d8c/90).
 *   0x11, read 7     one record per read, up to S0 of them and at most two
 *                    (0x40cc1da4..e34): R0 bit 7 down, R0 & 0x3f the id,
 *                    x = R1 | R2 << 8, y = R3 | R4 << 8; R5/R6 unread.
 *   0x21, read 3     the firmware version, after "F6 21" (sub_40CC2944)
 *   0x01, 0x02       written 1 then 1 to start scanning ("02 01", "01 01"
 *                    after the boot status, and in sub_40CC2660), 0 and 0
 *                    to stop it (sub_40CC27A0). An interrupt while it is
 *                    stopped is taken as a new boot interrupt.
 *   anything else    written and kept
 *
 * Points are in the screen's own 1024x682 (TPIS sub_40D2D4D8 keeps
 * 0 <= x <= 1024, 0 <= y <= 682, the window at 0x42b74178), origin top
 * left. A report with no finger is the release, delivered once.
 *
 * What is modelled -- DECLARED where the part is not known: the chip is
 * not identified, so this answers the registers above and no more. 10 ms
 * after power comes on it raises the boot interrupt (S1 bit 7), and
 * repeats the edge every 100 ms until 0x10 has been read, so a line not
 * yet installed does not lose it. The interrupt line idles high and goes
 * low when there is something to read, released when it has been read
 * (0x10 with no finger, or the last record). Register 0x10 answers the
 * panel as it is at that read -- the fingers down now -- and the records
 * that follow are that snapshot. While a finger is down the line is
 * lowered again 16 ms after each report, but never while a report is
 * still unread: the driver services one edge per report (sub_40CC1BA8
 * runs well below 62.5 reports a second here), and an edge stacked on an
 * unread one made it read 0x10 a second time, find no record, and pass
 * TPIS a release in the middle of a drag -- which the menus then took as
 * a tap. A lift reports the finger's last position first, if it was not
 * yet reported (TPIS's release carries the last point it saw), then the
 * release, once. S1 bit 7 stays set
 * after the boot (a "ready" flag nothing else tests). Touches are made
 * only while registers 1 and 2 both hold 1 (scanning). The version reads
 * 1.00.00. Fingers come from QEMU's multi-touch input (input-send-event
 * "mtt", as QEMU's own windows and z63ui send them: begin/update/end per
 * slot, x and y 0..0x7fff across the picture, then a sync) or from the
 * machine property "touch": "x:y" for one, "x:y+x:y" for two (a pinch),
 * "" or "up" to lift them; settable at run time with qom-set. A touch
 * while the controller is not scanning is dropped and named once.
 */

#ifndef HW_ARM_NIKON_Z63_TOUCH_H
#define HW_ARM_NIKON_Z63_TOUCH_H

#include "ui/input.h"

#define Z63_TOUCH_BANK          0
#define Z63_TOUCH_ADDRESS       0x55
#define Z63_TOUCH_INT_LINE      14      /* EXT_INT_14, GPIO port 3 bit 14 */
#define Z63_TOUCH_POWER_PORT    9       /* GPIO port 9 bit 15 */
#define Z63_TOUCH_POWER_BIT     15
#define Z63_TOUCH_WIDTH         1024
#define Z63_TOUCH_HEIGHT        682
#define Z63_TOUCH_FINGERS       2
#define Z63_TOUCH_BOOT_NS       (10 * SCALE_MS)
#define Z63_TOUCH_RETRY_NS      (100 * SCALE_MS)
#define Z63_TOUCH_FRAME_NS      (16 * SCALE_MS)

typedef struct Z63Touch {
    Z63ExtInt *extint;
    QEMUTimer *timer;
    /* I2C */
    bool selected, receive, pointer_set;
    uint8_t pointer;
    uint8_t regs[256];
    uint8_t rx[8];
    unsigned rx_len, rx_pos;
    /* the panel */
    bool powered;
    bool boot_pending;          /* S1 bit 7 not yet read */
    bool booted;
    bool int_low;
    unsigned fingers;           /* down now */
    uint16_t x[Z63_TOUCH_FINGERS], y[Z63_TOUCH_FINGERS];
    bool release_pending;       /* one report with no finger owed */
    bool final_pending;         /* the lifted finger's last point, unreported */
    uint16_t final_x, final_y;
    unsigned report_n;          /* fingers in the report being read */
    unsigned records_left;
    uint16_t rx_x[Z63_TOUCH_FINGERS], rx_y[Z63_TOUCH_FINGERS];
    uint16_t last_x, last_y;    /* finger 0 as last reported */
    uint64_t reports, boot_edges, dropped;
    bool drop_named;            /* this touch's drop already reported */
    /* QEMU multi-touch input, per slot until the sync */
    QemuInputHandlerState *input;
    bool mt_down[Z63_TOUCH_FINGERS];
    uint16_t mt_x[Z63_TOUCH_FINGERS], mt_y[Z63_TOUCH_FINGERS];
} Z63Touch;

bool z63_touch_scanning(Z63Touch *t);

void z63_touch_int(Z63Touch *t, bool low);

/* Something to report: lower the line, unless a report is still unread
 * (its read will answer the panel as it is by then). */
void z63_touch_report(Z63Touch *t);

/* Register 0x10 read: the snapshot the records are read from. */
void z63_touch_snapshot(Z63Touch *t);

void z63_touch_tick(void *opaque);

/* GPIO port 9 bit 15, as the firmware drives it. */
void z63_touch_power(Z63Touch *t, bool on);

/* The fingers on the panel are now these n. */
void z63_touch_apply(Z63Touch *t, unsigned n, const uint16_t *x,
                            const uint16_t *y);

/* "x:y", "x:y+x:y", "" or "up". */
bool z63_touch_set(Z63Touch *t, const char *text, Error **errp);

/* QEMU's multi-touch input: contacts per slot, applied at the sync. One
 * machine, so one handler; it finds its panel through this pointer. */
extern Z63Touch * z63_touch_input_owner;

void z63_touch_input_event(DeviceState *dev, QemuConsole *src,
                                  InputEvent *evt);

void z63_touch_input_sync(DeviceState *dev);

static const QemuInputHandler z63_touch_input = {
    .name  = "Nikon Z 6III touch panel",
    .mask  = INPUT_EVENT_MASK_MTT,
    .event = z63_touch_input_event,
    .sync  = z63_touch_input_sync,
};

/* The I2C endpoint (bank 0, slave 0x55). */
bool z63_touch_start(Z63Touch *t, bool receive);

bool z63_touch_write(Z63Touch *t, uint8_t byte);

bool z63_touch_read(Z63Touch *t, uint8_t *byte);

void z63_touch_init(Z63Touch *t, Z63ExtInt *extint);

#endif /* HW_ARM_NIKON_Z63_TOUCH_H */

#endif /* HW_ARM_NIKON_Z63_TOUCH_PUBLIC_H */
