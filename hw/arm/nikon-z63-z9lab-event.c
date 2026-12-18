// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


bool event_commit_1508(NikonZ9State *s, hwaddr addr, uint64_t value,
                              unsigned size)
{
    static const uint16_t offsets[15] = {
        0x3020, 0x3064, 0x30bc, 0x30fc, 0x3140, 0x3184, 0x31c8,
        0x320c, 0x3250, 0x3294, 0x32d8, 0x331c, 0x3360, 0x33a4, 0x33e8,
    };
    if (!s->bootstrap_fixtures || size != 4 || value != 1) {
        return false;
    }
    for (unsigned ch = 0; ch < 15; ch++) {
        if (addr == 0x15080000 + offsets[ch]) {
            memcpy(s->event_active_1508[ch], s->event_config_1508[ch],
                   sizeof(s->event_active_1508[ch]));
            /* Native543 enables lane1 through40c2c6e4 then waits without
             * group START on this branch. Model its idle commit as one
             * external preparation boundary. Live source configuration
             * updates do not create a second stream or any image DMA. */
            if (ch == 1 && s->event_secondary_timing_model &&
                !(s->event_control_1508[0] & 1)) {
                s->event_output_group_running |= 2;
                s->event_secondary_commit_requests++;
                event_secondary_timing_update(s);
            }
            fprintf(stderr, "Z9_1508_CONFIG ch=%u words=", ch);
            for (unsigned word = 0; word < (ch == 2 ? 13 : 8); word++) {
                fprintf(stderr, "%s%08x", word ? "," : "", s->event_active_1508[ch][word]);
            }
            fprintf(stderr, " (configuration strobe; no output/event producer)\n");
            return true;
        }
    }
    return false;
}


/* Explicit external status input, not an automatic frame/completion source.
 * Original 40c299f4 reads and W1C-clears first auxiliary +108, then dispatches
 * 41190402. Registration 40c29974 selects INTID 102. Only bits 0/1 have a
 * reviewed consumer (4115ab5c/ab8c). Masked pending retention, zero initial
 * state and level IRQ are functional assumptions; sensor timing is unknown. */
void event_aux0_update_irq(NikonZ9State *s)
{
    if (s->event_aux0_irq) {
        qemu_set_irq(s->event_aux0_irq, s->event1508_aux_model &&
                     (s->event_aux0_pending & s->event_capture_config_1508[0][0x10c / 4]));
    }
}


/* Second auxiliary ISR Z9 40c29a94 / ZR 40e2a260 reads and W1C
 * acknowledges +108, dispatching integer event 41190404. Independent
 * status-only input, no sensor data or hardware timing is inferred. */
void event_aux1_update_irq(NikonZ9State *s)
{
    if (s->event_aux1_irq) {
        qemu_set_irq(s->event_aux1_irq, s->event1508_aux1_model &&
                     (s->event_aux1_pending & s->event_capture_config_1508[1][0x10c / 4]));
    }
}


/* Original INTID ff -> 40c2b214 reads/W1C-clears +54, applies +50,
 * and dispatches object +90 (native 4115a358). The paused bank-one
 * model is not interchangeable with this route. Only explicit bits4/7
 * boundary status are supplied; no pixel DMA/completion is implied. */
void event_global0_update_irq(NikonZ9State *s)
{
    if (s->event_global0_irq) {
        qemu_set_irq(s->event_global0_irq, s->event1508_global0_model &&
                     (s->event_global0_pending & s->event_extended_1508[0x50 / 4]));
    }
    event_front_boundary_update(s);
}


/* Original 40c2b170 registers INTID 101 -> 40c2b214. Its second global
 * bank reads +6c, masks with +68 and dispatches object +98 (4115a7fc).
 * Only bit7 is an explicit functional boundary input: no DMA or pixel
 * completion follows merely from delivering this status. */
void event_global1_update_irq(NikonZ9State *s)
{
    if (s->event_global1_irq) {
        qemu_set_irq(s->event_global1_irq, s->event1508_global1_model &&
                     (s->event_global1_pending & s->event_extended_1508[0x68 / 4]));
    }
}

void event_channel_update_irq(NikonZ9State *s)
{
    if (s->event_channel_irq) {
        qemu_set_irq(s->event_channel_irq, s->event1508_channel_model &&
                     (s->event_pending_1508 & s->event_mask_1508));
    }
    event_front_boundary_update(s);
    primary_capture_deferred_try(s);
}


