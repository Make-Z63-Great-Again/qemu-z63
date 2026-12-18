// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


void statistics_update(NikonZ9State *s)
{
    if (!s->statistics_timer) {
        return;
    }
    if (s->z63_vd_statistics) {
        timer_del(s->statistics_timer);
        if (s->statistics_owed && statistics_active(s) &&
            !s->statistics_pending) {
            s->statistics_owed = false;
            statistics_tick(s);
        }
        return;
    }
    if (!statistics_active(s) || s->statistics_pending) {
        timer_del(s->statistics_timer);
    } else if (!timer_pending(s->statistics_timer)) {
        timer_mod(s->statistics_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 33333333);
    }
}


void statistics_tick(void *opaque)
{
    NikonZ9State *s = opaque;
    const uint32_t *r = s->config150d_latched;
    unsigned bank = r[0x33c / 4] & 1;
    unsigned addr = bank ? 0x370 : 0x350;
    uint64_t encoded = r[addr / 4] | (uint64_t)r[(addr + 4) / 4] << 32;
    uint64_t target = encoded - UINT64_C(0x400000000);
    unsigned records = r[0x348 / 4] + 1;
    if (!statistics_active(s) || s->statistics_pending) {
        return;
    }
    /* Bounded C5.32 software-view profile, observed 146/148/151. Lane1
     * has two enabled records and a 1536-byte slot. Preserve padding and
     * the unclassified second half. Count/format fields are accepted only
     * in the observed states; not a generic 150d hardware specification.
     * 4118a854 is the original inverse of the setter's 4118a83c encoding. */
    if (r[0x310 / 4] != 3 || r[0x314 / 4] != 1 || r[0x340 / 4] != 1 ||
        r[0x344 / 4] > 1 || (r[0x348 / 4] != 0x3f && r[0x348 / 4] != 0x27) ||
        r[0x34c / 4] || r[0x3a8 / 4] != 1536 || encoded >> 34 != 3 ||
        (target & 31) || target < UINT64_C(0xa00000000) ||
        !dma_ram_range(s, target, (uint64_t)records * 1536)) {
        s->statistics_rejects++;
        statistics_update(s);
        return;
    }
    uint8_t row[60];
    for (unsigned n = 0; n < records; n++) {
        for (unsigned y = 0; y < 12; y++) {
            for (unsigned x = 0; x < 30; x++) {
                stw_le_p(row + x * 2, s->statistics_means[y][x]);
            }
            cpu_physical_memory_write(target + (uint64_t)n * 1536 + y * 64, row, sizeof(row));
        }
    }
    s->statistics_target = target;
    s->statistics_frames++;
    s->statistics_bytes += (uint64_t)records * 720;
    s->statistics_records += records;
    s->statistics_last_records = records;
    s->statistics_pending = 0x20;
    s->statistics_events++;
    engine150c_stop_irq_update(s);
    if (s->statistics_frames <= 4) {
        fprintf(stderr, "Z9_STATISTICS_DMA frame=%" PRIu64 " target=%" PRIx64
                " records=%u bytes=%u group1=20; Bayer-derived software-view means, not full ISP\n",
                s->statistics_frames, target, records, records * 720);
    }
}
