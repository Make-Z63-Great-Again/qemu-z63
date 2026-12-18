// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"

void video_secondary_sensor_cancel(NikonZ9State *s)
{
    if (s->video_secondary_sensor_ready) {
        s->video_secondary_sensor_ready=false;s->video_secondary_sensor_cancels++;
    }
}


/* Native385 control selector/command. Its snapshot is applied atomically,
 * then the original command polling acknowledges it. No physical power,
 * clock latency, DMA or IRQ/media completion is inferred. */
bool video_peripheral_access(NikonZ9State *s, hwaddr addr,
                                    uint64_t *value, unsigned size, bool write)
{
    if (!s->video_peripheral_control_model ||
        (addr != 0x0d154030 && addr != 0x0d154150)) { return false; }
    if (size != 4 || !s->bootstrap_fixtures) { goto invalid; }
    if (!write) {
        if (addr == 0x0d154150) { *value = s->video_peripheral_selection; }
        else {
            *value = s->video_peripheral_pending;s->video_peripheral_polls++;
            s->video_peripheral_pending = false;
        }
        return true;
    }
    if (addr == 0x0d154150) {
        if ((*value != 7 && *value != 3) || s->video_peripheral_pending) { goto invalid; }
        s->video_peripheral_selection = *value;return true;
    }
    if (*value != 1 || !s->video_peripheral_selection || s->video_peripheral_pending) { goto invalid; }
    s->video_peripheral_latched = s->video_peripheral_selection;
    s->video_peripheral_pending = true;s->video_peripheral_commands++;return true;
invalid:
    unknown_access(s,addr,*value,size,write);if (!write) { *value=0; }return true;
}


/* ZR reset table4184c514 and Z9 table416064b4 agree: IDs4a/4b
 * are bank8 bits23/24. Native396 REC reaches original40e36bb8 release.
 * This admits only an empty reset lifecycle, not NR computation or IRQs.
 * Already-produced source/packet/decoder/ISP work must retain ownership. */
/* Original ZR40e36c3c..370c0: global control, two processing
 * ports, eight32-byte slot records, coefficient configuration and W1C.
 * This models retained initialization only. It does not turn an IRQ-enable
 * write or a configured descriptor into a processed frame or shader result. */
bool video_processing_word(unsigned off)
{
    if (off&3) { return false; }
    if (off<=0x14 || off==0x100) { return true; }
    if (off>=0x120 && off<=0x18c && off!=0x17c) { return true; }
    return off>=0x200 && off<0x300 && (off&0x1f)<=0x18;
}

bool video_processing_port_initialized(NikonZ9State *s,unsigned port)
{
    /* Initial control, mode and the whole coefficient generation must be
     * submitted before arming. Slot payload addresses remain opaque until
     * a separately implemented actual DMA request consumes them. */
    if ((s->video_processing_valid[port][0]&UINT64_C(0x1e))!=UINT64_C(0x1e) ||
        !(s->video_processing_valid[port][1]&1)) { return false; }
    for (unsigned off=0x120;off<=0x18c;off+=4) {
        if (off==0x17c) { continue; }
        unsigned word=off/4;
        if (!(s->video_processing_valid[port][word/64]&(UINT64_C(1)<<(word%64)))) { return false; }
    }
    return true;
}

