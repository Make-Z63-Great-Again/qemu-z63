// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"

bool z63_touch_scanning(Z63Touch *t)
{
    return t->booted && (t->regs[0x01] & 1) && (t->regs[0x02] & 1);
}

void z63_touch_int(Z63Touch *t, bool low)
{
    t->int_low = low;
    z63_extint_set(t->extint, Z63_TOUCH_INT_LINE, !low);
}

void z63_touch_report(Z63Touch *t)
{
    if (!t->int_low) {
        t->reports++;
        z63_touch_int(t, true);
    }
}

void z63_touch_snapshot(Z63Touch *t)
{
    if (t->fingers) {
        t->report_n = t->fingers;
        for (unsigned i = 0; i < t->fingers; i++) {
            t->rx_x[i] = t->x[i];
            t->rx_y[i] = t->y[i];
        }
    } else if (t->final_pending) {
        t->final_pending = false;
        t->report_n = 1;
        t->rx_x[0] = t->final_x;
        t->rx_y[0] = t->final_y;
    } else {
        t->release_pending = false;
        t->report_n = 0;
    }
    if (t->report_n) {
        t->last_x = t->rx_x[0];
        t->last_y = t->rx_y[0];
    }
    t->records_left = t->report_n;
}

void z63_touch_tick(void *opaque)
{
    Z63Touch *t = opaque;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);

    if (!t->powered) {
        return;
    }
    if (t->boot_pending) {
        t->boot_edges++;
        if (t->int_low) {
            z63_touch_int(t, false);
        }
        z63_touch_int(t, true);
        timer_mod(t->timer, now + Z63_TOUCH_RETRY_NS);
        return;
    }
    if (!z63_touch_scanning(t)) {
        return;
    }
    if (t->fingers || t->final_pending || t->release_pending) {
        z63_touch_report(t);
        timer_mod(t->timer, now + Z63_TOUCH_FRAME_NS);
    }
}

void z63_touch_power(Z63Touch *t, bool on)
{
    if (on == t->powered) {
        return;
    }
    t->powered = on;
    t->booted = false;
    t->boot_pending = on;
    t->records_left = 0;
    t->report_n = 0;
    t->final_pending = t->release_pending = false;
    t->regs[0x01] = t->regs[0x02] = 0;
    z63_touch_int(t, false);
    if (on) {
        timer_mod(t->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                            Z63_TOUCH_BOOT_NS);
    } else {
        timer_del(t->timer);
    }
    error_report("Z63_TOUCH: panel power %s", on ? "on" : "off");
}

void z63_touch_apply(Z63Touch *t, unsigned n, const uint16_t *x,
                            const uint16_t *y)
{
    if (n && !z63_touch_scanning(t)) {
        t->dropped++;
        if (!t->drop_named) {
            t->drop_named = true;
            error_report("Z63_TOUCH: touch at %u:%u dropped -- the "
                         "controller is %s", x[0], y[0], !t->powered ? "off" :
                         !t->booted ? "starting" : "not scanning");
        }
        return;
    }
    if (!n) {
        t->drop_named = false;
        if (t->fingers) {
            t->release_pending = true;
            t->final_x = t->x[0];
            t->final_y = t->y[0];
            t->final_pending = t->x[0] != t->last_x || t->y[0] != t->last_y;
        }
    }
    t->fingers = n;
    memcpy(t->x, x, sizeof(x[0]) * n);
    memcpy(t->y, y, sizeof(y[0]) * n);
    if (z63_touch_scanning(t) && !timer_pending(t->timer)) {
        z63_touch_tick(t);
    }
}

bool z63_touch_set(Z63Touch *t, const char *text, Error **errp)
{
    g_auto(GStrv) fingers = NULL;
    unsigned n = 0;
    uint16_t x[Z63_TOUCH_FINGERS], y[Z63_TOUCH_FINGERS];

    if (text && *text && strcmp(text, "up")) {
        fingers = g_strsplit(text, "+", -1);
        for (n = 0; fingers[n]; n++) {
            unsigned long fx, fy;
            char *end;

            if (n == Z63_TOUCH_FINGERS) {
                error_setg(errp, "touch: at most %u fingers",
                           Z63_TOUCH_FINGERS);
                return false;
            }
            fx = strtoul(fingers[n], &end, 0);
            if (*end != ':') {
                goto bad;
            }
            fy = strtoul(end + 1, &end, 0);
            if (*end || fx > Z63_TOUCH_WIDTH || fy > Z63_TOUCH_HEIGHT) {
                goto bad;
            }
            x[n] = fx;
            y[n] = fy;
        }
    }
    z63_touch_apply(t, n, x, y);
    return true;

bad:
    error_setg(errp, "touch wants x:y (0..%u, 0..%u), x:y+x:y, or up",
               Z63_TOUCH_WIDTH, Z63_TOUCH_HEIGHT);
    return false;
}

Z63Touch * z63_touch_input_owner;

