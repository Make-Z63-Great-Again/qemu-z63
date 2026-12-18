// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"

void z63_mcu_lines(Z63Mcu *m)
{
    z63_extint_set(m->ext, Z63_MCU_LINE_TX, m->tx_ready);
    z63_extint_set(m->ext, Z63_MCU_LINE_RX, m->rx_ready);
}

uint32_t z63_mcu_gpio(Z63Mcu *m, unsigned port, uint32_t value)
{
    if (port == 3) {
        value = (value & ~0xcu) | (m->tx_ready << 2) | (m->rx_ready << 3);
        if (m->capsync) {
            value = (value & ~(1u << Z63_MCU_CAPSYNC_DONE)) |
                    (m->capsync_done << Z63_MCU_CAPSYNC_DONE);
        }
    } else if (port == 4) {
        value = (value & ~0x8u) | (m->ack << 3);
    }
    return value;
}

void z63_mcu_capsync_fire(void *opaque)
{
    Z63Mcu *m = opaque;

    if (!m->capsync_req) {
        return;
    }
    m->capsync_done = true;
    z63_extint_set(m->ext, Z63_MCU_CAPSYNC_DONE, true);
    if (m->capsync_count++ < 8) {
        error_report("Z63_MCU: capture-sync completion edge (EXT_INT_7) "
                     "%d us after the request -- synthetic, see "
                     "nikon-z63-mcu.h", Z63_MCU_CAPSYNC_NS / 1000);
    }
}

void z63_mcu_gpio_out(Z63Mcu *m, unsigned port, uint32_t value)
{
    bool req = (value >> Z63_MCU_CAPSYNC_REQ) & 1;

    if (!m->capsync || port != 3 || req == m->capsync_req) {
        return;
    }
    m->capsync_req = req;
    m->capsync_done = false;
    z63_extint_set(m->ext, Z63_MCU_CAPSYNC_DONE, false);
    if (req) {
        timer_mod(m->capsync_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                                    Z63_MCU_CAPSYNC_NS);
    } else {
        timer_del(m->capsync_timer);
    }
}

void z63_mcu_log(const char *dir, unsigned n, const uint8_t *f)
{
    unsigned len = f[2] | (f[3] << 8);
    g_autofree char *hex = NULL;
    GString *g = g_string_new(NULL);

    if (n >= Z63_MCU_LOG_FRAMES) {
        if (n == Z63_MCU_LOG_FRAMES) {
            error_report("Z63_MCU: further frames not logged");
        }
        return;
    }
    for (unsigned i = 0; i < MIN(len, 240u); i++) {
        g_string_append_printf(g, "%02x", f[8 + i]);
    }
    hex = g_string_free(g, false);
    error_report("Z63_MCU: %s frame %u: family %u route %u len %u "
                 "part %u/%u body %s", dir, n, f[0], f[1], len, f[0xfd],
                 f[0xfc], hex);
}

bool z63_mcu_frame_ok(const uint8_t *f)
{
    uint8_t sum = 0;

    for (unsigned i = 0; i < 0xff; i++) {
        sum += f[i];
    }
    return f[0] && f[0xfc] && f[0xfd] && f[0xfc] >= f[0xfd] &&
           f[0xfc] * 240u >= (unsigned)(f[2] | (f[3] << 8)) &&
           f[0xff] == (uint8_t)~sum;
}

void z63_mcu_send(Z63Mcu *m, uint8_t family, uint8_t route,
                         const uint8_t *body, unsigned len)
{
    unsigned count = MAX(1u, (len + 239) / 240);

    for (unsigned i = 0; i < count; i++) {
        uint8_t *f = g_malloc0(Z63_MCU_FRAME);
        unsigned part = MIN(240u, len - i * 240);
        uint8_t sum = 0;

        f[0] = family;
        f[1] = route;
        f[2] = len;
        f[3] = len >> 8;
        memcpy(f + 8, body + i * 240, part);
        f[0xfc] = count;
        f[0xfd] = i + 1;
        for (unsigned k = 0; k < 0xff; k++) {
            sum += f[k];
        }
        f[0xff] = ~sum;
        g_queue_push_tail(m->queue, f);
    }
}

void z63_mcu_schedule(Z63Mcu *m)
{
    timer_mod(m->step_timer,
              qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + Z63_MCU_STEP_NS);
}

