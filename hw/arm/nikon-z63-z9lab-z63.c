// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


/* Z 6III (z63-lv-frame-done, z9lab_attach.c.in): the words the live
 * view's histogram writes to the RSZ E unit (instance 14, 0x15430100) --
 * sub_40C2767C's geometry (from sub_40C26618, base + 0x10100) and the
 * start 0x40c27670 (sub_40C2614C) -- with the bits each store can set. */
uint32_t z63_e_histogram_mask(unsigned off)
{
    switch (off) {
    case 0x00: return 1;            /* start */
    case 0x04: return 0xf3;         /* 2 + 4 bits */
    case 0x08: return 0xf;          /* four enables */
    case 0x0c: return 0x7f7f;       /* two 7-bit fields */
    case 0x10: return 0xfff;        /* byte | byte << 4 | 3 bits << 8 */
    case 0x20: case 0x24: case 0x28: case 0x2c:
        return 0x07ff07ff;          /* 11-bit pairs */
    case 0x30: return 0x7ff;
    case 0x40: return 0x1fff1fff;   /* 13-bit pair */
    case 0x44: return 0x1fff;
    default: return 0;
    }
}


int z63_playback_resize_offset(unsigned off)
{
    for (unsigned i = 0; i < ARRAY_SIZE(z63_playback_resize_offsets); i++) {
        if (z63_playback_resize_offsets[i] == off) {
            return i;
        }
    }
    return -1;
}


void z63_jdec_fail(NikonZ9State *s, unsigned b, const char *why)
{
    s->z63_jdec_phase[b] = 0;
    s->z63_jdec_hold[b] = 0;
    s->z63_jdec_core[b] = 0;
    s->z63_jdec_pending[b] |= 0x20400000;
    s->z63_jdec_errors++;
    fprintf(stderr, "Z63_JPEG_DECODE core=%u: %s; error status\n", b, why);
    z63_jdec_irq_update(s, b);
}


void z63_sensor_frame(NikonZ9State *s)
{
    s->event_pending_1508 |= 1;
    s->event_channel_inputs++;
    event_channel_update_irq(s);
    if (s->event1508_global0_model) {
        s->event_global0_pending |= 0x80;
        s->event_global0_inputs++;
        event_global0_update_irq(s);
    }
    if (s->z63_sensor_frames++ == 0) {
        fprintf(stderr, "Z63_1508: sensor frame (channel bit 0, global0 bit "
                "7) with capture group 0 off -- see z9lab_attach.c.in\n");
    }
}