/* Original ZR period control strobes FRONT0 (+30) after clearing input
 * clock0, while channel0 remains enabled. The old source-gated clock then
 * suppresses the original period counter callback forever. One idle FRONT
 * request owns one independent channel0 boundary; masked status and W1C
 * retain their existing ownership. Routing and period are lab hypotheses,
 * not measured sensor behavior. No image/DMA/OS flag or guest edits occur. */
void event_front_boundary_update(NikonZ9State *s)
{
    bool active = s->event_front_boundary_model &&
        (s->event_front_boundary_pending || (s->event_output0_boundary_model &&
         (s->event_output_group_running & 1))) && s->event_timing_period_ns &&
        !(s->event_control_1508[0] & 1) && (s->event_control_1508[3] & 1) &&
        !(s->event_pending_1508 & 1) &&
        (!s->event_front_global_end_model || !(s->event_global0_pending & 0x80));
    if (!s->event_front_boundary_timer || active == s->event_front_boundary_active) {
        return;
    }
    s->event_front_boundary_active = active;
    if (active) {
        timer_mod(s->event_front_boundary_timer,
                  qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + s->event_timing_period_ns);
    } else {
        timer_del(s->event_front_boundary_timer);
    }
}


void event_front_boundary_expire(void *opaque)
{
    NikonZ9State *s = opaque;
    event_front_boundary_update(s);
    if (!s->event_front_boundary_active) { return; }
    s->event_front_boundary_pending = false;
    s->event_front_boundary_ticks++;
    event_front_boundary_update(s);
    s->event_pending_1508 |= 1;
    s->event_channel_inputs++;
    if (s->event_front_global_end_model) {
        /* The same status-only request's end edge. No input-start bit4,
         * image-ready, pixel completion or OS event is supplied. */
        s->event_global0_pending |= 0x80;
        s->event_global0_inputs++;
    }
    event_channel_update_irq(s);
    event_global0_update_irq(s);
}


/* Optional one-request/one-boundary functional output. Original callbacks
 * re-submit START; retaining it as a perpetual clock in shared70 introduced
 * unsolicited events. Channel-one requests retire before IRQ delivery, so
 * original callbacks may submit the next request. Command self-clear and
 * output-to-input routing are hypotheses, not measured chip behavior.
 * This model never performs image DMA or writes guest state. */
void event_secondary_timing_update(NikonZ9State *s)
{
    bool active = s->event_secondary_timing_model && s->event1508_channel_model &&
        s->event_timing_period_ns && (s->event_control_1508[3] & 2) &&
        (s->event_output_group_running & 2);
    if (!s->event_secondary_timing_timer || active == s->event_secondary_timing_active) {
        return;
    }
    s->event_secondary_timing_active = active;
    if (active) {
        timer_mod(s->event_secondary_timing_timer,
            qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + s->event_timing_period_ns);
    } else {
        timer_del(s->event_secondary_timing_timer);
    }
}


void event_secondary_timing_expire(void *opaque)
{
    NikonZ9State *s = opaque;
    event_secondary_timing_update(s);
    if (!s->event_secondary_timing_active) { return; }
    s->event_secondary_timing_ticks++;
    s->event_output_group_running &= ~2u;
    event_secondary_timing_update(s);
    s->event_pending_1508 |= 2;
    event_channel_update_irq(s);
}


void event_timing_update(NikonZ9State *s)
{
    bool active = s->event1508_timing_model && s->event1508_aux_model &&
        s->event1508_channel_model && s->event_timing_period_ns &&
        (s->event_control_1508[0] & 1) && (s->event_control_1508[3] & 1);
    /* z63-sensor-vd (z9lab_attach.c.in): the clock keeps running while
     * group 0 alone is off; event_timing_active stays the capture state. */
    bool run = active || z63_sensor_timing(s);
    if (!s->event_timing_timer) {
        return;
    }
    if (active) {
        s->z63_sensor_started = true;
    }
    if (active == s->event_timing_active) {
        if (run && !timer_pending(s->event_timing_timer)) {
            timer_mod(s->event_timing_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + s->event_timing_period_ns);
        } else if (!run) {
            timer_del(s->event_timing_timer);
        }
        return;
    }
    s->event_timing_active = active;
    if (active && s->primary_d980_prepared && !s->primary_d980_live_single_model) {
        s->primary_d980_prepared = false;
        s->primary_d980_prepare_cancelled++;
    }
    if (run && !timer_pending(s->event_timing_timer)) {
        timer_mod(s->event_timing_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + s->event_timing_period_ns);
    } else if (!run) {
        timer_del(s->event_timing_timer);
    }
}


