// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


uint32_t *multi_io_word(NikonZ9State *s, hwaddr addr, unsigned size)
{
    if (!s->bootstrap_fixtures || size != 4 || (addr & 3)) {
        return NULL;
    }
    /* Original 40c19aec resets/configures thirteen channels; 40c19d5c arms
     * input capture on channels 10..12. No external input edge is supplied.
     * Data/counter reads, output starts and unrelated controls remain unknown. */
    unsigned off = addr & 255;
    if (addr >= 0x0e001100 && addr < 0x0e001e00 &&
        (off == 0 || off == 4 || off == 8 || off == 0x10 ||
         off == 0x1c || off == 0x24 || off == 0x38 ||
         ((off == 0x28 || off == 0x2c || off == 0x3c) && addr < 0x0e001b00))) {
        return &s->multi_io_config[(addr - 0x0e001100) / 256][off / 4];
    }
    if (addr >= 0x0e000100 && addr < 0x0e000e00 && off <= 8) {
        return &s->multi_io_irq[(addr - 0x0e000100) / 256][off / 4];
    }
    return NULL;
}


/* Functional internal clock: 100 MHz / (divider + 1), not measured silicon
 * timing. Native 40c19aec sets divider/terminal count, 40c19994 starts, and
 * 40c19468 + channel*0x44 consumes W1C status at +0x110. Input capture on
 * channels 10..12 has no source; it remains the explicit retention fixture.
 * Only plain counting and bounded-period completion are implemented here. */
uint64_t multi_counter_tick_ns(NikonZ9State *s, unsigned ch)
{
    return ((uint64_t)s->multi_io_config[ch][1] + 1) * 10;
}


uint32_t multi_counter_value(Z9MultiCounter *c)
{
    uint64_t elapsed = c->running ?
        (qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) - c->epoch_ns) /
        multi_counter_tick_ns(c->owner, c->channel) : 0;
    return c->count + elapsed;
}


void multi_counter_irq_update(Z9MultiCounter *c)
{
    qemu_set_irq(c->owner->multi_counter_irq[c->channel],
                 (c->pending & c->owner->multi_io_irq[c->channel][0]) != 0);
}


void multi_counter_pause(Z9MultiCounter *c)
{
    c->count = multi_counter_value(c);
    c->running = false;
    timer_del(c->timer);
}


bool multi_counter_address(NikonZ9State *s, hwaddr addr)
{
    return s->multi_io_counter_model && (addr == 0x0e000000 ||
        (addr >= 0x0e001000 && addr <= 0x0e001010) ||
        (addr >= 0x0e000100 && addr < 0x0e000b00) ||
        (addr >= 0x0e001100 && addr < 0x0e001b00));
}


bool multi_counter_read(NikonZ9State *s, hwaddr addr, uint64_t *value)
{
    if (addr == 0x0e001000 || addr == 0x0e00100c || addr == 0x0e001010) {
        *value = s->multi_io_control[addr == 0x0e001000 ? 0 : addr == 0x0e00100c ? 1 : 2];
        return true;
    }
    if (addr >= 0x0e001100) {
        unsigned ch = (addr - 0x0e001100) / 256, off = addr & 255;
        if (off == 0xc) {
            *value = multi_counter_value(&s->multi_counter[ch]);
            return true;
        }
    } else if (addr >= 0x0e000100 && addr < 0x0e000b00 && (addr & 255) == 0x10) {
        *value = s->multi_counter[(addr - 0x0e000100) / 256].pending;
        return true;
    }
    uint32_t *word = multi_io_word(s, addr, 4);
    if (word) {
        *value = *word;
        return true;
    }
    return false;
}


