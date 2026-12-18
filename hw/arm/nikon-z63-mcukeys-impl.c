// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"

void z63_mcukey_drive(Z63Stm32 *m, const Z63McuKey *k, bool down)
{
    if (k->expander) {
        z63_stm32_expander_set(m, k->expander, k->bit, down);
    } else {
        z63_stm32_gpio_drive(&m->gpio[k->port], k->bit, !down);
    }
}

const Z63McuKey *z63_mcukey_find(const char *name)
{
    for (size_t i = 0; i < ARRAY_SIZE(z63_mcu_key_map); i++) {
        if (!strcmp(z63_mcu_key_map[i].name, name)) {
            return &z63_mcu_key_map[i];
        }
    }
    return NULL;
}

void z63_mcukeys_init(Z63Stm32 *m)
{
    for (size_t i = 0; i < ARRAY_SIZE(z63_mcu_key_idle_pins); i++) {
        z63_stm32_gpio_drive(&m->gpio[z63_mcu_key_idle_pins[i][0]],
                             z63_mcu_key_idle_pins[i][1], 1);
    }
}

nikon_z63_nikon_z63_mcukeys_anon_z63_mcuin_t z63_mcuin = {
    .dial = {
        { "dial-main", 4, 7, 13 },      /* PE7, PE13 */
        { "dial-sub", 5, 11, 14 },      /* PF11, PF14 */
    },
};

unsigned z63_mcudial_phase(Z63Stm32 *m, const Z63McuDial *d)
{
    uint16_t idr = z63_stm32_gpio_idr(&m->gpio[d->port]);

    return ((idr >> d->pin_a) & 1) << 1 | ((idr >> d->pin_b) & 1);
}

void z63_mcudial_tick(void *opaque)
{
    static const uint8_t gray[4] = { 0, 1, 3, 2 };
    Z63Stm32 *m = opaque;
    bool more = false;

    for (unsigned i = 0; i < ARRAY_SIZE(z63_mcuin.dial); i++) {
        Z63McuDial *d = &z63_mcuin.dial[i];
        unsigned k = 0, at, next;

        if (!d->pending) {
            continue;
        }
        at = z63_mcudial_phase(m, d);
        while (gray[k] != at) {
            k++;
        }
        next = gray[(k + (d->pending > 0 ? 1 : 3)) & 3];
        z63_stm32_gpio_drive(&m->gpio[d->port], d->pin_a, next >> 1);
        z63_stm32_gpio_drive(&m->gpio[d->port], d->pin_b, next & 1);
        if (++d->phases == 4) {
            d->phases = 0;
            d->pending += d->pending > 0 ? -1 : 1;
        }
        more |= d->pending != 0;
    }
    if (more) {
        timer_mod(z63_mcuin.timer,
                  qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                  Z63_MCU_DIAL_PHASE_NS);
    }
}

bool z63_mcuin_token(Z63Stm32 *m, const char *token, bool apply,
                            Error **errp)
{
    g_autofree char *name = g_strdup(token);
    char *value = strchr(name, '=');
    long n;

    *value++ = 0;
    for (unsigned i = 0; i < ARRAY_SIZE(z63_mcuin.dial); i++) {
        Z63McuDial *d = &z63_mcuin.dial[i];

        if (strcmp(name, d->name)) {
            continue;
        }
        if (qemu_strtol(value, NULL, 10, &n) || !n || n < -127 || n > 127) {
            error_setg(errp, "mcu-keys: %s wants +N or -N detents, 1..127",
                       name);
            return false;
        }
        /* Turns the same way queue up; a turn back while one is still
         * playing would cut a detent short, so it waits its turn. */
        if (d->pending && (n > 0) != (d->pending > 0)) {
            error_setg(errp, "mcu-keys: %s is still turning the other way "
                       "(%d detents left)", name, d->pending);
            return false;
        }
        if (apply) {
            if (!z63_mcuin.timer) {
                z63_mcuin.timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                               z63_mcudial_tick, m);
            }
            d->pending += n;
            if (!timer_pending(z63_mcuin.timer)) {
                z63_mcudial_tick(m);
            }
        }
        return true;
    }
    if (!strcmp(name, "mode")) {
        long level = -1;

        for (unsigned i = 0; i < ARRAY_SIZE(z63_mcu_mode_ladder); i++) {
            if (!g_ascii_strcasecmp(value, z63_mcu_mode_ladder[i].name)) {
                level = (z63_mcu_mode_ladder[i].lo +
                         z63_mcu_mode_ladder[i].hi) / 2;
            }
        }
        if (level < 0 && (qemu_strtol(value, NULL, 0, &level) ||
                          level < 0 || level > 4095)) {
            error_setg(errp, "mcu-keys: mode=%s is not a position or a "
                       "level 0..4095", value);
            return false;
        }
        if (apply) {
            m->adc.input[Z63_MCU_MODE_ADC][Z63_MCU_MODE_CHANNEL] = level;
        }
        return true;
    }
    if (!strcmp(name, "lever")) {
        bool video = !strcmp(value, "video");

        if (!video && strcmp(value, "photo")) {
            error_setg(errp, "mcu-keys: lever=photo or lever=video");
            return false;
        }
        if (apply) {
            z63_stm32_expander_set(m, Z63_MCU_LEVER_EXPANDER,
                                   Z63_MCU_LEVER_BIT, video);
        }
        return true;
    }
    if (!strcmp(name, "power")) {
        bool off = !strcmp(value, "off");

        if (!off && strcmp(value, "on")) {
            error_setg(errp, "mcu-keys: power=on or power=off");
            return false;
        }
        if (apply) {
            z63_stm32_gpio_drive(&m->gpio[Z63_MCU_POWER_PORT],
                                 Z63_MCU_POWER_PIN, off);
        }
        return true;
    }
    error_setg(errp, "mcu-keys: unknown control '%s'", name);
    return false;
}

