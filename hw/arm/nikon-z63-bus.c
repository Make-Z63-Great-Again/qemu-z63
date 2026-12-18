// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"


uint64_t z63_release_read(void *opaque, hwaddr offset, unsigned size)
{
    NikonZ63State *s = opaque;
    uint64_t front;

    /* ../zr-qemu's video models own six offsets of this page -- the
     * seven-bit hold/release bundle, video reset 15, the NR mask, the
     * peripheral selection and its acknowledgement -- and a movie
     * recording cannot start without them. They are asked first, as every
     * register window in this board asks them, and they decline anything
     * else, so the controller below still answers all of its own. */
    if (z63_front_read(Z63_RELEASE_BASE + offset, size, &front)) {
        return front;
    }

    if (offset == 0x44) {
        return s->release_status;
    }
    if (offset >= 0x240 && offset < 0x24c && !(offset & 3)) {
        return s->reset_word[(offset - 0x240) / 4];
    }
    if (offset >= 0x340 && offset < 0x34c && !(offset & 3)) {
        return s->reset_word[3 + (offset - 0x340) / 4];
    }
    z63_stop_read("RESET", Z63_RELEASE_BASE + offset, size);
    return 0;
}
