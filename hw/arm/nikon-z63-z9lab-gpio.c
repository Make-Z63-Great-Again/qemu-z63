// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


/* Z9 C5.32 native GPIO descriptors observed in run446:
 * logical23/24 -> input0d15100c bits4/5, IRQ bank0 bits4/5, INTID59/60.
 * Original40c16258 acknowledges +10, reads the input and rearms polarity.
 * This opt-in functional edge model covers those two inputs only. Timing,
 * debounce and other pins remain unmodeled. ZR C1.11 run240 confirms
 * the same two input/IRQ bindings; its original ISR is40e168c0 and
 * capture callback411c6e8c. Other logical pins differ between models.
 */
void ccomp_gpio_update(NikonZ9State *s)
{
    if (s->ccomp_gpio_irq) {
        qemu_set_irq(s->ccomp_gpio_irq, s->ccomp_gpio_model &&
            (s->gpio_irq_config[0][2] & ~s->gpio_irq_config[0][0] & 0x80));
    }
}


void ccomp_gpio_feedback(void *opaque)
{
    NikonZ9State *s = opaque;
    if (!s->ccomp_gpio_request || s->ccomp_gpio_level) { return; }
    s->ccomp_gpio_level = true;
    s->syscon[0x100c / 4] |= 0x80;
    s->ccomp_gpio_responses++;
    if (s->gpio_irq_config[0][5] & s->gpio_irq_config[0][6] & 0x80) {
        s->gpio_irq_config[0][2] |= 0x80;
    }
    ccomp_gpio_update(s);
}


bool ccomp_gpio_write(NikonZ9State *s, hwaddr addr, uint64_t value, unsigned size)
{
    if (!s->ccomp_gpio_model || addr != 0x0d15100c || size != 4 ||
        (value != 0x10000000 && value != 0x10001000)) { return false; }
    bool request = value & 0x1000;
    /* Original GPIO output uses upper16 write mask. Preserve unrelated
     * MCU transport and shutter contacts sharing this port. */
    s->syscon[0x100c / 4] = (s->syscon[0x100c / 4] & ~0x1000u) | (value & 0x1000);
    if (request && !s->ccomp_gpio_request) {
        s->ccomp_gpio_requests++;
        timer_mod(s->ccomp_gpio_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 100000);
    } else if (!request) {
        timer_del(s->ccomp_gpio_timer);
        s->ccomp_gpio_level = false;
        s->syscon[0x100c / 4] &= ~0x80u;
    }
    s->ccomp_gpio_request = request;
    return true;
}


void capture_gpio_update(NikonZ9State *s)
{
    if (!s->capture_gpio_model) {
        return;
    }
    uint32_t pending = s->gpio_irq_config[0][2] & ~s->gpio_irq_config[0][0];
    for (unsigned i = 0; i < 2; i++) {
        if (s->capture_gpio_irq[i]) {
            qemu_set_irq(s->capture_gpio_irq[i], s->capture_gpio_model &&
                         (pending & (1u << (4 + i))));
        }
    }
}


/* 40c15fc0 mask RMW, 40c15d80 polarity/type RMW, 40c16258 ISR.
 * Unmodeled pins have no edge source; +0x10 acknowledges pending (W1C).
 */
uint32_t *gpio_irq_word(NikonZ9State *s, hwaddr addr, unsigned size)
{
    hwaddr base = addr & ~UINT64_C(0x1f);
    if (!s->bootstrap_fixtures || size != 4 || (addr & 3) ||
        (base != 0x0c86e000 && base != 0x0c86f000)) {
        return NULL;
    }
    unsigned off = addr & 0x1f;
    if (off == 0 || off == 4 || off == 8 || off == 0x10 ||
        off == 0x14 || off == 0x18) {
        return &s->gpio_irq_config[(addr >> 12) & 1][off / 4];
    }
    return NULL;
}