bool z63_mcukeys_set(Z63Stm32 *m, const char *list, Error **errp)
{
    g_auto(GStrv) names = g_strsplit_set(list ? list : "", ":,", -1);
    bool held[ARRAY_SIZE(z63_mcu_key_map)] = { false };
    bool keys = !list || !*list;

    for (char **n = names; *n; n++) {
        const Z63McuKey *k;

        if (!**n) {
            continue;
        }
        if (strchr(*n, '=')) {
            if (!z63_mcuin_token(m, *n, false, errp)) {
                return false;
            }
            continue;
        }
        keys = true;
        k = z63_mcukey_find(*n);
        if (!k) {
            error_setg(errp, "mcu-keys: unknown key '%s'", *n);
            return false;
        }
        held[k - z63_mcu_key_map] = true;
        if (k->also) {
            held[z63_mcukey_find(k->also) - z63_mcu_key_map] = true;
        }
    }
    for (char **n = names; *n; n++) {
        if (strchr(*n, '=')) {
            z63_mcuin_token(m, *n, true, &error_abort);
        }
    }
    if (!keys) {
        error_report("Z63_MCUKEYS: controls: %s", list);
        return true;
    }
    for (size_t i = 0; i < ARRAY_SIZE(z63_mcu_key_map); i++) {
        z63_mcukey_drive(m, &z63_mcu_key_map[i], held[i]);
    }
    error_report("Z63_MCUKEYS: held: %s", list && *list ? list : "(none)");
    return true;
}

uint16_t z63_mcukeys_contacts(Z63Stm32 *m)
{
    Z63Stm32Gpio *g = &m->gpio[6];      /* port G */
    uint16_t closed = g->driven & ~g->level;

    return (((closed >> 1) & 1) << Z63_RELEASE_HALF_BIT) |
           (((closed >> 13) & 1) << Z63_RELEASE_FULL_BIT);
}

void z63_mcukeys_kbd(Z63Stm32 *m, int qcode, bool down)
{
    static const struct { int qcode; const char *name; } map[] = {
        { Q_KEY_CODE_UP, "up" }, { Q_KEY_CODE_DOWN, "down" },
        { Q_KEY_CODE_LEFT, "left" }, { Q_KEY_CODE_RIGHT, "right" },
        { Q_KEY_CODE_RET, "ok" }, { Q_KEY_CODE_KP_ENTER, "ok" },
        { Q_KEY_CODE_M, "menu" }, { Q_KEY_CODE_P, "play" },
        { Q_KEY_CODE_BACKSPACE, "delete" }, { Q_KEY_CODE_DELETE, "delete" },
        { Q_KEY_CODE_H, "half" }, { Q_KEY_CODE_SPC, "full" },
        { Q_KEY_CODE_D, "disp" }, { Q_KEY_CODE_I, "i" },
        { Q_KEY_CODE_F1, "fn" }, { Q_KEY_CODE_F2, "fn2" },
        { Q_KEY_CODE_R, "movie" }, { Q_KEY_CODE_A, "af-on" },
        { Q_KEY_CODE_EQUAL, "zoom-in" }, { Q_KEY_CODE_MINUS, "zoom-out" },
        { Q_KEY_CODE_W, "ss-up" }, { Q_KEY_CODE_S, "ss-down" },
        { Q_KEY_CODE_Q, "ss-left" }, { Q_KEY_CODE_E, "ss-right" },
    };

    for (size_t i = 0; i < ARRAY_SIZE(map); i++) {
        if (map[i].qcode == qcode) {
            const Z63McuKey *k = z63_mcukey_find(map[i].name);

            z63_mcukey_drive(m, k, down);
            if (k->also) {
                z63_mcukey_drive(m, z63_mcukey_find(k->also), down);
            }
            return;
        }
    }
}