bool multi_counter_write(NikonZ9State *s, hwaddr addr, uint32_t value)
{
    if (addr == 0x0e000000 && value <= 1) {
        if (value) {
            s->multi_io_control[0] = 0;
            for (unsigned ch = 0; ch < 10; ch++) {
                Z9MultiCounter *c = &s->multi_counter[ch];
                multi_counter_pause(c);
                c->count = c->pending = c->periods = 0;
                c->reset = false;c->pwm_initialized=false;
                c->pwm_pulse=0;c->pwm_polarity=false;
                memset(s->multi_io_config[ch], 0, sizeof(s->multi_io_config[ch]));
                memset(s->multi_io_irq[ch], 0, sizeof(s->multi_io_irq[ch]));
                multi_counter_irq_update(c);
            }
        }
        return true;
    }
    if (addr == 0x0e001004) {
        s->multi_io_preload = value;
        return true;
    }
    if (addr == 0x0e001008 && !(value & ~0x1fffu)) {
        for (unsigned ch = 0; ch < 10; ch++) {
            if ((value & (1u << ch)) && s->multi_counter[ch].running) {
                return false;
            }
        }
        for (unsigned ch = 0; ch < 13; ch++) {
            if (value & (1u << ch)) {
                s->multi_io_loaded[ch] = s->multi_io_preload;
                if (ch < 10) {
                    s->multi_counter[ch].count = s->multi_io_preload;
                    s->multi_counter[ch].periods = 0;
                }
            }
        }
        return true;
    }
    if ((addr == 0x0e001000 || addr == 0x0e00100c || addr == 0x0e001010) && !(value & ~0x1fffu)) {
        unsigned index = addr == 0x0e001000 ? 0 : addr == 0x0e00100c ? 1 : 2;
        if (index == 2) {
            s->multi_io_control[2] = value;
            return true;
        }
        uint32_t old = s->multi_io_control[index];
        for (unsigned ch = 0; ch < 10; ch++) {
            if ((old ^ value) & (1u << ch)) {
                multi_counter_pause(&s->multi_counter[ch]);
            }
        }
        s->multi_io_control[index] = value;
        /* A native start/gate RMW preserves other channel bits. Do not
         * re-arm unchanged channels, alter their deadlines, or interpret
         * retained PWM settings as a new clock request. New unsupported
         * starts still go through the strict multi_counter_arm contract. */
        for (unsigned ch = 0; ch < 10; ch++) {
            if (((old ^ value) & (1u << ch)) &&
                    !multi_counter_arm(&s->multi_counter[ch])) {
                return false;
            }
        }
        return true;
    }
    if (addr >= 0x0e000100 && addr < 0x0e000b00) {
        unsigned ch = (addr - 0x0e000100) / 256, off = addr & 255;
        Z9MultiCounter *c = &s->multi_counter[ch];
        if (off == 0x10 && !(value & ~9u)) {
            c->pending &= ~value;
        } else if (off == 0 && !(value & ~9u)) {
            s->multi_io_irq[ch][0] = value;
        } else if ((off == 4 || off == 8) && value == 0) {
            s->multi_io_irq[ch][off / 4] = 0;
        } else {
            return false;
        }
        multi_counter_irq_update(c);
        return true;
    }
    if (addr >= 0x0e001100 && addr < 0x0e001b00) {
        unsigned ch = (addr - 0x0e001100) / 256, off = addr & 255;
        Z9MultiCounter *c = &s->multi_counter[ch];
        uint32_t *word = multi_io_word(s, addr, 4);
        if (!word || (off == 0 && value > 1) || (off == 4 && value > 255) ||
            ((off == 0x10 || off == 0x1c || off == 0x24 || off == 0x38) && value > 1)) {
            return false;
        }
        if (off == 0) {
            multi_counter_pause(c);
            c->reset = value;
            if (value) {
                c->count = c->pending = c->periods = 0;
                c->pwm_initialized=false;c->pwm_pulse=0;c->pwm_polarity=false;
                multi_counter_irq_update(c);
            }
            *word = value;
            return multi_counter_arm(c);
        }
        if (c->running) {
            uint32_t *cfg=s->multi_io_config[ch];
            if (cfg[9]==1 && (off==8 || off==0x28 || off==0x2c ||
                (off==0x24 && value==1))) {
                if ((off==0x28 && value>1) ||
                    (off==0x2c && (uint64_t)value>(uint64_t)cfg[2]+1) ||
                    (off==8 && (uint64_t)cfg[11]>(uint64_t)value+1)) { return false; }
                *word=value;return true; /* shadow update; current deadline unchanged */
            }
            return false;
        }
        if (off==0x24 && *word!=value) { c->pwm_initialized=false; }
        *word = value;
        return true;
    }
    return false;
}


char *get_runtime_clock_state(Object *obj, Error **errp)
{
    CPUState *cpu;
    GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"virtual_ns\":%" PRId64
        ",\"virtual_rt_ns\":%" PRId64 ",\"next_deadline_ns\":%" PRId64
        ",\"qtest_accelerator\":%s,\"running\":%s,\"all_cpus_idle\":%s,\"cpus\":[",
        qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL),
        qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL_RT),
        qemu_clock_deadline_ns_all(QEMU_CLOCK_VIRTUAL, QEMU_TIMER_ATTR_ALL),
        qtest_enabled() ? "true" : "false", runstate_is_running() ? "true" : "false",
        all_cpu_threads_idle() ? "true" : "false");
    bool comma = false;
    CPU_FOREACH(cpu) {
        g_string_append_printf(out, "%s{\"index\":%d,\"halted\":%s,\"stopped\":%s,"
            "\"event_pending\":%s,\"event_waiting\":%s,"
            "\"event_sleeps\":%" PRIu64 ",\"event_wakes\":%" PRIu64 "}",
            comma ? "," : "", cpu->cpu_index, cpu->halted ? "true" : "false",
            cpu->stopped ? "true" : "false",
            "false", "false", (uint64_t)0, (uint64_t)0); /* z63: no event patch */
        comma = true;
    }
    g_string_append(out, "]}");
    return g_string_free(out, false);
}
