// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"

bool z63_lens_present(Z63Lens *l)
{
    return !l->mcu || !(z63_stm32_gpio_idr(&l->mcu->gpio[6]) & 1);  /* PG0 */
}

bool z63_lens_power_on(Z63Lens *l)
{
    return !l->mcu || (l->mcu->gpio[1].odr & 1) ||       /* PB0 */
           (l->mcu->gpio[0].odr & (1u << 9));            /* PA9 */
}

void z63_lens_set_rdy(Z63Lens *l, bool high)
{
    if (l->rdy != high) {
        l->rdy = high;
        z63_extint_set(l->extint, Z63_LENS_RDY_LINE, high);
    }
}

void z63_lens_pulse(Z63Lens *l, int64_t ns)
{
    z63_lens_set_rdy(l, true);
    timer_mod(l->rdy_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + ns);
}

void z63_lens_rdy_tick(void *opaque)
{
    Z63Lens *l = opaque;

    if (l->powered && z63_lens_present(l)) {
        l->awake = true;
        z63_lens_set_rdy(l, false);
    }
}

void z63_lens_reset(Z63Lens *l)
{
    l->awake = false;
    l->phase = Z63_LENS_IDLE;
    l->hdr_at = 0;
    timer_del(l->rdy_timer);
    z63_lens_set_rdy(l, true);
}

void z63_lens_power(Z63Lens *l)
{
    bool on = l->enabled && z63_lens_power_on(l) && z63_lens_present(l);

    if (on != l->powered) {
        l->powered = on;
        if (l->named < 16) {
            l->named++;
            error_report("Z63_LENS: power %s", on ? "on" : "off");
        }
        if (!on) {
            z63_lens_reset(l);
        }
    }
}

void z63_lens_request(Z63Lens *l, bool req)
{
    if (!l->enabled || req == l->req) {
        return;
    }
    l->req = req;
    z63_lens_power(l);
    if (l->named < 16) {
        l->named++;
        error_report("Z63_LENS: request %s (lens %s)", req ? "on" : "off",
                     l->powered ? "powered" : "unpowered");
    }
    if (req && l->powered) {
        z63_lens_pulse(l, Z63_LENS_WAKE_NS);
    }
}

void z63_lens_log(Z63Lens *l, const char *what)
{
    GString *g;
    unsigned n = l->len < 48 ? l->len : 48;

    if (l->frames > Z63_LENS_LOG && l->frames % 100) {
        return;
    }
    g = g_string_new(NULL);
    g_string_append_printf(g, "Z63_LENS: #%" PRIu64 " cmd 0x%04x seq %u "
                           "class %u len %u%s out", l->frames, l->code,
                           l->hdr[1], l->hdr[2], l->len, what);
    for (unsigned i = 0; i < n; i++) {
        g_string_append_printf(g, " %02x", l->out[i]);
    }
    g_string_append(g, n < l->len ? " .. in" : " in");
    for (unsigned i = 0; i < n; i++) {
        g_string_append_printf(g, " %02x", l->in[i]);
    }
    error_report("%s", g->str);
    g_string_free(g, true);
}

void z63_lens_header(Z63Lens *l)
{
    uint8_t sum = 0;
    for (unsigned i = 0; i < 8; i++) {
        sum += l->hdr[i];
    }
    l->code = l->hdr[3] | (l->hdr[4] << 8);
    l->len = 2 * (l->hdr[5] | (l->hdr[6] << 8)) + 2;
    if (l->hdr[0] != 0x55 || sum || l->len > Z63_LENS_BLOCK_MAX) {
        l->bad++;
        error_report("Z63_LENS: bad header %02x %02x %02x %02x %02x %02x "
                     "%02x %02x -- ignored", l->hdr[0], l->hdr[1], l->hdr[2],
                     l->hdr[3], l->hdr[4], l->hdr[5], l->hdr[6], l->hdr[7]);
        l->hdr_at = 0;
        return;
    }
    l->phase = Z63_LENS_IDLE;
    l->dphase = 0;
    l->headers++;
    if (l->headers <= Z63_LENS_LOG && l->len > 64) {
        error_report("Z63_LENS: header cmd 0x%04x seq %u class %u, %u bytes "
                     "to come", l->code, l->hdr[1], l->hdr[2], l->len);
    }
    z63_lens_pulse(l, Z63_LENS_PREP_NS);
}

void z63_lens_data(Z63Lens *l, unsigned len)
{
    const Z63LensReply *r = NULL;
    uint8_t sum = 0;

    for (size_t i = 0; i < ARRAY_SIZE(z63_lens_replies); i++) {
        if (z63_lens_replies[i].code == l->code) {
            r = &z63_lens_replies[i];
        }
    }
    for (unsigned i = 0; i < l->n_user; i++) {
        if (l->user[i].code == l->code) {
            r = &l->user[i];
        }
    }
    l->len = MIN(MAX(len, 2u), (unsigned)Z63_LENS_BLOCK_MAX);
    memset(l->in, 0, l->len);
    memset(l->out, 0, l->len);
    l->in[0] = 0x55;
    if (r) {
        memcpy(l->in + 1, r->bytes, MIN(r->len, l->len - 2));
    }
    for (unsigned i = 0; i < l->len - 1; i++) {
        sum += l->in[i];
    }
    l->in[l->len - 1] = -sum;
    l->at = 0;
    l->dphase++;
    l->phase = Z63_LENS_DATA;
}

