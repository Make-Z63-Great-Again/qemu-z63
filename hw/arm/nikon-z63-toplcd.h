/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_Z63_TOPLCD_PUBLIC_H
#define HW_ARM_NIKON_Z63_TOPLCD_PUBLIC_H

/*
 * Nikon Z 6III -- the top LCD (the control panel on the right shoulder),
 * as the body MCU drives it.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * What the panel shows is decided on the EXPEED, which sends it to the MCU
 * as state, not pixels: family 8 kind 4, 192 bytes, with family 8 kind 1
 * (20 bytes of flags) beside it. The MCU draws that itself: its display
 * task (sub_8032870) keeps the 192 bytes plus two (0x2001A9FA, the last
 * ones at +194), renders a 2048-byte frame from them (sub_8030E0C, into
 * +388) and hands the frame to sub_8032554, which compares it line by line
 * with the frame last sent (0x2001BC94) and sends only the lines that
 * changed. The bytes it sends are the write protocol of a Sharp memory-in-
 * pixel LCD:
 *
 *   0x80                      mode: M0 (data update), MSB first on the wire
 *   addr, 16 bytes, 0x00      a line: gate address, 128 pixels, dummy
 *   ...                       up to 16 lines a packet
 *   0x00                      the trailing dummy
 *
 * and at power-on (sub_8032058) 0x20 0x00 -- M2, all clear. The frame is
 * 128 lines of 16 bytes and the address of line i is table 0x8058A10[i]:
 * 0x01, 0xfe, 0x7e, ... -- 128, 127, 126, ... with the bits reversed, as
 * the panel takes its address LSB first while this SPI sends MSB first.
 * So the panel is 128 x 128, and the MCU's row 0 is the panel's line 128.
 *
 * The bytes go out on SPI2 by DMA (HAL_SPI_Transmit_DMA = sub_804D580,
 * called from sub_8032704; DMA1 stream 4). The packet is framed by the
 * chip select, which on this panel is active high (SCS): the begin hook
 * sub_8032350 raises it and the end hook sub_8032360, run from the
 * stream's TC, drops it. DISP is the panel's display-on input, raised by
 * sub_8031FA8 once the clear has gone out. Both are pins the MCU looks up
 * through its pin tables (sub_80321C8, ids 4 and 72); the board says which
 * GPIOs they are (nikon-z63.c, Z63_TOPLCD_SCS / _DISP).
 *
 * One more line, and it is not the panel's. At power-on sub_8032058 pulses
 * PD11 high for 1 ms (id 59), sends the clear, and arms PD1 (id 49) as an
 * input with a pull-up, interrupting on a rising edge (sub_8032690:
 * HAL_GPIO_Init(GPIOD, pin 1, IT_RISING, PULLUP)). That edge (sub_8032908,
 * event 0x80) is waited out for 1 ms and then sets 0x2001BB84 (sub_8032264),
 * and until it is set the packets sub_8032554 builds are queued but never
 * sent -- after which the display task, its queue full, draws nothing more.
 * A memory LCD has no output, so what drives PD1 is not known; a pull-up
 * and a rising edge read like an open-drain "ready" or power-good from the
 * panel's supply. DECLARED: PD11's pulse pulls PD1 low, and it is let go
 * Z63_TOPLCD_READY_NS after the pulse ends.
 *
 * Modelled: SCS, DISP, the three modes and the panel's memory; what the
 * panel shows is published to -machine toplcd-live=<file>, in the same
 * format as scanout-live (nikon-z63-scanout.h): 128 x 128, 0x00ffffff for
 * a white pixel (a 1 bit, which is what all clear writes) and 0 for black,
 * in the panel's own order -- line 1 first, the first pixel shifted in at
 * the left. How the panel sits in the body is the viewer's business.
 * Not modelled: VCOM (M1 or EXTCOMIN; a DC-balanced liquid crystal has no
 * picture to show for it), timing limits, and the reflective look.
 */

#ifndef HW_ARM_NIKON_Z63_TOPLCD_H
#define HW_ARM_NIKON_Z63_TOPLCD_H

#define Z63_TOPLCD_W        128
#define Z63_TOPLCD_H        128
#define Z63_TOPLCD_STRIDE   (Z63_TOPLCD_W / 8)
#define Z63_TOPLCD_READY_NS (5 * SCALE_MS)      /* declared, see above */

typedef struct Z63TopLcd {
    bool scs, disp;
    enum {
        Z63_TOPLCD_MODE,            /* the first byte after SCS rises */
        Z63_TOPLCD_ADDR,
        Z63_TOPLCD_DATA,
        Z63_TOPLCD_DUMMY,
        Z63_TOPLCD_IDLE,            /* the rest of the packet is dummy */
    } state;
    unsigned line, at;
    uint8_t row[Z63_TOPLCD_STRIDE];
    uint8_t mem[Z63_TOPLCD_H][Z63_TOPLCD_STRIDE];   /* 1 = white */
    bool dirty;
    Z63Stm32Gpio *ready_gpio;       /* the ready line, an MCU input */
    unsigned ready_pin;
    QEMUTimer *ready_timer;
    Z63LiveHeader *live;
    uint64_t packets, lines, clears;
    unsigned named;                 /* oddities reported so far */
} Z63TopLcd;

#define Z63_TOPLCD_NAMED    8

void z63_toplcd_odd(Z63TopLcd *t, const char *fmt, ...)
    G_GNUC_PRINTF(2, 3);

/* What the panel shows, to the live file, if it changed. */
void z63_toplcd_publish(Z63TopLcd *t);

/* A byte shifted in. Only while SCS is high does the panel listen. */
void z63_toplcd_byte(void *opaque, unsigned inst, uint16_t word);

void z63_toplcd_scs(Z63TopLcd *t, bool level);

void z63_toplcd_disp(Z63TopLcd *t, bool level);

/* PD11, the start pulse: the ready line goes low with it and comes back
 * up a little after it (declared, see above). */
void z63_toplcd_start(Z63TopLcd *t, bool level);

void z63_toplcd_ready(void *opaque);

/* The panel at power-on: memory undefined (shown white; the MCU clears it
 * before raising DISP), SCS and DISP low, the ready line left to its
 * pull-up. */
void z63_toplcd_init(Z63TopLcd *t, const char *live,
                            Z63Stm32Gpio *ready, unsigned ready_pin);

#endif

#endif /* HW_ARM_NIKON_Z63_TOPLCD_PUBLIC_H */