void event_timing_expire(void *opaque)
{
    NikonZ9State *s = opaque;
    if (!s->event_timing_active) {
        if (z63_sensor_timing(s)) {
            z63_sensor_frame(s);
            timer_mod(s->event_timing_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + s->event_timing_period_ns);
        }
        return;
    }
    s->event_timing_ticks++;
    /* z63-vd-statistics (z9lab_attach.c.in): one statistics delivery per
     * frame boundary, owed while the last one is unacknowledged. */
    if (s->z63_vd_statistics && statistics_active(s)) {
        if (s->statistics_pending) {
            s->statistics_owed = true;
        } else {
            statistics_tick(s);
        }
    }
    /* Finite input owns RAW/source/channel0 completion. Configured output
     * and diagnostic clocks are independent: retaining their old boundaries
     * does not deliver another input frame or satisfy its source wait.
     * Original input STOP/reset retires the finite owner. Default unchanged;
     * this separation is functional, not measured silicon timing. */
    raw_source_boundary_tick(s);
    primary_d980_tick(s);
    /* Explicit counterfactual: one primary bit2 input at this lab clock
     * boundary. The real callback maps it to 041d0001; neither physical
     * sensor timing nor a pixel transfer is claimed by this input. */
    if (s->engine150c_bit2_model) {
        engine150c_bit2_pulse(s);
    }
    if (s->engine150c_bit6_model) {
        engine150c_bit6_pulse(s);
    }
    /* z63-lv-frame-done (z9lab_attach.c.in): the RAW pipeline's frame on
     * this same capture tick, not on a clock of its own. */
    if (s->raw_pipeline_output_done && s->raw_pipeline_model) {
        if (s->z63_raw_owed < 2) {
            s->z63_raw_owed++;
        }
        raw_pipeline_tick(s);
    }
    s->event_aux0_inputs++;
    if (!primary_d980_finite_input_owned(s)) { s->event_channel_inputs++; }
    /* Opt-in paired auxiliary boundaries. The original4115ab5c maps
     * bit0 to the stop wait1000; bit1 supplies the existing cycle2000.
     * Both follow this configured virtual source, never a guest PC. This
     * is a functional timing assumption, not measured sensor signaling. */
    s->event_aux0_pending |= s->event1508_aux_paired_boundary ? 3 : 2;
    if (!primary_d980_finite_input_owned(s)) { s->event_pending_1508 |= 1; }
    programmed_clock_tick(s);
    event_aux0_update_irq(s);
    event_channel_update_irq(s);
    if (s->event1508_global0_model) {
        /* Pairing at one timestamp is an opt-in functional assumption.
         * Native first-bank bit4 dispatches the observed 02030004,
         * unlike second-bank bit7 whose code remains 02030000 at boot. */
        s->event_global0_pending |= s->event1508_global0_paired_boundary ? 0x90 : 0x80;
        s->event_global0_inputs++;
        event_global0_update_irq(s);
    }
    if (s->event1508_global1_model) {
        s->event_global1_pending |= 0x80;
        s->event_global1_inputs++;
        event_global1_update_irq(s);
    }
    timer_mod(s->event_timing_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + s->event_timing_period_ns);
}


/* Original eight getter/acknowledger pairs: Z9 40c2af6c..b090,
 * ZR 40e2b738..b85c. Explicit polling-only LE32 status latch input;
 * no defaults for absent input and no unreviewed pointer-status IRQ.
 * Write-one clearing is a functional hypothesis, not measured hardware. */
bool event_aux_status_index(hwaddr addr, unsigned size,
                                   unsigned *bank, unsigned *word)
{
    if (size != 4) {
        return false;
    }
    for (unsigned b = 0; b < 2; b++) {
        hwaddr base = 0x15085000 + b * 0x400;
        static const unsigned offsets[] = {0x24, 0x110, 0x118, 0x11c};
        for (unsigned w = 0; w < ARRAY_SIZE(offsets); w++) {
            if (addr == base + offsets[w]) {
                *bank = b;
                *word = w;
                return true;
            }
        }
    }
    return false;
}