bool z63_mcu_keys(Z63Mcu *m, const char *list, Error **errp)
{
    g_auto(GStrv) names = g_strsplit_set(list ? list : "", ":,", -1);
    uint8_t key[124] = { 1 };

    key[4] = 1;
    key[15] = m->mode_code;         /* the same code the real MCU reports */
    key[87] = m->lever_video;       /* real MCU: (lever state == video) */
    for (char **n = names; *n; n++) {
        size_t i;

        if (!**n) {
            continue;
        }
        if (!strncmp(*n, "lever=", 6)) {
            if (strcmp(*n + 6, "video") && strcmp(*n + 6, "photo")) {
                error_setg(errp, "mcu-keys: lever=photo or lever=video");
                return false;
            }
            m->lever_video = !strcmp(*n + 6, "video");
            key[87] = m->lever_video;
            continue;
        }
        if (!strncmp(*n, "mode=", 5)) {
            static const struct {
                const char *name;
                uint8_t code;
            } modes[] = {
                { "P", 0 }, { "S", 1 }, { "A", 2 }, { "M", 3 },
                { "U1", 4 }, { "U2", 5 }, { "U3", 6 }, { "AUTO", 10 },
            };
            size_t k;

            for (k = 0; k < ARRAY_SIZE(modes); k++) {
                if (!strcmp(*n + 5, modes[k].name)) {
                    break;
                }
            }
            if (k == ARRAY_SIZE(modes)) {
                error_setg(errp, "mcu-keys: mode=P|S|A|M|U1|U2|U3|AUTO");
                return false;
            }
            m->mode_code = modes[k].code;
            key[15] = m->mode_code;
            continue;
        }
        for (i = 0; i < ARRAY_SIZE(z63_mcu_key_bytes); i++) {
            if (!strcmp(*n, z63_mcu_key_bytes[i].name)) {
                break;
            }
        }
        if (i == ARRAY_SIZE(z63_mcu_key_bytes)) {
            error_setg(errp, "mcu-keys: unknown key '%s'", *n);
            return false;
        }
        key[z63_mcu_key_bytes[i].byte] = 1;
        if (z63_mcu_key_bytes[i].byte == 0x08) {
            key[0x07] = 1;              /* a full press holds half too */
        }
    }
    z63_mcu_send(m, 2, 1, key, sizeof(key));
    z63_mcu_schedule(m);
    error_report("Z63_MCU: key report sent, held: %s",
                 list && *list ? list : "(none)");
    return true;
}

int z63_mcu_kbd_key(int qcode)
{
    static const struct { int qcode; const char *name; } map[] = {
        { Q_KEY_CODE_UP, "up" }, { Q_KEY_CODE_DOWN, "down" },
        { Q_KEY_CODE_LEFT, "left" }, { Q_KEY_CODE_RIGHT, "right" },
        { Q_KEY_CODE_RET, "ok" }, { Q_KEY_CODE_KP_ENTER, "ok" },
        { Q_KEY_CODE_M, "menu" }, { Q_KEY_CODE_P, "play" },
        { Q_KEY_CODE_BACKSPACE, "delete" }, { Q_KEY_CODE_DELETE, "delete" },
        { Q_KEY_CODE_H, "half" }, { Q_KEY_CODE_SPC, "full" },
        { Q_KEY_CODE_D, "disp" }, { Q_KEY_CODE_F1, "fn" },
        { Q_KEY_CODE_F2, "fn2" }, { Q_KEY_CODE_F3, "fn3" },
        { Q_KEY_CODE_R, "movie" }, { Q_KEY_CODE_A, "af-on" },
    };

    for (size_t i = 0; i < ARRAY_SIZE(map); i++) {
        if (map[i].qcode != qcode) {
            continue;
        }
        for (size_t k = 0; k < ARRAY_SIZE(z63_mcu_key_bytes); k++) {
            if (!strcmp(z63_mcu_key_bytes[k].name, map[i].name)) {
                return k;
            }
        }
    }
    return -1;
}

