// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


/* Native 40c13e58 selects channels, 40c13e9c starts, and 40c13ef0
 * reads four 10-bit results. 40ca5c58 enables bit12 before its wait;
 * 40c13d14 acknowledges status bits1..3 by writing their complement.
 * Functional hypothesis: interrupt enables10..12 map to status1..3;
 * bit3 completes a single scan. No physical units or conversion timing. */
void adc_irq_update(NikonZ9State *s)
{
    qemu_set_irq(s->adc_irq, !!(s->adc_status & (s->adc_config >> 9) & 0xe));
}


bool adc_read(NikonZ9State *s, hwaddr addr, unsigned size, uint64_t *value)
{
    if (!s->adc_fixture || size != 4 || (addr & 3) ||
        addr < 0x0e002000 || addr > 0x0e002044) {
        return false;
    }
    unsigned off = addr - 0x0e002000;
    switch (off) {
    case 0: *value = s->adc_control; return true;
    case 4: *value = s->adc_timing; return true;
    case 8: *value = s->adc_config; return true;
    case 0xc: *value = s->adc_status; return true;
    case 0x10: case 0x14: case 0x18: case 0x1c:
        *value = s->adc_samples[(off - 0x10) / 4]; return true;
    case 0x40: case 0x44:
        *value = s->adc_threshold[(off - 0x40) / 4]; return true;
    default: return false;
    }
}


bool adc_write(NikonZ9State *s, hwaddr addr, uint64_t value, unsigned size)
{
    if (!s->adc_fixture || size != 4 || (addr & 3) ||
        addr < 0x0e002000 || addr > 0x0e002044) {
        return false;
    }
    unsigned off = addr - 0x0e002000;
    switch (off) {
    case 0: {
        unsigned selected = value & 15;
        if (value & ~0x430fULL) {
            return false;
        }
        if (value & 0x100) {
            /* Refuse unsupported continuous/external-trigger work, disabled
             * starts, and absence of host input before changing any state. */
            if (!(value & 0x200) || !selected || (value & 0x4000) ||
                (s->adc_config & 0x300) || !s->adc_input_valid) {
                return false;
            }
            for (unsigned ch = 0; ch < 4; ch++) {
                if (selected & (1u << ch)) {
                    s->adc_samples[ch] = s->adc_input[ch];
                }
            }
            s->adc_control = value & ~0x100u;
            s->adc_status = (s->adc_status & 0xe) | (selected << 4) | 8;
            s->adc_conversions++;
            adc_irq_update(s);
            fprintf(stderr, "Z9_ADC completed scan=%" PRIu64 " selected=%x "
                    "samples=%u:%u:%u:%u pending=%x; explicit synthetic input\n",
                    s->adc_conversions, selected, s->adc_samples[0],
                    s->adc_samples[1], s->adc_samples[2], s->adc_samples[3],
                    s->adc_status & 0xe);
        } else {
            s->adc_control = value;
        }
        return true;
    }
    case 4:
        if (value & ~0x7000ULL) { return false; }
        s->adc_timing = value;
        return true;
    case 8:
        if (value & ~0x1fffULL) { return false; }
        s->adc_config = value;
        adc_irq_update(s);
        return true;
    case 0xc:
        if (value & ~0xffULL) { return false; }
        /* Observed ISR requires W0C, not W1C. Channel/busy fields are RO. */
        s->adc_status &= value | ~0xeu;
        adc_irq_update(s);
        return true;
    case 0x40: case 0x44:
        if (value > 1023) { return false; }
        s->adc_threshold[(off - 0x40) / 4] = value;
        return true;
    default: return false;
    }
}
