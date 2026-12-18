// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


bool service_controller_write(NikonZ9State *s, hwaddr addr,
                                     uint64_t value, unsigned size)
{
    static const struct { hwaddr address; uint32_t first, second; } writes[] = {
        {0x0d154340, 0x01ffffff, 0},
        {0x0d154344, 0xf0007fb6, 0x00300000},
        {0x0d154348, 0xfffff0fe, 0},
        {0x0d1508040, 0xfffffffc, 0},
        {0x0d1508000, 0x0000aa02, 0},
        {0x0d1508010, 0x00000020, 0},
    };
    if (!s->bootstrap_fixtures || !s->service_controller_model) {
        return false;
    }
    for (unsigned i = 0; i < ARRAY_SIZE(writes); i++) {
        if (addr != writes[i].address) {
            continue;
        }
        if (size != 4 || (addr & 3) ||
            (value != writes[i].first && value != writes[i].second)) {
            unknown_access(s, addr, value, size, true);
            return true;
        }
        s->service_controller_writes[i]++;
        return true;
    }
    return false;
}


/* Strict functional adapter for the accesses in copied MAIN service code
 * 0x40195000..0x401952f8. Status values are explicit lab inputs; this is not
 * a claim about the physical Expeed register block or its timing. */
bool service_cluster_read(NikonZ9State *s, hwaddr addr,
                                unsigned size, uint64_t *value)
{
    static const hwaddr ready[] = {
        0x11807940, 0x12007940, 0x12807940, 0x13007940,
    };
    static const hwaddr idle[] = {
        0x11807d20, 0x12007d20, 0x12807d20, 0x13007d20,
    };
    static const hwaddr completion[] = {
        0x11807458, 0x12007458, 0x12807458, 0x13007458,
    };
    static const hwaddr retained[] = {
        0x13807450, 0x13807458, 0x13807468,
    };
    if (!s->bootstrap_fixtures || !s->service_controller_model ||
        !s->service_cluster_inputs_valid) {
        return false;
    }
    if (size != 4 || (addr & 3)) {
        for (unsigned i = 0; i < ARRAY_SIZE(ready); i++) {
            if (addr == ready[i] || addr == idle[i] || addr == completion[i]) {
                unknown_access(s, addr, 0, size, false);
                *value = 0;
                return true;
            }
        }
        for (unsigned i = 0; i < ARRAY_SIZE(retained); i++) {
            if (addr == retained[i]) {
                unknown_access(s, addr, 0, size, false);
                *value = 0;
                return true;
            }
        }
        return false;
    }
    for (unsigned i = 0; i < ARRAY_SIZE(ready); i++) {
        if (addr == ready[i]) {
            s->service_cluster_reads[0]++;
            *value = s->service_cluster_ready_input;
            return true;
        }
        if (addr == idle[i]) {
            s->service_cluster_reads[1]++;
            *value = s->service_cluster_busy_input;
            return true;
        }
        if (addr == completion[i]) {
            s->service_cluster_reads[2]++;
            *value = s->service_cluster_completed ?
                     s->service_cluster_completion_input : 0;
            return true;
        }
    }
    for (unsigned i = 0; i < ARRAY_SIZE(retained); i++) {
        if (addr == retained[i]) {
            *value = s->service_cluster_regs[i];
            return true;
        }
    }
    return false;
}


bool service_cluster_write(NikonZ9State *s, hwaddr addr,
                                  uint64_t value, unsigned size)
{
    static const struct { hwaddr address; uint32_t first, second; } writes[] = {
        {0x13807450, 0x80000000, 0},
        {0x13807458, 0x80000000, 0x80010000},
        {0x13807468, 0x80000000, 0x8000001f},
        {0x13807234, 0, 0}, {0x13807800, 0x100, 0},
        {0x13807d00, 2, 0}, {0x0d150100c, 0x08000000, 0},
    };
    if (!s->bootstrap_fixtures || !s->service_controller_model ||
        !s->service_cluster_inputs_valid) {
        return false;
    }
    for (unsigned i = 0; i < ARRAY_SIZE(writes); i++) {
        if (addr != writes[i].address) {
            continue;
        }
        if (size != 4 || (addr & 3) ||
            (value != writes[i].first && value != writes[i].second)) {
            unknown_access(s, addr, value, size, true);
            return true;
        }
        if (i < 6) {
            uint32_t previous = s->service_cluster_regs[i];
            s->service_cluster_regs[i] = value;
            s->service_cluster_writes[i]++;
            if (i == 1 && (previous & 0x10000) &&
                !(value & 0x10000) && (value & 0x80000000)) {
                s->service_cluster_completed = true;
            }
        } else {
            s->service_cluster_writes[i]++;
        }
        return true;
    }
    return false;
}
