// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


/* Native 40c24340 packs descriptors, 40c2423c sets per-channel control.
 * Global launch/stop/status and interrupts are deliberately not implemented. */
/* Z9 native207: actual1f8 object, base15000000 and channel1. The original
 * start40c24250 clears +0, writes a channel bit to +4, clears ch+104, then
 * writes that bit to +8. Functional command staging and immediate snapshot
 * only; physical mask/timing/status semantics are not established. */
uint32_t task1500_ready_mask(NikonZ9State *s)
{
    uint32_t ready = 0;
    for (unsigned ch = 0; ch < 32; ch++) {
        if (s->task1500_valid[ch] != 0xffffd ||
            (s->task_1500_desc[ch][0] != 2 && s->task_1500_desc[ch][0] != 6)) {
            continue;
        }
        for (unsigned id = 0; id < 56; id++) {
            if (s->task1500_route_valid[id] && s->task_1500_selector[id] == (0x20 | ch)) {
                ready |= 1u << ch;
                break;
            }
        }
    }
    return ready;
}


bool task1500_status_address(hwaddr addr, unsigned *ch)
{
    if (addr < 0x15000104 || addr > 0x15002004 || (addr & 0xff) != 4) {
        return false;
    }
    *ch = (addr - 0x15000104) / 0x100;
    return true;
}


/* Original ZR40e24acc/ae0/af4 issue three distinct 1->0 global
 * strobes beyond the32 per-channel descriptor window. Retention/edge
 * accounting only; no guessed task reset, DMA, status or IRQ side effect. */
bool task1500_global_pulse_access(NikonZ9State *s, hwaddr addr,
                                        uint64_t *value, unsigned size, bool write)
{
    if (!s->task1500_global_pulse_model || addr<0x15002100 || addr>0x15002108 || (addr&3)) { return false; }
    unsigned i=(addr-0x15002100)/4;
    if (size!=4 || !s->bootstrap_fixtures) { goto invalid; }
    if (!write) { *value=s->task1500_global_pulse[i];return true; }
    if (*value>1 || *value==s->task1500_global_pulse[i]) { goto invalid; }
    s->task1500_global_pulse[i]=*value;
    if (*value) { s->task1500_global_pulse_asserts[i]++; }
    else { s->task1500_global_pulse_releases[i]++; }
    return true;
invalid:
    unknown_access(s,addr,*value,size,write);if (!write) { *value=0; }return true;
}


bool task1500_control_write(NikonZ9State *s, hwaddr addr, uint64_t value, unsigned size)
{
    unsigned ch;
    bool status = task1500_status_address(addr, &ch);
    if (!s->bootstrap_fixtures || !s->task1500_control_model ||
        (!status && addr != 0x15000000 && addr != 0x15000004 &&
         addr != 0x15000008 && addr != 0x1500000c)) {
        return false;
    }
    bool zr_clear = status && value == 0xff &&
        object_dynamic_cast(OBJECT(s), MACHINE_TYPE_NAME("nikon-zr-lab"));
    if (size != 4 || (status ? value != 0 && !zr_clear : !value)) {
        unknown_access(s, addr, value, size, true);
        return true;
    }
    if (status) {
        /* ZR 40e249b0 start and 40e24b08 descriptor setter write 0xff
         * where the Z9 start writes zero. Both clear an explicitly empty
         * functional status input here. This does not produce task data,
         * report a completion, or establish nonempty status semantics. */
        /* No task result producer exists yet. Only original empty-status
         * clear/readback is supplied; nonzero events remain unsupported. */
        s->task1500_status_clear_seen |= 1u << ch;
        s->task1500_status_clears++;
    } else if (addr == 0x15000000) {
        /* Native 40c2428c clears each channel on capture shutdown; the next
         * 40c24250 issues clear/arm/status-clear/start without a +0xc stop.
         * Thus this is also a control reset, not merely an IRQ acknowledgment.
         * The model has no in-flight task DMA: cancel control admission only,
         * retain descriptors/last snapshot, and emit no completion or pixels.
         * ack_last/ack_writes retain their historical diagnostic names. */
        s->task1500_active &= ~(uint32_t)value;
        s->task1500_arm_seen &= ~(uint32_t)value;
        s->task1500_status_clear_seen &= ~(uint32_t)value;
        s->engine_1500_init = value;
        s->task1500_ack_writes++;
    } else if (addr == 0x15000004 || addr == 0x15000008) {
        uint32_t bit = value;
        if ((bit & (bit - 1)) || (bit & ~task1500_ready_mask(s)) ||
            (addr == 0x15000008 && ((bit & s->task1500_active) ||
              (bit & ~s->task1500_arm_seen) || (bit & ~s->task1500_status_clear_seen)))) {
            unknown_access(s, addr, value, size, true);
            return true;
        }
        if (addr == 0x15000004) {
            s->task1500_arm_seen |= bit;
            s->task1500_status_clear_seen &= ~bit;
        } else {
            ch = ctz32(bit);
            memcpy(s->task1500_latched[ch], s->task_1500_desc[ch], sizeof(s->task1500_latched[ch]));
            s->task1500_active |= bit;
            s->task1500_starts++;
        }
    } else {
        uint32_t bit = value;
        if ((bit & (bit - 1)) || (bit & ~s->task1500_active)) {
            unknown_access(s, addr, value, size, true);
            return true;
        }
        /* Functional immediate empty stop; no running task or data exists. */
        s->task1500_active &= ~bit;
        s->task1500_arm_seen &= ~bit;
        s->task1500_status_clear_seen &= ~bit;
        s->task1500_stops++;
    }
    fprintf(stderr, "Z9_1500_CONTROL cpu=%d pc=%" PRIx64 " addr=%" HWADDR_PRIx
            " value=%" PRIx64 " active=%x; no task data/completion\n",
            current_cpu ? current_cpu->cpu_index : -1,
            current_cpu ? ARM_CPU(current_cpu)->env.pc : 0, addr, value, s->task1500_active);
    return true;
}