uint16_t z63_lens_word(void *opaque, unsigned inst, uint16_t word)
{
    Z63Lens *l = opaque;
    Z63SioPio *p = &l->sio->pio[inst];
    uint8_t lo, hi;
    uint16_t back = 0;

    if (!l->awake) {
        return 0;                   /* nobody listening */
    }
    if (!p->dma) {                  /* a header word */
        if (l->phase != Z63_LENS_HEADER) {
            l->phase = Z63_LENS_HEADER;
            l->hdr_at = 0;
            l->swap = (word & 0xff) != 0x55 && (word >> 8) == 0x55;
        }
        lo = l->swap ? word >> 8 : word;
        hi = l->swap ? word : word >> 8;
        l->hdr[l->hdr_at++] = lo;
        l->hdr[l->hdr_at++] = hi;
        if (l->hdr_at == 8) {
            z63_lens_header(l);
        }
        return 0;
    }
    if (l->phase != Z63_LENS_DATA) {
        z63_lens_data(l, 2 * p->units);
    }
    lo = l->swap ? word >> 8 : word;
    hi = l->swap ? word : word >> 8;
    if (l->at + 1 < l->len) {
        l->out[l->at] = lo;
        l->out[l->at + 1] = hi;
        back = l->swap ? (l->in[l->at] << 8) | l->in[l->at + 1]
                       : l->in[l->at] | (l->in[l->at + 1] << 8);
        l->at += 2;
    }
    if (l->at + 1 >= l->len) {
        uint8_t sum = 0;

        for (unsigned i = 0; i < l->len; i++) {
            sum += l->out[i];
        }
        l->frames++;
        z63_lens_log(l, l->out[0] != 0x55 || sum ? " (bad block)" :
                        l->dphase > 1 ? " (phase 2)" : "");
        l->phase = Z63_LENS_IDLE;
        z63_lens_pulse(l, Z63_LENS_DONE_NS);
    }
    return back;
}

void z63_lens_word_tick(void *opaque)
{
    Z63Lens *l = opaque;

    for (unsigned i = 0; i < Z63_LENS_BLOCK_MAX &&
         z63_sio_clock(l->sio, Z63_LENS_SIO, Z63_SIO_FIFO, z63_lens_word, l);
         i++) {
    }
}

void z63_lens_kick(void *opaque, unsigned inst)
{
    Z63Lens *l = opaque;

    if (!timer_pending(l->word_timer)) {
        timer_mod(l->word_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                  (int64_t)l->sio->pio[inst].tx_queued * Z63_LENS_WORD_NS);
    }
}

bool z63_lens_set_replies(Z63Lens *l, const char *spec, Error **errp)
{
    g_auto(GStrv) items = g_strsplit(spec ? spec : "", "+", -1);

    l->n_user = 0;
    for (char **it = items; *it; it++) {
        Z63LensReply *r;
        const char *hex;
        unsigned long code;

        if (!**it) {
            continue;
        }
        if (l->n_user == Z63_LENS_USER_MAX ||
            qemu_strtoul(*it, &hex, 0, &code) || *hex != ':' ||
            code > 0xffff) {
            error_setg(errp, "lens-replies: '%s' is not <code>:<hex bytes>",
                       *it);
            return false;
        }
        r = &l->user[l->n_user++];
        memset(r, 0, sizeof(*r));
        r->code = code;
        hex++;
        while (hex[0] && hex[1] && r->len < sizeof(r->bytes)) {
            char b[3] = { hex[0], hex[1], 0 };

            if (!g_ascii_isxdigit(b[0]) || !g_ascii_isxdigit(b[1])) {
                error_setg(errp, "lens-replies: '%s': bad hex", *it);
                return false;
            }
            r->bytes[r->len++] = strtoul(b, NULL, 16);
            hex += 2;
        }
    }
    return true;
}

uint16_t z63_lens_rdy_word(Z63Lens *l, uint16_t value)
{
    if (!l->enabled) {
        return value;
    }
    return (value & ~(1u << Z63_LENS_RDY_BIT)) |
           ((unsigned)l->rdy << Z63_LENS_RDY_BIT);
}

void z63_lens_init(Z63Lens *l, Z63Sio *sio, Z63ExtInt *extint,
                          Z63Stm32 *mcu)
{
    l->sio = sio;
    l->extint = extint;
    l->mcu = mcu;
    l->enabled = true;
    l->word_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, z63_lens_word_tick, l);
    l->rdy_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, z63_lens_rdy_tick, l);
    sio->kick[Z63_LENS_SIO] = z63_lens_kick;
    sio->kick_opaque[Z63_LENS_SIO] = l;
    l->rdy = false;
    z63_lens_set_rdy(l, true);
    z63_lens_power(l);
    error_report("Z63_LENS: a synthetic lens on serial instance %u, ready on "
                 "EXT_INT_%u, request on GPIO port 4 bit %u -- declared "
                 "replies, see nikon-z63-lens.h (-machine lens=on)",
                 Z63_LENS_SIO, Z63_LENS_RDY_LINE, Z63_LENS_REQ_BIT);
}
