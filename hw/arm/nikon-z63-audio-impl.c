// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"

void z63_audio_log(Z63Audio *a, const char *what, uint16_t reg,
                          uint16_t value)
{
    uint64_t n = a->writes + a->reads;

    if (n <= Z63_AUDIO_LOG) {
        error_report("Z63_AUDIO: %s reg 0x%04x = 0x%04x%s", what, reg, value,
                     n == Z63_AUDIO_LOG ? " (further accesses not logged)"
                                        : "");
    }
}

uint16_t z63_audio_word(void *opaque, unsigned inst, uint16_t out)
{
    Z63Audio *a = opaque;
    uint16_t in = 0;

    switch (a->state) {
    case Z63_AUDIO_ADDR:
        a->reg = out & 0x7fff;
        if (a->reg >= Z63_AUDIO_REGS) {
            a->state = Z63_AUDIO_DONE;
            goto stray;
        }
        a->state = (out & 0x8000) ? Z63_AUDIO_READ : Z63_AUDIO_WRITE;
        break;
    case Z63_AUDIO_WRITE:
        a->regs[a->reg] = out;
        a->writes++;
        z63_audio_log(a, "write", a->reg, out);
        a->state = Z63_AUDIO_DONE;
        break;
    case Z63_AUDIO_READ:
        in = a->regs[a->reg];
        a->reads++;
        z63_audio_log(a, "read", a->reg, in);
        a->state = Z63_AUDIO_DONE;
        break;
    case Z63_AUDIO_DONE:
    stray:
        if (a->stray++ == 0) {
            error_report("Z63_AUDIO: word 0x%04x outside the two transfer "
                         "shapes (pc=0x%" PRIx64 "); answered 0 -- see "
                         "nikon-z63-audio.h", out, z63_current_pc());
        }
        break;
    }
    return in;
}

void z63_audio_clock(void *opaque)
{
    Z63Audio *a = opaque;

    z63_sio_clock(a->sio, Z63_AUDIO_SIO_INST, Z63_SIO_FIFO, z63_audio_word,
                  a);
}

void z63_audio_kick(void *opaque, unsigned inst)
{
    Z63Audio *a = opaque;
    unsigned words = a->sio->pio[inst].tx_queued;

    if (!timer_pending(a->timer)) {
        timer_mod(a->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                  (int64_t)words * Z63_SIO_SINK_NS);
    }
}

void z63_audio_cs(Z63Audio *a, uint16_t port_word)
{
    bool selected = !(port_word & (1u << Z63_AUDIO_CS_BIT));

    if (!a->attached || selected == a->selected) {
        return;
    }
    a->selected = selected;
    if (selected) {
        a->state = Z63_AUDIO_ADDR;
    }
}

void z63_audio_init(Z63Audio *a, Z63Sio *sio, bool attach)
{
    a->sio = sio;
    if (!attach) {
        return;
    }
    if (sio->kick[Z63_AUDIO_SIO_INST]) {
        error_report("Z63_AUDIO: serial instance %u already has a peer",
                     Z63_AUDIO_SIO_INST);
        exit(1);
    }
    a->attached = true;
    a->state = Z63_AUDIO_DONE;          /* until the first chip select */
    a->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, z63_audio_clock, a);
    sio->kick[Z63_AUDIO_SIO_INST] = z63_audio_kick;
    sio->kick_opaque[Z63_AUDIO_SIO_INST] = a;
    error_report("Z63_AUDIO: codec register file on serial instance %u, "
                 "chip select GPIO port %u bit %u (declared: starts at zero; "
                 "see nikon-z63-audio.h, -machine audio-codec=)",
                 Z63_AUDIO_SIO_INST, Z63_AUDIO_CS_PORT, Z63_AUDIO_CS_BIT);
}