void z63_mcu_kbd(Z63Mcu *m, int qcode, bool down)
{
    int k = z63_mcu_kbd_key(qcode);
    uint32_t held;
    g_autoptr(GString) list = g_string_new("");

    if (k < 0) {
        return;
    }
    held = down ? m->kbd_held | (1u << k) : m->kbd_held & ~(1u << k);
    if (held == m->kbd_held) {
        return;                     /* auto-repeat: the button is held */
    }
    m->kbd_held = held;
    for (size_t i = 0; i < ARRAY_SIZE(z63_mcu_key_bytes); i++) {
        if (held & (1u << i)) {
            g_string_append_printf(list, "%s%s", list->len ? ":" : "",
                                   z63_mcu_key_bytes[i].name);
        }
    }
    z63_mcu_keys(m, list->str, NULL);
}

void z63_mcu_power(void *opaque)
{
    Z63Mcu *m = opaque;
    uint8_t power[128] = { 3 }, battery[112] = { 3 };
    uint8_t key[124] = { 1 }, ccomp[16] = { 1 };

    switch (m->power_stage++) {
    case 0:
        power[0x1c] = 2;
        z63_mcu_send(m, 1, 1, power, sizeof(power));
        z63_mcu_send(m, 4, 1, battery, sizeof(battery));
        error_report("Z63_MCU: sent the synthetic power status (family 1 "
                     "kind 3, [0x1c] = 2) and battery status (family 4 kind 3)");
        break;
    case 1:
        key[4] = 1;
        key[7] = 1;
        z63_mcu_send(m, 2, 1, key, sizeof(key));
        error_report("Z63_MCU: sent a synthetic half-pressed key (family 2 "
                     "kind 1)");
        break;
    case 2:
        z63_mcu_send(m, 9, 1, ccomp, sizeof(ccomp));
        error_report("Z63_MCU: sent the synthetic family 9 kind 1 frame");
        break;
    case 3:
        if (m->keys_at_boot) {
            Error *err = NULL;

            if (!z63_mcu_keys(m, m->keys_at_boot, &err)) {
                error_report_err(err);
            }
        }
        break;
    }
    if (m->power_stage < 4) {
        timer_mod(m->power_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                  2 * NANOSECONDS_PER_SECOND);
    }
    z63_mcu_schedule(m);
}

void z63_mcu_request(Z63Mcu *m, const uint8_t *f)
{
    unsigned family = f[0], route = f[1], kind = f[8];
    unsigned len = f[2] | (f[3] << 8);
    uint8_t body[16] = { 0 };

    if (f[0xfd] != f[0xfc]) {
        return;                     /* not the last part of a request */
    }
    if (family == 1 && kind == 1) {
        static const uint8_t ex_version[10] = "02.00.a0";
        static const uint8_t ex_body[8] = "Z6_3";
        uint8_t v[28] = { 2 };
        unsigned ver = f[9] <= 2 ? f[9] : 0;

        v[1] = ver;
        memcpy(v + 4, ex_version, sizeof(ex_version));
        if (ver >= 1) {
            memcpy(v + 0x10, ex_body, sizeof(ex_body));
        }
        if (ver >= 2) {
            v[0x18] = f[8 + 0x18];
        }
        z63_mcu_send(m, 1, 1, v, ver == 2 ? 28 : ver == 1 ? 24 : 16);
        if (!m->power_sent) {
            m->power_sent = true;
            timer_mod(m->power_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                      Z63_MCU_SETTLE_NS);
        }
    } else if (family == 9 && kind == 2 && m->camctl_reply) {
        body[0] = 3;
        z63_mcu_send(m, 9, route, body, 8);
    } else if (family == 1 && kind == 0x0a) {
        body[0] = 0x0b;
        z63_mcu_send(m, 1, 3, body, 1);
    } else if (family == 13 && kind >= 1 && kind <= 4) {
        body[0] = 0x80 | kind;
        body[4] = f[12];
        z63_mcu_send(m, 13, route, body, 16);
    } else if (family == 1 && kind == 8 && len == 5 && f[12] < 12) {
        body[0] = 9;
        body[4] = f[12];
        z63_mcu_send(m, 1, route, body, 5);
    } else if (family == 1 && kind == 4) {
        body[0] = 5;
        z63_mcu_send(m, 1, route, body, 5);
    } else if (family == 10 && (kind & 1) && kind < 0x0f) {
        body[0] = kind + 1;
        z63_mcu_send(m, 10, route, body, 8);
    }
}