bool video_processing_config_access(NikonZ9State *s,hwaddr addr,
                                          uint64_t *value,unsigned size,bool write)
{
    if (!s->video_processing_config_model) { return false; }
    bool global=addr>=0x16018000 && addr<0x16018010;
    unsigned port=addr>=0x1601a000 ? 1 : 0;
    hwaddr base=global ? 0x16018000 : (port ? 0x1601a000 : 0x16019000);
    if (!global && !(addr>=base && addr<base+0x300)) { return false; }
    unsigned off=addr-base,words=size/4;
    bool width_ok=size==4 || (!global && size==8 && off>=0x100 && video_processing_word(off+4));
    if ((addr&3) || !width_ok || (!global && !video_processing_word(off))) { goto invalid; }
    uint32_t *r=global ? s->video_processing_global : s->video_processing_ports[port];
    if (!write) {
        /* Aggregate status is owned by actual enabled producer completion.
         * Unimplemented raw-processing ports still have no pending work. */
        *value=(!global && off==0x14) ? 0 : r[off/4];
        if (size==8) { *value|=(uint64_t)r[off/4+1]<<32; }
        s->video_processing_reads++;return true;
    }
    /* Original ISR40e36ccc/40e36d3c acquires/releases the shared interrupt
     * reference through global+4 while data DMA can still be owned. This
     * control and aggregate acknowledge cannot replace DMA configuration. */
    /* Configure an unarmed target while upstream owns its source.
     * These ports still have no processing/DMA implementation. Retained
     * configuration must not retire any source packet, decoder or ISP owner. */
    bool target_setup = s->video_initial_reset_model &&
        (global ? (!s->video_processing_ports[0][0] && !s->video_processing_ports[1][0]) :
            (!s->video_processing_ports[port][0] || (off == 0 && !*value) ||
             (off == 8 && !((s->video_processing_ports[port][2] ^ *value) & ~UINT64_C(1)))));
    if (!(global && (off==4 || off==12)) && !target_setup && !video_processing_input_idle(s)) { goto invalid; }
    if (global) {
        if ((off==0 || off==4) ? *value>1 : off==8 ? *value!=0x111 : *value>UINT32_MAX) { goto invalid; }
        if (off==12) { s->video_processing_status_acks++;return true; }
    } else {
        if ((off==0 || off==4) && *value>1) { goto invalid; }
        if (off==8 && (*value&~UINT64_C(0xff))) { goto invalid; }
        if (off==12 && *value) { goto invalid; }
        if (off==0x14) { s->video_processing_status_acks++;return true; }
        /* Original40e3700c toggles bit0 through read/modify/write even
         * while the port is armed. Retain that mask; no pending producer
         * exists here, so it cannot itself complete a frame. */
        if (r[0] && !(off==0 && !*value) && !(off==8 && !((r[2]^*value)&~UINT64_C(1)))) { goto invalid; }
        if (off==0 && *value && (!video_processing_port_initialized(s,port) ||
                s->video_processing_global[2]!=0x111)) { goto invalid; }
    }
    for (unsigned i=0;i<words;i++) {
        unsigned word=off/4+i;r[word]=*value>>(i*32);
        if (!global) { s->video_processing_valid[port][word/64]|=UINT64_C(1)<<(word%64); }
    }
    s->video_processing_writes++;return true;
invalid:
    unknown_access(s,addr,*value,size,write);if (!write) { *value=0; }return true;
}


/* Both original tables: IDf -> bank0/bit15. Native494's release
 * precedes any implemented work for this target. Keep only that unit's
 * empty reset latch; no other reset/packet/IRQ or pixel ownership changes.
 * Its physical identity is unmeasured; revisit its owner when adding work. */
bool video_reset15_access(NikonZ9State *s, hwaddr addr, uint64_t value, unsigned size)
{
    if (!s->video_initial_reset_model || (addr != 0x0d154240 && addr != 0x0d154340) ||
            !(value & 0x8000)) { return false; }
    if (size != 4 || value != 0x8000) {
        unknown_access(s, addr, value, size, true); return true;
    }
    s->video_reset15_released = addr == 0x0d154240;
    if (s->video_reset15_released) { s->video_reset15_releases++; }
    else { s->video_reset15_asserts++; }
    return true;
}

bool video_nr_fresh_release(NikonZ9State *s, hwaddr addr, uint64_t value, unsigned size)
{
    if (!s->video_initial_reset_model || addr != 0x0d154248 || size != 4 ||
            !value || (value & ~UINT64_C(0x01800000))) { return false; }
    for (unsigned p = 0; p < 2; p++) {
        uint32_t bit = UINT32_C(0x00800000) << p;
        if (!(value & bit)) { continue; }
        if ((s->peripheral_release8 & bit) || s->video_processing_ports[p][0] ||
                video_processing_port_initialized(s, p)) { return false; }
    }
    return true;
}

/* An untouched, released port owns neither descriptors nor work. Reset
 * only its latch; upstream packets and the other NR port remain independent.
 * A partially configured or active target must use the existing drain path. */
bool video_nr_empty_assert(NikonZ9State *s, hwaddr addr,
                                  uint64_t value, unsigned size)
{
    if (!s->video_initial_reset_model || addr!=0x0d154348 || size!=4 ||
        !value || (value&~UINT64_C(0x01800000)) ||
        (s->peripheral_release8 & value)!=value) { return false; }
    for (unsigned p=0;p<2;p++) {
        if (!(value & (UINT32_C(0x00800000)<<p))) { continue; }
        for (unsigned w=0;w<ARRAY_SIZE(s->video_processing_ports[p]);w++) {
            if (s->video_processing_ports[p][w]) { return false; }
        }
    }
    return true;
}