void z63_touch_input_event(DeviceState *dev, QemuConsole *src,
                                  InputEvent *evt)
{
    Z63Touch *t = z63_touch_input_owner;
    InputMultiTouchEvent *mtt;

    if (!t || evt->type != INPUT_EVENT_KIND_MTT) {
        return;
    }
    mtt = evt->u.mtt.data;
    if (mtt->slot < 0 || mtt->slot >= Z63_TOUCH_FINGERS) {
        return;
    }
    switch (mtt->type) {
    case INPUT_MULTI_TOUCH_TYPE_BEGIN:
    case INPUT_MULTI_TOUCH_TYPE_UPDATE:
        t->mt_down[mtt->slot] = true;
        break;
    case INPUT_MULTI_TOUCH_TYPE_END:
    case INPUT_MULTI_TOUCH_TYPE_CANCEL:
        t->mt_down[mtt->slot] = false;
        break;
    case INPUT_MULTI_TOUCH_TYPE_DATA:
        if (mtt->axis == INPUT_AXIS_X) {
            t->mt_x[mtt->slot] = qemu_input_scale_axis(mtt->value,
                INPUT_EVENT_ABS_MIN, INPUT_EVENT_ABS_MAX, 0, Z63_TOUCH_WIDTH);
        } else if (mtt->axis == INPUT_AXIS_Y) {
            t->mt_y[mtt->slot] = qemu_input_scale_axis(mtt->value,
                INPUT_EVENT_ABS_MIN, INPUT_EVENT_ABS_MAX, 0, Z63_TOUCH_HEIGHT);
        }
        break;
    default:
        break;
    }
}

void z63_touch_input_sync(DeviceState *dev)
{
    Z63Touch *t = z63_touch_input_owner;
    uint16_t x[Z63_TOUCH_FINGERS], y[Z63_TOUCH_FINGERS];
    unsigned n = 0;

    if (!t) {
        return;
    }
    for (unsigned i = 0; i < Z63_TOUCH_FINGERS; i++) {
        if (t->mt_down[i]) {
            x[n] = t->mt_x[i];
            y[n] = t->mt_y[i];
            n++;
        }
    }
    z63_touch_apply(t, n, x, y);
}

bool z63_touch_start(Z63Touch *t, bool receive)
{
    t->selected = true;
    t->receive = receive;
    if (!receive) {
        t->pointer_set = false;
        return true;
    }
    t->rx_pos = 0;
    t->rx_len = 0;
    memset(t->rx, 0, sizeof(t->rx));
    switch (t->pointer) {
    case 0x10:
        if (t->boot_pending) {
            t->report_n = t->records_left = 0;
        } else {
            z63_touch_snapshot(t);
        }
        t->rx[0] = t->report_n;
        t->rx[1] = (t->boot_pending || t->booted) ? 0x80 : 0;
        t->rx_len = 2;
        if (t->boot_pending) {
            t->boot_pending = false;
            t->booted = true;
            timer_del(t->timer);
            error_report("Z63_TOUCH: boot status read -- the controller "
                         "is ready");
        }
        if (!t->report_n) {
            z63_touch_int(t, false);
        }
        break;
    case 0x11:
        if (t->records_left) {
            unsigned i = t->report_n - t->records_left;

            t->rx[0] = 0x80 | i;
            t->rx[1] = t->rx_x[i];
            t->rx[2] = t->rx_x[i] >> 8;
            t->rx[3] = t->rx_y[i];
            t->rx[4] = t->rx_y[i] >> 8;
            if (--t->records_left == 0) {
                t->report_n = 0;
                z63_touch_int(t, false);
            }
        }
        t->rx_len = 7;
        break;
    default:
        memcpy(t->rx, &t->regs[t->pointer],
               MIN(sizeof(t->rx), 256 - t->pointer));
        t->rx_len = sizeof(t->rx);
        break;
    }
    return true;
}

bool z63_touch_write(Z63Touch *t, uint8_t byte)
{
    bool was = z63_touch_scanning(t);

    if (!t->pointer_set) {
        t->pointer = byte;
        t->pointer_set = true;
        return true;
    }
    t->regs[t->pointer++] = byte;
    if (was != z63_touch_scanning(t)) {
        error_report("Z63_TOUCH: scanning %s", was ? "stopped" : "started");
        if (was) {
            timer_del(t->timer);
            t->records_left = t->report_n = 0;
            z63_touch_int(t, false);
        } else if (t->fingers) {
            z63_touch_tick(t);
        }
    }
    return true;
}

bool z63_touch_read(Z63Touch *t, uint8_t *byte)
{
    *byte = t->rx_pos < t->rx_len ? t->rx[t->rx_pos] : 0;
    t->rx_pos++;
    return true;
}

void z63_touch_init(Z63Touch *t, Z63ExtInt *extint)
{
    t->extint = extint;
    t->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, z63_touch_tick, t);
    t->regs[0x21] = 0x01;       /* version 1.00.00, DECLARED */
    z63_touch_int(t, false);    /* the line idles high */
    z63_touch_input_owner = t;
    t->input = qemu_input_handler_register(NULL, &z63_touch_input);
    qemu_input_handler_activate(t->input);
}