uint16_t z63_mcu_word(void *opaque, unsigned inst, uint16_t out)
{
    Z63Mcu *m = opaque;

    if (inst == Z63_MCU_INST_TX) {
        if (m->in_pos + 1 < Z63_MCU_FRAME) {
            m->in[m->in_pos++] = out;
            m->in[m->in_pos++] = out >> 8;
        }
        return 0;
    }
    if (m->out_busy && m->out_pos + 1 < Z63_MCU_FRAME) {
        uint16_t w = m->out[m->out_pos] | (m->out[m->out_pos + 1] << 8);

        m->out_pos += 2;
        return w;
    }
    return 0;
}

void z63_mcu_clock(void *opaque)
{
    Z63Mcu *m = opaque;

    /* EXPEED -> MCU. The first word of a frame takes the MCU busy. */
    if (m->sio->pio[Z63_MCU_INST_TX].tx_queued && !m->in_complete) {
        if (m->in_pos == 0 && (m->tx_ready || m->ack)) {
            m->tx_ready = false;
            m->ack = false;
            z63_mcu_lines(m);
        }
        z63_sio_clock(m->sio, Z63_MCU_INST_TX, Z63_SIO_FIFO, z63_mcu_word, m);
        if (m->in_pos >= Z63_MCU_FRAME) {
            if (z63_mcu_frame_ok(m->in)) {
                z63_mcu_log("<-", m->frames_in++, m->in);
                z63_mcu_request(m, m->in);
            } else if (m->bad_in++ < 8) {
                error_report("Z63_MCU: frame in with a bad header or "
                             "checksum (family %u len %u)", m->in[0],
                             m->in[2] | (m->in[3] << 8));
            }
            m->in_complete = true;
            z63_mcu_schedule(m);
        }
    }
    /* MCU -> EXPEED. */
    if (m->sio->pio[Z63_MCU_INST_RX].tx_queued) {
        z63_sio_clock(m->sio, Z63_MCU_INST_RX, Z63_SIO_FIFO, z63_mcu_word, m);
        if (m->out_busy && m->out_pos >= Z63_MCU_FRAME) {
            z63_mcu_log("->", m->frames_out++, m->out);
            m->out_busy = false;
            m->rx_ready = false;
            z63_mcu_lines(m);
            z63_mcu_schedule(m);
        }
    }
}

void z63_mcu_step(void *opaque)
{
    Z63Mcu *m = opaque;

    if (m->in_complete) {
        /* ACK first, so it reads 1 when the done edge's ISR runs. */
        m->in_complete = false;
        m->in_pos = 0;
        m->ack = true;
        m->tx_ready = true;
        z63_mcu_lines(m);
    }
    if (!m->out_busy && m->in_pos == 0 && !g_queue_is_empty(m->queue)) {
        uint8_t *f = g_queue_pop_head(m->queue);

        memcpy(m->out, f, Z63_MCU_FRAME);
        g_free(f);
        m->out_pos = 0;
        m->out_busy = true;
        m->rx_ready = true;
        z63_mcu_lines(m);
    }
}

void z63_mcu_kick(void *opaque, unsigned inst)
{
    Z63Mcu *m = opaque;

    if ((inst == Z63_MCU_INST_TX || inst == Z63_MCU_INST_RX) &&
        !timer_pending(m->clock_timer)) {
        timer_mod(m->clock_timer,
                  qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + Z63_MCU_WORD_NS);
    }
}

void z63_mcu_init(Z63Mcu *m, Z63Sio *sio, Z63ExtInt *ext)
{
    m->sio = sio;
    m->ext = ext;
    m->queue = g_queue_new();
    m->clock_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, z63_mcu_clock, m);
    m->step_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, z63_mcu_step, m);
    m->power_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, z63_mcu_power, m);
    m->capsync_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, z63_mcu_capsync_fire,
                                    m);
    sio->kick[Z63_MCU_INST_TX] = sio->kick[Z63_MCU_INST_RX] = z63_mcu_kick;
    sio->kick_opaque[Z63_MCU_INST_TX] = sio->kick_opaque[Z63_MCU_INST_RX] = m;
    /* Idle: ready to take a frame, nothing to send. */
    m->tx_ready = true;
    z63_mcu_lines(m);
    error_report("Z63_MCU: synthetic MCU peer on serial instances 0/1 and "
                 "EXT_INT_2/3 -- transport per the driver, no recovered MCU "
                 "behaviour; see nikon-z63-mcu.h (-machine mcu-peer=off "
                 "removes it)");
}
