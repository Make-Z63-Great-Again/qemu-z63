// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"

void z63_toplcd_odd(Z63TopLcd *t, const char *fmt, ...)
{
    va_list ap;
    g_autofree char *msg = NULL;

    if (t->named >= Z63_TOPLCD_NAMED) {
        return;
    }
    va_start(ap, fmt);
    msg = g_strdup_vprintf(fmt, ap);
    va_end(ap);
    error_report("Z63_TOPLCD: %s%s", msg, ++t->named == Z63_TOPLCD_NAMED ?
                 " (further oddities not named)" : "");
}

void z63_toplcd_publish(Z63TopLcd *t)
{
    Z63LiveHeader *l = t->live;
    uint32_t *px;

    if (!l || !t->dirty) {
        return;
    }
    t->dirty = false;
    px = (uint32_t *)((uint8_t *)l + Z63_LIVE_HEADER);
    z63_live_begin(l);
    l->width = Z63_TOPLCD_W;
    l->height = Z63_TOPLCD_H;
    for (unsigned y = 0; y < Z63_TOPLCD_H; y++) {
        for (unsigned x = 0; x < Z63_TOPLCD_W; x++) {
            bool white = (t->mem[y][x / 8] >> (7 - x % 8)) & 1;

            *px++ = white ? 0x00ffffff : 0;
        }
    }
    if (t->disp) {
        l->note[0] = 0;
    } else {
        pstrcpy(l->note, sizeof(l->note), "DISP is low: the panel is "
                "blank");
    }
    l->frames = t->packets;
    z63_live_end(l);
}

void z63_toplcd_byte(void *opaque, unsigned inst, uint16_t word)
{
    Z63TopLcd *t = opaque;
    uint8_t b = word;

    if (!t->scs) {
        z63_toplcd_odd(t, "0x%02x arrived with SCS low and was dropped",
                       b);
        return;
    }
    switch (t->state) {
    case Z63_TOPLCD_MODE:
        t->packets++;
        if (b & 0x80) {                                 /* M0 */
            t->state = Z63_TOPLCD_ADDR;
        } else {
            if (b & 0x20) {                             /* M2 */
                memset(t->mem, 0xff, sizeof(t->mem));
                t->clears++;
                t->dirty = true;
            }
            t->state = Z63_TOPLCD_IDLE;
        }
        break;
    case Z63_TOPLCD_ADDR:
        /* The address goes LSB first: reversed in an MSB-first byte. */
        t->line = revbit8(b);
        if (t->line == 0) {                             /* the trailer */
            t->state = Z63_TOPLCD_IDLE;
        } else if (t->line > Z63_TOPLCD_H) {
            z63_toplcd_odd(t, "gate line %u (byte 0x%02x) is past the "
                           "panel's %u", t->line, b, Z63_TOPLCD_H);
            t->state = Z63_TOPLCD_IDLE;
        } else {
            t->at = 0;
            t->state = Z63_TOPLCD_DATA;
        }
        break;
    case Z63_TOPLCD_DATA:
        t->row[t->at++] = b;
        if (t->at == Z63_TOPLCD_STRIDE) {
            if (memcmp(t->mem[t->line - 1], t->row, sizeof(t->row))) {
                memcpy(t->mem[t->line - 1], t->row, sizeof(t->row));
                t->dirty = true;
            }
            t->lines++;
            t->state = Z63_TOPLCD_DUMMY;
        }
        break;
    case Z63_TOPLCD_DUMMY:
        t->state = Z63_TOPLCD_ADDR;
        break;
    case Z63_TOPLCD_IDLE:
        break;
    }
}

void z63_toplcd_scs(Z63TopLcd *t, bool level)
{
    if (level == t->scs) {
        return;
    }
    t->scs = level;
    if (level) {
        t->state = Z63_TOPLCD_MODE;
        return;
    }
    if (t->state == Z63_TOPLCD_DATA) {
        z63_toplcd_odd(t, "SCS fell %u bytes into line %u", t->at, t->line);
    }
    /* The end of a packet: what the panel now shows. */
    if (t->packets == 1) {
        error_report("Z63_TOPLCD: the first packet (%" PRIu64 " clear, "
                     "%" PRIu64 " lines)", t->clears, t->lines);
    }
    z63_toplcd_publish(t);
}

void z63_toplcd_disp(Z63TopLcd *t, bool level)
{
    if (level == t->disp) {
        return;
    }
    t->disp = level;
    error_report("Z63_TOPLCD: DISP %s after %" PRIu64 " packets",
                 level ? "high: the panel shows its memory"
                       : "low: the panel is blank", t->packets);
    t->dirty = true;
    z63_toplcd_publish(t);
}

void z63_toplcd_start(Z63TopLcd *t, bool level)
{
    if (level) {
        timer_del(t->ready_timer);
        z63_stm32_gpio_drive(t->ready_gpio, t->ready_pin, false);
    } else {
        timer_mod(t->ready_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                  Z63_TOPLCD_READY_NS);
    }
}

void z63_toplcd_ready(void *opaque)
{
    Z63TopLcd *t = opaque;

    error_report("Z63_TOPLCD: ready line P%c%u released (declared: %u ms "
                 "after the start pulse)", 'A' + t->ready_gpio->port,
                 t->ready_pin, (unsigned)(Z63_TOPLCD_READY_NS / SCALE_MS));
    z63_stm32_gpio_drive(t->ready_gpio, t->ready_pin, true);
}

void z63_toplcd_init(Z63TopLcd *t, const char *live,
                            Z63Stm32Gpio *ready, unsigned ready_pin)
{
    memset(t->mem, 0xff, sizeof(t->mem));
    t->ready_gpio = ready;
    t->ready_pin = ready_pin;
    t->ready_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, z63_toplcd_ready, t);
    if (live && *live) {
        t->live = z63_live_open(live, Z63_TOPLCD_W * Z63_TOPLCD_H * 4,
                                "toplcd-live");
        t->dirty = true;
        z63_toplcd_publish(t);
    }
}
