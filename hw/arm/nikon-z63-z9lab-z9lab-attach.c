// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


bool get_config150d_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->config150d_model;
}


void set_config150d_model(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->config150d_model = value;
}


char *get_config150d_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"writes\":[%" PRIu64 ",%" PRIu64
                           "],\"input_frames\":0,\"processed_frames\":0,\"completion_events\":0}",
                           s->config150d_model ? "true" : "false",
                           s->config150d_writes[0], s->config150d_writes[1]);
}


bool get_secondary150d_submit_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->secondary150d_submit_model;
}


void set_secondary150d_submit_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->engine150c_irq) {
        error_setg(errp, "secondary150d-submit-model is immutable after realization");
        return;
    }
    s->secondary150d_submit_model = value;
}


char *get_secondary150d_submit_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    unsigned fields = 0, valid = 0, bank;
    uint32_t mask;
    g_string_append_printf(out, "{\"enabled\":%s,\"ready\":%s,\"submitted\":%s,\"submits\":%" PRIu64
        ",\"starts\":0,\"pixel_bytes\":0,\"completion_events\":0,\"submitted_fields\":{",
        s->secondary150d_submit_model ? "true" : "false", secondary150d_ready(s) ? "true" : "false",
        (s->engine150c_configured & 0x40000) ? "true" : "false", s->secondary150d_submits);
    for (unsigned off = 0; off < sizeof(s->secondary150d_submitted); off += 4) {
        if (config150d_word(s, 0x150d2000 + off, 4, &mask, &bank)) {
            g_string_append_printf(out, "%s\"0x%x\":%u", fields++ ? "," : "", off,
                                   s->secondary150d_submitted[off / 4]);
        }
    }
    g_string_append(out, "},\"valid_offsets\":[");
    for (unsigned off = 0; off < sizeof(s->secondary150d_submitted); off += 4) {
        if (s->secondary150d_valid[off / 4]) {
            g_string_append_printf(out, "%s\"0x%x\"", valid++ ? "," : "", off);
        }
    }
    g_string_append_printf(out, "],\"field_count\":%u,\"valid_count\":%u,"
        "\"scope\":\"request40000 snapshot after mandatory original writes; optional shadow/reset zeros are model inputs, no latch/start/status/DMA/IRQ\"}", fields, valid);
    return g_string_free(out, false);
}


bool get_engine150d_control_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->engine150d_control_model;
}


void set_engine150d_control_model(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->engine150d_control_model = value;
}


char *get_config150d_latched(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"enabled\":%s,\"commits\":%" PRIu64 ",\"words\":[",
                           s->engine150d_control_model ? "true" : "false", s->config150d_commits);
    for (unsigned i = 0; i < ARRAY_SIZE(s->config150d_latched); i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", s->config150d_latched[i]);
    }
    g_string_append(out, "]}");
    return g_string_free(out, false);
}


/* 40c2212c/148/158/168/178 read first-bank +1200..1210. Values are
 * explicit external input, not results manufactured by status IRQs. The
 * first word contains the two twelve-bit fields consumed by 40c2212c;
 * other four words are passed through by their original getters. */
void set_engine150d_readback_input(Object *obj, const char *value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    uint32_t words[5];
    g_auto(GStrv) parts = value ? g_strsplit(value, ":", -1) : NULL;
    if (!parts || g_strv_length(parts) != 5) {
        error_setg(errp, "engine150d-readback-input requires five decimal words");
        return;
    }
    for (unsigned i = 0; i < 5; i++) {
        uint64_t word;
        if (!*parts[i] || strspn(parts[i], "0123456789") != strlen(parts[i]) ||
            qemu_strtou64(parts[i], NULL, 10, &word) || word > UINT32_MAX ||
            (!i && (word & ~UINT64_C(0x0fff0fff)))) {
            error_setg(errp, "invalid engine150d readback word %u", i);
            return;
        }
        words[i] = word;
    }
    memcpy(s->engine150d_readback, words, sizeof(words));
    s->engine150d_readback_valid = true;
}


char *get_engine150d_readback_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"input_valid\":%s,\"pixel_bytes\":0,\"words\":[",
                           s->engine150d_readback_valid ? "true" : "false");
    for (unsigned i = 0; i < 5; i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", s->engine150d_readback[i]);
    }
    g_string_append(out, "],\"reads\":[");
    for (unsigned i = 0; i < 5; i++) {
        g_string_append_printf(out, "%s%" PRIu64, i ? "," : "", s->engine150d_readback_reads[i]);
    }
    g_string_append(out, "]}");
    return g_string_free(out, false);
}


bool control1380_write(NikonZ9State *s, hwaddr addr,
                              uint64_t value, unsigned size)
{
    if (!s->control1380_model || !s->control1380_input_valid || size != 4) {
        return false;
    }
    if (addr == 0x13807d00 && value == 2 && s->control1380_phase == 0) {
        s->control1380_phase = 1;
        s->control1380_requests++;
        fprintf(stderr, "Z9_CONTROL1380 request busy=%x; explicit status input\n", s->control1380_busy);
        return true;
    }
    if (addr == 0x13807d08 && s->control1380_phase == 1 &&
        !s->control1380_busy && (value == 1 || value == 0x71868)) {
        s->control1380_parameter = value;
        s->control1380_phase = 2;
        return true;
    }
    if (addr == 0x13807d04 && value == 1 && s->control1380_phase == 2 &&
        !s->control1380_busy) {
        s->control1380_latched = s->control1380_parameter;
        s->control1380_phase = 3;
        s->control1380_applies++;
        fprintf(stderr, "Z9_CONTROL1380 apply parameter=%x; no data or clock effect\n", s->control1380_latched);
        return true;
    }
    if (addr == 0x13807d00 && value == 0 && s->control1380_phase == 3) {
        s->control1380_phase = 0;
        s->control1380_releases++;
        return true;
    }
    return false;
}


bool get_control1380_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->control1380_model;
}


void set_control1380_model(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->control1380_model = value;
}


void set_control1380_busy_input(Object *obj, const char *value, Error **errp)
{
    unsigned mask = 0, digits = 0;
    const char *p = value;
    while (*p >= '0' && *p <= '9' && digits < 2) {
        mask = mask * 10 + (*p++ - '0');
        digits++;
    }
    if (!digits || *p || mask > 15) {
        error_setg(errp, "control1380-busy-input requires a decimal four-bit mask (0..15)");
        return;
    }
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    s->control1380_busy = mask;
    s->control1380_input_valid = true;
}


char *get_control1380_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"input_valid\":%s,\"busy_input\":%u,"
        "\"phase\":%u,\"parameter\":%u,\"latched\":%u,\"requests\":%" PRIu64
        ",\"applies\":%" PRIu64 ",\"releases\":%" PRIu64 ",\"reads\":[%" PRIu64
        ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 "]}",
        s->control1380_model ? "true" : "false", s->control1380_input_valid ? "true" : "false",
        s->control1380_busy, s->control1380_phase, s->control1380_parameter,
        s->control1380_latched, s->control1380_requests, s->control1380_applies,
        s->control1380_releases, s->control1380_reads[0], s->control1380_reads[1],
        s->control1380_reads[2], s->control1380_reads[3]);
}


void unknown_access(NikonZ9State *s, hwaddr addr, uint64_t value,
                           unsigned size, bool write)
{
    if (s->compat) {
        s->compat_miss = true;
        s->compat_misses++;
        return;
    }
    if (!s->stopped_unknown) {
        CPUState *cs = current_cpu;
        fprintf(stderr, "Z9_UNKNOWN cpu=%d pc=0x%" PRIx64
                " %s addr=0x%" HWADDR_PRIx " size=%u value=0x%" PRIx64 "\n",
                cs ? cs->cpu_index : -1,
                cs ? ARM_CPU(cs)->env.pc : 0,
                write ? "write" : "read", addr, size, value);
        if (cs) {
            CPUARMState *env = &ARM_CPU(cs)->env;
            fprintf(stderr, "Z9_ACCESS_CONTEXT lr=%" PRIx64 " sp=%" PRIx64
                    " x0=%" PRIx64 " x1=%" PRIx64 " x2=%" PRIx64
                    " x19=%" PRIx64 " x20=%" PRIx64 "\n",
                    env->xregs[30], env->xregs[31], env->xregs[0],
                    env->xregs[1], env->xregs[2], env->xregs[19], env->xregs[20]);
        }
        s->stopped_unknown = true;
        qemu_system_vmstop_request(RUN_STATE_DEBUG);
    }
}


char *get_nor_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"wel\":%s,\"busy\":%s,\"flags\":%u,"
        "\"command_busy\":%s,\"program_active\":%s,\"offset\":%u,\"length\":%u,"
        "\"received\":%u,\"commands\":%" PRIu64 ",\"erases\":%" PRIu64
        ",\"programs\":%" PRIu64 ",\"bytes\":%" PRIu64 ",\"errors\":%" PRIu64 "}",
        s->nor_model ? "true" : "false", s->nor_wel ? "true" : "false",
        s->nor_busy ? "true" : "false", s->nor_flags,
        s->nor_command_timer && timer_pending(s->nor_command_timer) ? "true" : "false",
        s->nor_program_active ? "true" : "false", s->nor_offset, s->nor_length,
        s->nor_received, s->nor_commands, s->nor_erases, s->nor_programs,
        s->nor_bytes, s->nor_errors);
}


bool graphics_path_edge(Z9PathEdge *edges, unsigned *count,
                               const double *m, double x0, double y0,
                               double x1, double y1)
{
    Z9PathEdge edge = {
        m[0] * x0 + m[1] * y0 + m[2], m[3] * x0 + m[4] * y0 + m[5],
        m[0] * x1 + m[1] * y1 + m[2], m[3] * x1 + m[4] * y1 + m[5],
    };
    if (*count >= Z9_PATH_MAX_EDGES || !isfinite(edge.x0) || !isfinite(edge.y0) ||
        !isfinite(edge.x1) || !isfinite(edge.y1) ||
        fabs(edge.x0) > 32768 || fabs(edge.y0) > 32768 ||
        fabs(edge.x1) > 32768 || fabs(edge.y1) > 32768) {
        return false;
    }
    edges[(*count)++] = edge;
    return true;
}


bool graphics_fifo_write(NikonZ9State *s, uint32_t value)
{
    Z9Graphics *g = &s->graphics;
    if (g->fault || g->queued == ARRAY_SIZE(g->fifo)) {
        return false;
    }
    g->fifo[(g->head + g->queued) % ARRAY_SIZE(g->fifo)] = value;
    g->queued++;
    g->words++;
    while (g->queued) {
        if (!graphics_consume(s, g->fifo[g->head])) {
            g->fault = true;
            fprintf(stderr, "Z9_GRAPHICS_REJECT word=%08x header=%08x received=%u/%u; no completion\n",
                    g->fifo[g->head], g->header, g->received, g->wanted);
            return false;
        }
        g->head = (g->head + 1) % ARRAY_SIZE(g->fifo);
        g->queued--;
    }
    return true;
}


char *get_zr_secondary_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    Z9Graphics *g = &s->graphics;
    return g_strdup_printf("{\"enabled\":%s,\"jobs\":%" PRIu64
        ",\"pixels\":%" PRIu64 ",\"source\":%" PRIu64 ",\"color\":%" PRIu64
        ",\"alpha\":%" PRIu64 ",\"width\":%u,\"height\":%u,"
        "\"received\":%u,\"geometry\":[%u,%u,%u,%u,%u,%u,%u,%u,%u,%u],"
        "\"physical_precision_verified\":false}",
        s->zr_secondary_resample_model ? "true" : "false", g->zr_secondary_jobs,
        g->zr_secondary_pixels, g->zr_secondary_source, g->zr_secondary_color,
        g->zr_secondary_alpha, g->zr_secondary_width, g->zr_secondary_height,
        g->geometry2_received, g->geometry2[0], g->geometry2[1],
        g->geometry2[2], g->geometry2[3], g->geometry2[4], g->geometry2[5],
        g->geometry2[6], g->geometry2[7], g->geometry2[8], g->geometry2[9]);
}


bool graphics_secondary_write(NikonZ9State *s, uint32_t word)
{
    Z9Graphics *g = &s->graphics;
    if (g->fault2 || g->queued2 == ARRAY_SIZE(g->fifo2)) {
        return false;
    }
    g->fifo2[(g->head2 + g->queued2) % ARRAY_SIZE(g->fifo2)] = word;
    g->queued2++;
    g->words2++;
    while (g->queued2) {
        if (!graphics_secondary_consume(s, g->fifo2[g->head2])) {
            g->fault2 = true;
            fprintf(stderr, "Z9_GRAPHICS_SECONDARY_REJECT word=%08x phase=%u header=%08x\n",
                    g->fifo2[g->head2], g->phase2, g->header2);
            return false;
        }
        g->head2 = (g->head2 + 1) % ARRAY_SIZE(g->fifo2);
        g->queued2--;
    }
    return true;
}


char *get_graphics_state(Object *obj, Error **errp)
{
    Z9Graphics *g = &NIKON_Z9_LAB(obj)->graphics;
    GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"kind\":\"diagnostic state, not guest registers\","
        "\"fifo_capacity\":64,\"queued\":%u,\"fault\":%s,\"header\":%u,"
        "\"received\":%u,\"wanted\":%u,\"trailer\":%s,\"words\":%" PRIu64
        ",\"packets\":%" PRIu64 ",\"table_words\":%" PRIu64 ",\"table_address\":%u,"
        "\"param10\":%u,\"param11\":%u,\"pending\":%u,\"irq_mask\":%u,"
        "\"buffer70\":%u,\"config74\":%u,\"tables\":[",
        g->queued, g->fault ? "true" : "false", g->header,
        g->received, g->wanted, g->trailer ? "true" : "false", g->words,
        g->packets, g->table_words, g->table_address,
        g->param10, g->param11, g->pending, g->irq_mask, g->buffer70, g->config74);
    for (unsigned bank = 0; bank < 2; bank++) {
        g_string_append(out, bank ? ",[" : "[");
        for (unsigned i = 0; i < 192; i++) {
            g_string_append_printf(out, "%s%u", i ? "," : "", g->tables[bank][i]);
        }
        g_string_append(out, "]");
    }
    g_string_append_printf(out, "],\"secondary\":{\"capacity\":128,\"queued\":%u,"
        "\"phase\":%u,\"header\":%u,\"fault\":%s,\"packets\":%" PRIu64
        ",\"fences\":%" PRIu64 ",\"regs\":[", g->queued2, g->phase2,
        g->header2, g->fault2 ? "true" : "false", g->packets2, g->fences2);
    for (unsigned i = 0; i < 8; i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", g->regs2[i]);
    }
    g_string_append_printf(out, "]},\"ring\":{\"head\":%u,\"pending\":%u,"
        "\"fault\":%s,\"descriptor_words\":%u,\"completed\":%" PRIu64
        ",\"reads\":%" PRIu64 ",\"ring_phys\":%" PRIu64 ",\"command_phys\":%" PRIu64
        ",\"descriptor\":[%u,%u]},\"barriers\":%" PRIu64
        ",\"empty_engine_syncs\":%" PRIu64 ",\"configuration\":[",
        g->ring_head, g->ring_pending,
        g->ring_fault ? "true" : "false", g->descriptor_words, g->descriptors,
        g->descriptor_reads, g->last_ring_phys, g->last_command_phys,
        g->last_descriptor[0], g->last_descriptor[1], g->barriers, g->empty_engine_syncs);
    bool first = true;
    const uint32_t *banks[] = { g->vectors, g->config45, g->config46,
                               g->config47, g->config48 };
    const unsigned sizes[] = { 4096, 4096, 0x80, 4096, 4096 };
    const unsigned opcodes[] = { 0x43, 0x45, 0x46, 0x47, 0x48 };
    for (unsigned bank = 0; bank < ARRAY_SIZE(banks); bank++) {
        for (unsigned i = 0; i < sizes[bank]; i++) {
            if (banks[bank][i]) {
                g_string_append_printf(out, "%s[%u,%u,%u]", first ? "" : ",",
                                       opcodes[bank], i, banks[bank][i]);
                first = false;
            }
        }
    }
    g_string_append_printf(out, "],\"image\":{\"enabled\":%s,\"initialized\":%s,"
        "\"pending\":%s,\"selector\":%u,\"jobs\":%" PRIu64 ",\"pixels\":%" PRIu64
        ",\"geometry_syncs\":%" PRIu64 ",\"source\":%" PRIu64 ",\"target\":%" PRIu64
        "},\"path\":{\"enabled\":%s,\"pending\":%s,\"jobs\":%" PRIu64
        ",\"pixels\":%" PRIu64 ",\"descriptors\":%" PRIu64 ",\"edges\":%u,"
        "\"program\":%" PRIu64 ",\"target\":%" PRIu64 ",\"kind\":%u,"
        "\"paint_mask\":%u,\"paint_valid\":%u,\"cap\":%u,\"join\":%u,\"glyph\":%s,\"inline_phase\":%u,"
        "\"samples_per_axis\":%u,\"covered_samples\":%" PRIu64 ",\"partial_pixels\":%" PRIu64 "},\"parameters\":[",
        NIKON_Z9_LAB(obj)->graphics_image_model ? "true" : "false",
        g->image_initialized ? "true" : "false", g->image_pending ? "true" : "false",
        g->image_selector, g->image_jobs, g->image_pixels, g->image_syncs,
        g->image_source, g->image_target,
        NIKON_Z9_LAB(obj)->graphics_path_model ? "true" : "false",
        g->path_pending ? "true" : "false", g->path_jobs, g->path_pixels,
        g->path_descriptors, g->path_edge_count, g->path_program, g->path_target,
        g->path_kind, g->path_paint_mask, g->path_paint_valid, g->stroke_cap, g->stroke_join,
        g->path_glyph ? "true" : "false", g->inline_path_phase,
        g->path_samples_per_axis, g->path_covered_samples, g->path_partial_pixels);
    for (unsigned i = 0; i < ARRAY_SIZE(g->parameters); i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", g->parameters[i]);
    }
    g_string_append_printf(out, "],\"clear\":{\"enabled\":%s,\"phase\":%u,"
        "\"jobs\":%" PRIu64 ",\"pixels\":%" PRIu64 ",\"target\":%" PRIu64 "}}",
        NIKON_Z9_LAB(obj)->graphics_clear_model ? "true" : "false", g->clear_phase,
        g->clear_jobs, g->clear_pixels, g->clear_target);
    return g_string_free(out, false);
}


char *get_zr_dsi_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"packets\":%" PRIu64
        ",\"bytes\":%" PRIu64 ",\"queued_bytes\":%u,\"capacity\":1024,"
        "\"last_header\":%u,\"last_bytes\":%u,\"pending_header\":0,\"queued_commands\":0,"
        "\"underflows\":%" PRIu64 ",\"error_status1\":%u,\"bad_header\":%u,\"bad_bytes\":%u,\"missing_bytes\":%u,"
        "\"phy_status\":%u,\"ulps\":%u,"
        "\"display_on\":%s,\"sleep_out\":%s,\"panel_verified\":false,"
        "\"irq_events\":0,\"pixel_frames\":0}",
        zr_dsi_enabled(s) ? "true" : "false", s->zr_dsi_packets, s->zr_dsi_bytes,
        s->zr_dsi_payload_bytes, s->zr_dsi_last_header, s->zr_dsi_last_bytes,
        s->zr_dsi_underflows, s->zr_dsi_error_status, s->zr_dsi_bad_header,
        s->zr_dsi_bad_bytes, s->zr_dsi_missing_bytes,
        zr_dsi_phy_status(s), s->zr_dsi_ulps,
        s->zr_dsi_display_on ? "true" : "false", s->zr_dsi_sleep_out ? "true" : "false");
}


char *get_engine1548_scanout_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"active\":%s,\"panel_verified\":false,"
        "\"period_ns\":33333333,\"ticks\":%" PRIu64 ",\"frames\":%" PRIu64
        ",\"acks\":%" PRIu64 ",\"width\":%u,\"height\":%u,\"color\":%" PRIu64
        ",\"alpha\":%" PRIu64 ",\"pending\":%u,\"mask\":%u,\"unit\":1,\"layer\":0,"
        "\"last_frame_has_video\":%s,"
        "\"video_frames\":%" PRIu64 ",\"video_y\":%" PRIu64 ",\"video_uv\":%" PRIu64 "}",
        s->engine1548_scanout_model ? "true" : "false",
        engine1548_scanout_active(s) ? "true" : "false",
        s->engine1548_scanout_ticks, s->engine1548_scanout_frames, s->engine1548_scanout_acks,
        s->engine1548_scanout_width, s->engine1548_scanout_height,
        s->engine1548_scanout_color, s->engine1548_scanout_alpha,
        s->engine1548_pending[1][0], s->engine1548_fields[1][0x210 / 4],
        s->engine1548_last_frame_has_video ? "true" : "false",
        s->engine1548_video_frames, s->engine1548_video_y, s->engine1548_video_uv);
}


char *get_engine1548_source_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new("{\"units\":[");
    for (unsigned unit = 0; unit < 2; unit++) {
        g_string_append_printf(out, "%s{\"direct_control\":%u,\"direct\":[", unit ? "," : "", s->engine1548_direct_control[unit]);
        for (unsigned i = 0; i < 10; i++) {
            g_string_append_printf(out, "%s%u", i ? "," : "", s->engine1548_direct_fields[unit][i]);
        }
        g_string_append(out, "],\"addresses\":[");
        for (unsigned i = 0; i < 10; i++) {
            uint64_t addr = s->engine1548_addresses[unit][i][0] |
                (uint64_t)s->engine1548_addresses[unit][i][1] << 32;
            g_string_append_printf(out, "%s%" PRIu64, i ? "," : "", addr);
        }
        g_string_append(out, "],\"layers\":[");
        for (unsigned lane = 0; lane < 2; lane++) {
            bool comma = false;
            g_string_append(out, lane ? ",{": "{");
            for (unsigned i = 0; i < ARRAY_SIZE(s->engine1548_layer_fields[unit][lane]); i++) {
                uint32_t v = s->engine1548_layer_fields[unit][lane][i];
                if (v) { g_string_append_printf(out, "%s\"0x%x\":%u", comma ? "," : "", i * 4, v); comma = true; }
            }
            g_string_append(out, "}");
        }
        g_string_append(out, "]}");
    }
    g_string_append(out, "]}");
    return g_string_free(out, false);
}


char *get_engine1548_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"control\":[[%u,%u],[%u,%u]],"
        "\"subunit_control\":[[%u,%u],[%u,%u]],"
        "\"direct_control\":[%u,%u],"
        "\"starts\":%" PRIu64 ",\"stops\":%" PRIu64 ",\"clears\":%" PRIu64
        ",\"layer_requests\":[[%u,%u],[%u,%u]],\"layer_request_writes\":%" PRIu64
        ",\"input_frames\":%" PRIu64 ",\"processed_frames\":%" PRIu64
        ",\"completion_events\":%" PRIu64 "}",
        s->engine1548_control_model ? "true" : "false",
        s->engine1548_control[0][0], s->engine1548_control[0][1],
        s->engine1548_control[1][0], s->engine1548_control[1][1],
        s->engine1548_subunit_control[0][0], s->engine1548_subunit_control[0][1],
        s->engine1548_subunit_control[1][0], s->engine1548_subunit_control[1][1],
        s->engine1548_direct_control[0], s->engine1548_direct_control[1],
        s->engine1548_starts, s->engine1548_stops, s->engine1548_clears,
        s->engine1548_layer_request[0][0], s->engine1548_layer_request[0][1],
        s->engine1548_layer_request[1][0], s->engine1548_layer_request[1][1],
        s->engine1548_layer_request_writes, s->engine1548_scanout_frames,
        s->engine1548_scanout_frames, s->engine1548_scanout_frames);
}


/* Native 40c0ba54/40c0bbbc/40c0bd2c IPU initialization only.
 * The empty command/reply queues have no event source. Payload ports remain
 * unknown; configuration writes never stand in for command completion. */
bool ipu_init_read(NikonZ9State *s, hwaddr addr, unsigned size,
                          uint64_t *value)
{
    if (!s->bootstrap_fixtures || size != 4 || (addr & 3) ||
        addr < 0x15d80000 || addr >= 0x15d800a0) {
        return false;
    }
    unsigned off = addr - 0x15d80000;
    switch (off) {
    case 0xc: /* empty RX and TX word counts */
    case 0x14: /* no pending interrupt without a producer */
        *value = 0;
        return true;
    case 0x80:
        /* 40c0bb64 loads wzr: read value is discarded by the original code.
         * Provisioned zero, not an identified hardware status/version value. */
        *value = 0;
        fprintf(stderr, "Z9_FIXTURE discarded IPU init read at 15d80080=0\n");
        return true;
    case 0x10: case 0x1c: case 0x20:
    case 0x84: case 0x88: case 0x8c: case 0x90:
    case 0x94: case 0x98: case 0x9c:
        *value = s->ipu_config[off / 4];
        return true;
    default:
        return false;
    }
}


bool get_task1500_control_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->task1500_control_model;
}


void set_task1500_control_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->engine150c_irq) {
        error_setg(errp, "task1500-control-model is immutable after realization");
        return;
    }
    s->task1500_control_model = value;
}


char *get_task1500_control_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"enabled\":%s,\"ready\":%u,\"arm_seen\":%u,"
        "\"status_clear_seen\":%u,\"active\":%u,\"ack_last\":%u,"
        "\"ack_writes\":%" PRIu64 ",\"status_clears\":%" PRIu64
        ",\"starts\":%" PRIu64 ",\"stops\":%" PRIu64 ",\"pixel_bytes\":0,"
        "\"completion_events\":0,\"status\":[",
        s->task1500_control_model ? "true" : "false", task1500_ready_mask(s),
        s->task1500_arm_seen, s->task1500_status_clear_seen, s->task1500_active,
        s->engine_1500_init, s->task1500_ack_writes, s->task1500_status_clears,
        s->task1500_starts, s->task1500_stops);
    for (unsigned ch = 0; ch < 32; ch++) {
        g_string_append_printf(out, "%s0", ch ? "," : "");
    }
    g_string_append(out, "],\"latched\":[");
    for (unsigned ch = 0; ch < 32; ch++) {
        g_string_append(out, ch ? ",[" : "[");
        for (unsigned i = 0; i < ARRAY_SIZE(s->task1500_latched[ch]); i++) {
            g_string_append_printf(out, "%s%u", i ? "," : "", s->task1500_latched[ch][i]);
        }
        g_string_append(out, "]");
    }
    g_string_append(out, "],\"scope\":\"original channel command transaction; functional readiness/snapshot/stop, empty status input, no task execution/DMA/IRQ completion\"}");
    return g_string_free(out, false);
}

bool get_task1500_global_pulse_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->task1500_global_pulse_model; }

void set_task1500_global_pulse_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp,"task global pulse model immutable after realization");return;
    }
    s->task1500_global_pulse_model=value;
}

char *get_task1500_global_pulse_state(Object *obj, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);GString *out=g_string_new(NULL);
    g_string_append_printf(out,"{\"enabled\":%s,\"channels\":[",s->task1500_global_pulse_model ? "true" : "false");
    for (unsigned i=0;i<3;i++) {
        g_string_append_printf(out,"%s{\"address\":%u,\"value\":%u,\"asserts\":%" PRIu64 ",\"releases\":%" PRIu64 "}",
            i ? "," : "",0x15002100+i*4,s->task1500_global_pulse[i],s->task1500_global_pulse_asserts[i],s->task1500_global_pulse_releases[i]);
    }
    g_string_append(out,"],\"pixel_bytes\":0,\"irq_events\":0,\"physical_effect_verified\":false}");
    return g_string_free(out,false);
}


char *get_zr_lcd_control_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"monitors\":%" PRIu64
        ",\"writes\":%" PRIu64 ",\"last_bytes\":%u,\"identity_verified\":false,"
        "\"read_responses\":0,\"pixel_frames\":0}",
        zr_lcd_control_enabled(s) ? "true" : "false",
        s->zr_lcd_control_monitors, s->zr_lcd_control_writes,
        s->zr_lcd_control_last_bytes);
}


char *get_zr_orientation_input(Object *obj, Error **errp)
{
    const uint8_t *v = zr_orientation_sample(NIKON_Z9_LAB(obj));
    return g_strdup_printf("%02x%02x%02x%02x%02x%02x",
                           v[0], v[1], v[2], v[3], v[4], v[5]);
}


void set_zr_orientation_input(Object *obj, const char *value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    uint8_t sample[6];
    if (!object_dynamic_cast(obj, MACHINE_TYPE_NAME("nikon-zr-lab"))) {
        error_setg(errp, "zr-orientation-input requires ZR");
        return;
    }
    if (strlen(value) != 12) {
        error_setg(errp, "zr-orientation-input requires six hex bytes (LE16 XYZ)");
        return;
    }
    for (unsigned i = 0; i < 6; i++) {
        int hi = g_ascii_xdigit_value(value[i * 2]);
        int lo = g_ascii_xdigit_value(value[i * 2 + 1]);
        if (hi < 0 || lo < 0) {
            error_setg(errp, "zr-orientation-input requires six hex bytes (LE16 XYZ)");
            return;
        }
        sample[i] = (hi << 4) | lo;
    }
    memcpy(s->zr_orientation_input, sample, sizeof(sample));
    s->zr_orientation_input_set = true;
}


char *get_zr_orientation_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    const uint8_t *v = zr_orientation_sample(s);
    return g_strdup_printf("{\"enabled\":%s,\"bank\":%u,\"pointer\":%u,"
        "\"monitors\":%" PRIu64 ",\"writes\":%" PRIu64 ",\"reads\":%" PRIu64
        ",\"samples\":%" PRIu64 ",\"sample_hex\":\"%02x%02x%02x%02x%02x%02x\","
        "\"identity_verified\":false,\"physical_protocol_verified\":false}",
        zr_orientation_enabled(s) ? "true" : "false", s->zr_orientation_bank,
        s->zr_orientation_pointer, s->zr_orientation_monitors,
        s->zr_orientation_writes, s->zr_orientation_reads, s->zr_orientation_samples,
        v[0], v[1], v[2], v[3], v[4], v[5]);
}


/* Original 40c2c764/784 update the fifteen-bit channel bitmap then
 * strobe +40c/+41c (second path reads before OR1). An opt-in request
 * snapshot with idle command readback; physical latch/busy timing is
 * unknown. No channel output, DMA or completion is generated. */
bool get_event1508_group_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->event1508_group_model;
}


void set_event1508_group_model(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->event1508_group_model = value;
}


char *get_event1508_group_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"bitmap\":[%u,%u],\"latched\":[%u,%u],"
        "\"requests\":[%" PRIu64 ",%" PRIu64 "],\"pixel_bytes\":0,\"completion_events\":0}",
        s->event1508_group_model ? "true" : "false",
        s->event_group_1508[0], s->event_group_1508[1],
        s->event_group_latched[0], s->event_group_latched[1],
        s->event_group_requests[0], s->event_group_requests[1]);
}


/* Z9 40c2b7dc / ZR 40e2bfa8 map request bits15/16/17 to writes of
 * one at +38/+3c/+40. Record those exact write-only command requests.
 * No register readback, reset/busy timing, DMA or completion is invented;
 * physical side effects are unknown. This opt-in preserves defaults. */
bool get_event1508_command_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->event1508_command_model;
}


bool get_event1508_aux_config_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->event1508_aux_config_model;
}


void set_event1508_aux_config_model(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->event1508_aux_config_model = value;
}


char *get_event1508_aux_config_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    uint32_t *a = s->event_capture_config_1508[0];
    uint32_t *b = s->event_capture_config_1508[1];
    return g_strdup_printf("{\"enabled\":%s,\"banks\":[[%u,%u,%u,%u],[%u,%u,%u,%u]],"
        "\"pixel_bytes\":0,\"completion_events\":0,\"physical_effects_verified\":false}",
        s->event1508_aux_config_model ? "true" : "false",
        a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3]);
}


void set_event1508_command_model(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->event1508_command_model = value;
}


char *get_event1508_command_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"requests\":[%" PRIu64 ",%" PRIu64
        ",%" PRIu64 "],\"pixel_bytes\":0,\"completion_events\":0,\"reset_semantics_verified\":false}",
        s->event1508_command_model ? "true" : "false",
        s->event_command_requests[0], s->event_command_requests[1], s->event_command_requests[2]);
}


bool get_event1508_global0_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->event1508_global0_model;
}


void set_event1508_global0_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    s->event1508_global0_model = value;
    event_global0_update_irq(s);
}


bool get_event1508_global0_paired_boundary(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->event1508_global0_paired_boundary;
}


void set_event1508_global0_paired_boundary(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->event1508_global0_paired_boundary = value;
}


/* Explicit bit26 status input; original ZR subscriber notifies 400000.
 * No periodic generation or pixel completion is attached to this bit. */
bool get_event1508_global0_bit26_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->event1508_global0_bit26_model;
}


void set_event1508_global0_bit26_model(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->event1508_global0_bit26_model = value;
}


/* Separate opt-in source for original ZR global bit10 -> flag80. Existing
 * global0 input strings stay unchanged. No stream completion is generated. */
bool get_event1508_global0_bit10_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->event1508_global0_bit10_model;
}


void set_event1508_global0_bit10_model(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->event1508_global0_bit10_model = value;
}


void set_event_global0_bit10_input(Object *obj, const char *value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (!s->bootstrap_fixtures || !s->event1508_global0_model ||
        !s->event1508_global0_bit10_model || !s->event_global0_irq ||
        !value || (strcmp(value, "0") && strcmp(value, "1024"))) {
        error_setg(errp, "event1508-global0-bit10-input requires a realized bit10 model and canonical decimal 0 or 1024");
        return;
    }
    s->event_global0_pending |= strcmp(value, "0") ? 0x400 : 0;
    s->event_global0_inputs++;
    event_global0_update_irq(s);
}


void set_event_global0_input(Object *obj, const char *value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    static const char *const old_values[] = {"0", "16", "128", "144"};
    static const char *const bit26_values[] = {
        "67108864", "67108880", "67108992", "67109008"
    };
    static const uint32_t low_masks[] = {0, 0x10, 0x80, 0x90};
    uint32_t input = 0;
    bool valid = false;
    if (value) {
        for (unsigned i = 0; i < ARRAY_SIZE(old_values); i++) {
            if (!strcmp(value, old_values[i])) {
                input = low_masks[i];
                valid = true;
            }
            if (s->event1508_global0_bit26_model && !strcmp(value, bit26_values[i])) {
                input = low_masks[i] | 0x04000000;
                valid = true;
            }
        }
    }
    if (!s->event1508_global0_model || !s->bootstrap_fixtures || !s->event_global0_irq || !valid) {
        error_setg(errp, "event1508-global0-input requires a realized model and canonical decimal supported status; bit26 requires its opt-in model");
        return;
    }
    s->event_global0_pending |= input;
    s->event_global0_inputs++;
    event_global0_update_irq(s);
}


char *get_event_global0_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    uint32_t mask = s->event_extended_1508[0x50 / 4];
    return g_strdup_printf("{\"enabled\":%s,\"pending\":%u,\"mask\":%u,\"irq\":%s,"
        "\"inputs\":%" PRIu64 ",\"acks\":%" PRIu64 ",\"periodic_mask\":%u,"
        "\"stop_model\":%s,\"stop_notifications\":%" PRIu64 ",\"bit26_model\":%s,\"bit10_model\":%s,\"pixel_bytes\":0}",
        s->event1508_global0_model ? "true" : "false", s->event_global0_pending, mask,
        s->event1508_global0_model && (s->event_global0_pending & mask) ? "true" : "false",
        s->event_global0_inputs, s->event_global0_acks,
        s->event1508_global0_paired_boundary ? 0x90 : 0x80,
        s->event1508_stop_model ? "true" : "false", s->event_stop_notifications,
        s->event1508_global0_bit26_model ? "true" : "false",
        s->event1508_global0_bit10_model ? "true" : "false");
}


bool get_event1508_global1_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->event1508_global1_model;
}


void set_event1508_global1_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    s->event1508_global1_model = value;
    event_global1_update_irq(s);
}


void set_event_global1_input(Object *obj, const char *value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (!s->event1508_global1_model || !s->bootstrap_fixtures || !s->event_global1_irq ||
        !value || (strcmp(value, "0") && strcmp(value, "128"))) {
        error_setg(errp, "event1508-global1-input requires a realized global1 model and decimal mask 0 or 128");
        return;
    }
    s->event_global1_pending |= !strcmp(value, "128") ? 0x80 : 0;
    s->event_global1_inputs++;
    event_global1_update_irq(s);
}


char *get_event_global1_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    uint32_t mask = s->event_extended_1508[0x68 / 4];
    return g_strdup_printf("{\"enabled\":%s,\"pending\":%u,\"mask\":%u,\"irq\":%s,"
        "\"inputs\":%" PRIu64 ",\"acks\":%" PRIu64 ",\"pixel_bytes\":0}",
        s->event1508_global1_model ? "true" : "false", s->event_global1_pending, mask,
        s->event1508_global1_model && (s->event_global1_pending & mask) ? "true" : "false",
        s->event_global1_inputs, s->event_global1_acks);
}


bool get_event1508_channel_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->event1508_channel_model;
}


void set_event1508_channel_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    s->event1508_channel_model = value;
    event_channel_update_irq(s);
    event_timing_update(s);
}


void set_event_channel_input(Object *obj, const char *value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (!s->event1508_channel_model || !s->bootstrap_fixtures || !s->event_channel_irq ||
        !value || strlen(value) != 1 || value[0] < '0' || value[0] > '1') {
        error_setg(errp, "event1508-channel-input requires a realized channel model and decimal mask 0..1");
        return;
    }
    s->event_pending_1508 |= value[0] - '0';
    s->event_channel_inputs++;
    event_channel_update_irq(s);
}


/* Original channel0 counter callback does not re-submit output START.
 * Its explicit group request owns this timing output until group STOP.
 * While the input clock runs, its existing boundary serves the channel;
 * during input pause, this opt-in output continues status only. Independent
 * routing/period are functional assumptions, never measured sensor timing. */
bool get_event_output0_boundary_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->event_output0_boundary_model;
}


void set_event_output0_boundary_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->event_front_boundary_timer) {
        error_setg(errp, "output0 boundary selection is immutable after realization");
        return;
    }
    s->event_output0_boundary_model = value;
}


bool get_event_front_global_end_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->event_front_global_end_model;
}


void set_event_front_global_end_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->event_front_boundary_timer) {
        error_setg(errp, "front global end selection is immutable after realization");
        return;
    }
    s->event_front_global_end_model = value;
}


bool get_event_front_boundary_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->event_front_boundary_model;
}


void set_event_front_boundary_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->event_front_boundary_timer) {
        error_setg(errp, "front boundary selection is immutable after realization");
        return;
    }
    s->event_front_boundary_model = value;
}


char *get_event_front_boundary_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"active\":%s,\"request_pending\":%s,"
        "\"requests\":%" PRIu64 ",\"ticks\":%" PRIu64 ",\"coalesced\":%" PRIu64
        ",\"cancelled\":%" PRIu64 ",\"global_end\":%s,\"output0_model\":%s,"
        "\"output0_running\":%s,\"pixel_bytes\":0,\"physical_timing_verified\":false}",
        s->event_front_boundary_model ? "true" : "false",
        s->event_front_boundary_active ? "true" : "false",
        s->event_front_boundary_pending ? "true" : "false",
        s->event_front_boundary_requests, s->event_front_boundary_ticks,
        s->event_front_boundary_coalesced, s->event_front_boundary_cancelled,
        s->event_front_global_end_model ? "true" : "false",
        s->event_output0_boundary_model ? "true" : "false",
        (s->event_output_group_running & 1) ? "true" : "false");
}


bool get_event_secondary_timing_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->event_secondary_timing_model;
}


void set_event_secondary_timing_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->event_secondary_timing_timer) {
        error_setg(errp, "secondary timing selection is immutable after realization");
        return;
    }
    s->event_secondary_timing_model = value;
}


char *get_event_secondary_timing_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"active\":%s,\"ticks\":%" PRIu64
        ",\"commit_requests\":%" PRIu64 ",\"pixel_bytes\":0,\"physical_timing_verified\":false}",
        s->event_secondary_timing_model ? "true" : "false",
        s->event_secondary_timing_active ? "true" : "false", s->event_secondary_timing_ticks,
        s->event_secondary_commit_requests);
}


bool get_event1508_timing_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->event1508_timing_model;
}


void set_event1508_timing_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    s->event1508_timing_model = value;
    event_timing_update(s);
}


void set_event_timing_period(Object *obj, const char *value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    uint64_t period;
    if (!value || !*value || strspn(value, "0123456789") != strlen(value) ||
        qemu_strtou64(value, NULL, 10, &period) || period < 1000000 || period > 1000000000) {
        error_setg(errp, "event1508-timing-period-ns requires decimal 1000000..1000000000");
        return;
    }
    s->event_timing_period_ns = period;
    if (s->event_timing_active && s->event_timing_timer) {
        timer_mod(s->event_timing_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + period);
    }
    event_timing_update(s);
}


char *get_event_channel_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"pending\":%u,\"mask\":%u,"
        "\"irq\":%s,\"inputs\":%" PRIu64 ",\"acks\":%" PRIu64 ",\"timing_enabled\":%s,"
        "\"timing_active\":%s,\"period_ns\":%" PRIu64 ",\"ticks\":%" PRIu64 ",\"pixel_bytes\":0}",
        s->event1508_channel_model ? "true" : "false", s->event_pending_1508, s->event_mask_1508,
        s->event1508_channel_model && (s->event_pending_1508 & s->event_mask_1508) ? "true" : "false",
        s->event_channel_inputs, s->event_channel_acks,
        s->event1508_timing_model ? "true" : "false", s->event_timing_active ? "true" : "false",
        s->event_timing_period_ns, s->event_timing_ticks);
}


bool get_event1508_aux_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->event1508_aux_model;
}


bool get_event1508_aux_paired_boundary(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->event1508_aux_paired_boundary;
}


void set_event1508_aux_paired_boundary(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->event1508_aux_paired_boundary = value;
}


void set_event1508_aux_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    s->event1508_aux_model = value;
    event_aux0_update_irq(s);
    event_timing_update(s);
}


void set_event_aux0_input(Object *obj, const char *value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (!s->event1508_aux_model || !s->bootstrap_fixtures || !s->event_aux0_irq ||
        !value || strlen(value) != 1 || value[0] < '0' || value[0] > '3') {
        error_setg(errp, "event1508-aux0-input requires a realized aux model and decimal mask 0..3");
        return;
    }
    unsigned mask = value[0] - '0';
    s->event_aux0_pending |= mask;
    s->event_aux0_inputs++;
    event_aux0_update_irq(s);
    fprintf(stderr, "Z9_1508_AUX0 input=%x pending=%x; synthetic external status, no pixels\n",
            mask, s->event_aux0_pending);
}


char *get_event_aux0_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    unsigned mask = s->event_capture_config_1508[0][0x10c / 4];
    return g_strdup_printf("{\"enabled\":%s,\"pending\":%u,\"mask\":%u,"
        "\"irq\":%s,\"inputs\":%" PRIu64 ",\"acks\":%" PRIu64 ",\"pixel_bytes\":0,\"paired_boundary\":%s}",
        s->event1508_aux_model ? "true" : "false", s->event_aux0_pending, mask,
        s->event1508_aux_model && (s->event_aux0_pending & mask) ? "true" : "false",
        s->event_aux0_inputs, s->event_aux0_acks,
        s->event1508_aux_paired_boundary ? "true" : "false");
}


bool get_event1508_aux1_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->event1508_aux1_model;
}


void set_event1508_aux1_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    s->event1508_aux1_model = value;
    event_aux1_update_irq(s);
}


void set_event_aux1_input(Object *obj, const char *value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (!s->event1508_aux1_model || !s->bootstrap_fixtures || !s->event_aux1_irq ||
        !value || strlen(value) != 1 || value[0] < '0' || value[0] > '3') {
        error_setg(errp, "event1508-aux1-input requires a realized aux model and decimal mask 0..3");
        return;
    }
    unsigned mask = value[0] - '0';
    s->event_aux1_pending |= mask;
    s->event_aux1_inputs++;
    event_aux1_update_irq(s);
    fprintf(stderr, "Z9_1508_AUX1 input=%x pending=%x; synthetic external status, no pixels\n",
            mask, s->event_aux1_pending);
}


char *get_event_aux1_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    unsigned mask = s->event_capture_config_1508[1][0x10c / 4];
    return g_strdup_printf("{\"enabled\":%s,\"pending\":%u,\"mask\":%u,"
        "\"irq\":%s,\"inputs\":%" PRIu64 ",\"acks\":%" PRIu64 ",\"pixel_bytes\":0}",
        s->event1508_aux1_model ? "true" : "false", s->event_aux1_pending, mask,
        s->event1508_aux1_model && (s->event_aux1_pending & mask) ? "true" : "false",
        s->event_aux1_inputs, s->event_aux1_acks);
}


void set_event_aux_status_input(Object *obj, const char *value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    uint32_t words[8];
    g_auto(GStrv) parts = value ? g_strsplit(value, ":", -1) : NULL;
    if (!parts || g_strv_length(parts) != ARRAY_SIZE(words)) {
        error_setg(errp, "event1508-aux-status-input requires eight canonical decimal LE32 words");
        return;
    }
    for (unsigned i = 0; i < ARRAY_SIZE(words); i++) {
        uint64_t word;
        if (!*parts[i] || strspn(parts[i], "0123456789") != strlen(parts[i]) ||
            (parts[i][0] == '0' && parts[i][1]) ||
            qemu_strtou64(parts[i], NULL, 10, &word) || word > UINT32_MAX) {
            error_setg(errp, "invalid auxiliary status word %u", i);
            return;
        }
        words[i] = word;
    }
    for (unsigned b = 0; b < 2; b++) {
        for (unsigned w = 0; w < 4; w++) {
            s->event_aux_status[b][w] |= words[b * 4 + w];
        }
    }
    s->event1508_aux_status_valid = true;
    s->event_aux_status_inputs++;
}


char *get_event_aux_status_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"input_valid\":%s,\"inputs\":%" PRIu64
        ",\"pixel_bytes\":0,\"irq_events\":0,\"physical_semantics_verified\":false,\"banks\":[",
        s->event1508_aux_status_valid ? "true" : "false", s->event_aux_status_inputs);
    for (unsigned b = 0; b < 2; b++) {
        g_string_append_printf(out, "%s{\"words\":[", b ? "," : "");
        for (unsigned w = 0; w < 4; w++) {
            g_string_append_printf(out, "%s%u", w ? "," : "", s->event_aux_status[b][w]);
        }
        g_string_append(out, "],\"reads\":[");
        for (unsigned w = 0; w < 4; w++) {
            g_string_append_printf(out, "%s%" PRIu64, w ? "," : "", s->event_aux_status_reads[b][w]);
        }
        g_string_append(out, "],\"acks\":[");
        for (unsigned w = 0; w < 4; w++) {
            g_string_append_printf(out, "%s%" PRIu64, w ? "," : "", s->event_aux_status_acks[b][w]);
        }
        g_string_append(out, "]}");
    }
    g_string_append(out, "]}");
    return g_string_free(out, false);
}


char *get_event1508_front_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"enabled\":%s,\"requests\":%" PRIu64
        ",\"frame_events\":0,\"pixel_bytes\":0,\"pending\":%u,\"latched\":[",
        s->event1508_front_model ? "true" : "false", s->event_front_requests_1508,
        s->event_pending_1508);
    for (unsigned i = 0; i < ARRAY_SIZE(s->event_front_latched_1508); i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", s->event_front_latched_1508[i]);
    }
    g_string_append_printf(out, "],\"secondary_requests\":%" PRIu64 ",\"secondary_latched\":[",
        s->event_secondary_front_requests_1508);
    for (unsigned i = 0; i < ARRAY_SIZE(s->event_secondary_front_latched_1508); i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", s->event_secondary_front_latched_1508[i]);
    }
    g_string_append_printf(out, "],\"secondary_config\":[%u,%u],\"secondary_fields\":[",
        s->event_secondary_front_1508[0], s->event_secondary_front_1508[1]);
    for (unsigned i = 0; i < ARRAY_SIZE(s->event_secondary_front_1508); i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", s->event_secondary_front_1508[i]);
    }
    g_string_append(out, "],\"mode3_writes\":[");
    for (unsigned i = 0; i < ARRAY_SIZE(s->event_mode3_writes_1508); i++) {
        g_string_append_printf(out, "%s%" PRIu64, i ? "," : "", s->event_mode3_writes_1508[i]);
    }
    g_string_append(out, "],\"modes\":[");
    for (unsigned i = 0; i < ARRAY_SIZE(s->event_mode_1508); i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", s->event_mode_1508[i]);
    }
    g_string_append(out, "]}");
    return g_string_free(out, false);
}


bool get_serial5_audio_idle_drain_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->serial5_audio_idle_drain_model; }

void set_serial5_audio_idle_drain_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp,"idle audio drain immutable after realization");return;
    }
    s->serial5_audio_idle_drain_model=value;
}

char *get_serial5_audio_idle_drain_state(Object *obj, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);GString *out=g_string_new(NULL);
    g_string_append_printf(out,"{\"enabled\":%s,\"global_enable\":%u,\"reads\":[",
        s->serial5_audio_idle_drain_model ? "true" : "false",s->serial5_audio_enable);
    for (unsigned i=0;i<5;i++) { g_string_append_printf(out,"%s%" PRIu64,i ? "," : "",s->serial5_audio_idle_drain_reads[i]); }
    g_string_append(out,"],\"pcm_dma_bytes\":0,\"irq_events\":0,\"physical_timing_verified\":false,"
        "\"scope\":\"disabled global channel gate with no PCM producer; not enabled-stream drain\"}");
    return g_string_free(out,false);
}


bool get_serial5_audio_config_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->serial5_audio_config_model;
}


void set_serial5_audio_config_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->serial5_audio_writes) {
        error_setg(errp, "serial5 audio config immutable after native writes"); return;
    }
    s->serial5_audio_config_model = value;
}


char *get_serial5_audio_config_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"enable_mask\":%u,\"writes\":%"PRIu64
        ",\"start_requests\":%"PRIu64",\"stop_requests\":%"PRIu64
        ",\"pcm_frames\":0,\"dma_bytes\":0,\"irq_events\":0,"
        "\"fifo_ready_manufactured\":false,\"physical_timing_verified\":false}",
        s->serial5_audio_config_model ? "true" : "false", s->serial5_audio_enable,
        s->serial5_audio_writes, s->serial5_audio_starts, s->serial5_audio_stops);
}


void set_serial5_audio_sample_input(Object *obj, const char *value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    unsigned channel;
    uint32_t words[4]; char extra;
    if (!s->serial5_audio_config_model ||
            strspn(value, "0123456789abcdefABCDEF:") != strlen(value) ||
            sscanf(value, "%1u:%8"SCNx32":%8"SCNx32":%8"SCNx32":%8"SCNx32"%c",
                &channel, &words[0], &words[1], &words[2], &words[3], &extra) != 5 || channel >= 5) {
        error_setg(errp, "sample input requires enabled config and channel:rxL:rxR:txL:txR hex32"); return;
    }
    memcpy(s->serial5_audio_samples[channel], words, sizeof(words));
    s->serial5_audio_sample_enabled[channel] = true;
    s->serial5_audio_sample_updates++;
}


char *get_serial5_audio_sample_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    g_string_append_printf(out,"{\"updates\":%"PRIu64",\"reads\":%"PRIu64
        ",\"pcm_dma_frames\":0,\"irq_events\":0,\"physical_source_verified\":false,\"channels\":[",
        s->serial5_audio_sample_updates, s->serial5_audio_sample_reads);
    for (unsigned i = 0; i < 5; i++) {
        g_string_append_printf(out,"%s{\"channel\":%u,\"enabled\":%s,\"words\":[%u,%u,%u,%u]}",
            i ? "," : "", i, s->serial5_audio_sample_enabled[i] ? "true" : "false",
            s->serial5_audio_samples[i][0],s->serial5_audio_samples[i][1],
            s->serial5_audio_samples[i][2],s->serial5_audio_samples[i][3]);
    }
    g_string_append(out,"]}");return g_string_free(out,false);
}


void set_serial5_pcm_input(Object *obj, const char *value, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    unsigned channel,phase;uint32_t local,words,left,right;char extra;
    if (strspn(value,"0123456789abcdefABCDEF:")!=strlen(value) ||
        sscanf(value,"%1u:%1u:%8"SCNx32":%8"SCNx32":%8"SCNx32":%8"SCNx32"%c",
            &channel,&phase,&local,&words,&left,&right,&extra)!=6 || channel>=5 || phase>1) {
        error_setg(errp,"PCM input requires channel:phase:local:word-count:left:right hex32");return;
    }
    uint64_t target;int ch=serial5_pcm_request(s,channel,&target);
    if (ch<0 || phase!=s->serial5_pcm_phase[channel] ||
        local!=s->peripheral24[ch][6] || words!=(s->peripheral24[ch][0]&0xffff)+1) {
        error_setg(errp,"PCM input does not match one enabled mapped pending RX descriptor");return;
    }
    uint8_t *data=g_malloc(words*4);
    for (unsigned i=0;i<words;i+=2) {
        stl_le_p(data+i*4,left);stl_le_p(data+i*4+4,right);
    }
    MemTxResult result=address_space_write(&address_space_memory,target,
        MEMTXATTRS_UNSPECIFIED,data,words*4);
    g_free(data);
    if (result!=MEMTX_OK) { error_setg(errp,"PCM RAM write failed; no completion issued");return; }
    s->serial5_pcm_blocks[channel]++;s->serial5_pcm_words[channel]+=words;
    s->serial5_pcm_irqs[channel]+=!!(s->peripheral24[ch][1]&0x80000);
    s->serial5_pcm_phase[channel]^=1;
    /* Actual bytes precede device success. The original ISR owns its callback,
     * status acknowledgement and next buffer submission. */
    pdma_progress(s,ch,0);
}


char *get_serial5_pcm_state(Object *obj, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);GString *out=g_string_new("{\"channels\":[");
    for (unsigned i=0;i<5;i++) {
        uint64_t physical=0;int ch=serial5_pcm_request(s,i,&physical);
        g_string_append_printf(out,"%s{\"channel\":%u,\"phase\":%u,\"ready\":%s,"
            "\"dma_channel\":%d,\"local\":%u,\"words\":%u,\"physical\":%"PRIu64
            ",\"blocks\":%"PRIu64",\"received_words\":%"PRIu64",\"irq_assertions\":%"PRIu64"}",
            i?",":"",i,s->serial5_pcm_phase[i],ch>=0?"true":"false",ch,
            ch>=0?s->peripheral24[ch][6]:0,ch>=0?(s->peripheral24[ch][0]&0xffff)+1:0,
            ch>=0?physical:0,s->serial5_pcm_blocks[i],s->serial5_pcm_words[i],s->serial5_pcm_irqs[i]);
    }
    g_string_append(out,"],\"physical_clock_verified\":false,\"physical_packing_verified\":false,"
        "\"scope\":\"explicit complete stereo LE32 blocks, actual original RX DMA and IRQ; no codec/DSP execution\"}");
    return g_string_free(out,false);
}


bool serial_enable(NikonZ9State *s, unsigned ch)
{
    Z9SerialTransfer next = { 0 };
    uint32_t fifo = 0x0e700000 + ch * 0x100;
    int tx = -1, rx = -1;
    /* Original DMA entry 40c145f4 sets +c bit10; PIO entries 40c147c8
     * and 40c1482c clear it. +10 bit3 is NOT the PIO/DMA selector. */
    if (!(s->serial_config[ch][1] & 0x400)) {
        Z9SerialPIO *p = &s->serial_pio[ch];
        unsigned bits = ((s->serial_config[ch][2] >> 8) & 31) + 1;
        if ((bits != 8 && bits != 9 && bits != 16) ||
            p->active || s->serial_transfer[ch].linked) {
            return false;
        }
        memset(p, 0, sizeof(*p));
        p->active = true;
        p->word_bits = bits;
        serial_pio_update(s, ch);
        fprintf(stderr, "Z9_SERIAL PIO enabled ch=%u bits=%u mask=%x thresholds=%x; external clock required\n",
                ch, bits, s->serial_config[ch][9], s->serial_config[ch][8]);
        return true;
    }
    /* First supported mode: original single-transfer, fixed FIFO, 16-bit
     * RAM units. Do not silently run linked/repeated/wider descriptors. */
    if (((s->serial_config[ch][2] >> 8) & 31) != 15 ||
        !(s->serial_config[ch][1] & 0x20) || s->serial_config[ch][9] ||
        s->serial_transfer[ch].linked) {
        return false;
    }
    for (unsigned i = 0; i < 24; i++) {
        uint32_t *r = s->peripheral24[i];
        if (!(r[0] & 0x80000000)) {
            continue;
        }
        if (r[6] == fifo) {
            if (tx >= 0) { return false; }
            tx = i;
        }
        if (r[4] == fifo + 4) {
            if (rx >= 0) { return false; }
            rx = i;
        }
    }
    if (tx < 0 || rx < 0 || tx == rx) {
        return false;
    }
    uint32_t *a = s->peripheral24[tx], *b = s->peripheral24[rx];
    /* MS=2, TW=1 -> 16 bits (not bytes); FD/FS select fixed FIFO address.
     * IS identifies the request, BT/BC=0 is one unit per request. */
    if ((a[0] & 0x40ff0000) || (b[0] & 0x40ff0000) ||
        (a[1] & ~0x001f0000u) != 0x25000000 ||
        (b[1] & ~0x001f0000u) != 0x26000000 ||
        (a[2] & ~0x404u) || (b[2] & ~0x404u) || a[3] || b[3] ||
        (a[0] & 0xffff) != (b[0] & 0xffff) ||
        !(s->peripheral_global[tx / 8] & 0x80000000) ||
        !(s->peripheral_global[rx / 8] & 0x80000000)) {
        return false;
    }
    next.units = (a[0] & 0xffff) + 1;
    if (!pdma_ram_address(s, 0, a[4], next.units * 2, &next.src) ||
        !pdma_ram_address(s, 1, b[6], next.units * 2, &next.dst) ||
        (next.src & 1) || (next.dst & 1) ||
        (next.src < next.dst + next.units * 2 &&
         next.dst < next.src + next.units * 2)) {
        return false;
    }
    next.txch = tx;
    next.rxch = rx;
    next.linked = true;
    s->serial_transfer[ch] = next;
    if (!serial_refill(s, ch)) {
        return false;
    }
    fprintf(stderr, "Z9_SERIAL pending ch=%u units=%u bits=16 bytes=%u "
            "tx=%" PRIx64 " rx=%" PRIx64 " txdma=%d rxdma=%d; external clock required\n",
            ch, next.units, next.units * 2, next.src, next.dst, tx, rx);
    return true;
}


char *get_serial_last_tx(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup(s->serial_last_tx ? s->serial_last_tx : "");
}


char *get_serial_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new("[");
    for (unsigned ch = 0; ch < 11; ch++) {
        Z9SerialPIO *p = &s->serial_pio[ch];
        Z9SerialTransfer *d = &s->serial_transfer[ch];
        g_string_append_printf(out, "%s{\"channel\":%u,\"pio_active\":%s,"
            "\"tx_queued\":%u,\"rx_queued\":%u,\"pending\":%u,\"mask\":%u,"
            "\"written\":%" PRIu64 ",\"clocked\":%" PRIu64 ",\"read\":%" PRIu64
            ",\"dma_linked\":%s,\"dma_received\":%u,\"dma_units\":%u,\"pio_word_bits\":%u}",
            ch ? "," : "", ch, p->active ? "true" : "false",
            p->tx_queued, p->rx_queued, p->pending, s->serial_config[ch][9],
            p->written, p->clocked, p->read, d->linked ? "true" : "false",
            d->received, d->units, p->word_bits);
    }
    g_string_append_c(out, ']');
    return g_string_free(out, false);
}


void set_serial_clock(Object *obj, const char *value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    const char *sep = strchr(value, ':');
    unsigned ch = 0;
    if (!s->serial_fixture || !sep || sep == value || sep - value > 2) {
        error_setg(errp, "serial-clock requires serial-fixture and channel:hex16le");
        return;
    }
    for (const char *p = value; p < sep; p++) {
        if (*p < '0' || *p > '9') {
            error_setg(errp, "invalid serial channel");
            return;
        }
        ch = ch * 10 + (*p - '0');
    }
    size_t hexlen = strlen(sep + 1);
    if (ch >= 11 || !hexlen || hexlen > 262144 || hexlen % 4) {
        error_setg(errp, "supply 1..65536 word containers in 16-bit little-endian hex");
        return;
    }
    Z9SerialTransfer *t = &s->serial_transfer[ch];
    Z9SerialPIO *p = &s->serial_pio[ch];
    unsigned units = hexlen / 4;
    if (!(s->serial_config[ch][7] & 1) ||
        (p->active ? units > p->tx_queued || units > 64 - p->rx_queued :
         !t->linked || units > t->units - t->received || !t->queued)) {
        error_setg(errp, "serial transfer absent, disabled or input exceeds remaining units");
        return;
    }
    g_autofree uint8_t *input = g_malloc(hexlen / 2);
    for (size_t i = 0; i < hexlen; i += 2) {
        int a = g_ascii_xdigit_value(sep[1 + i]);
        int b = g_ascii_xdigit_value(sep[2 + i]);
        if (a < 0 || b < 0) {
            error_setg(errp, "invalid serial hex; no transfer performed");
            return;
        }
        input[i / 2] = (a << 4) | b;
    }
    if (p->active) {
        uint16_t mask = (1u << p->word_bits) - 1;
        for (unsigned i = 0; i < units; i++) {
            uint16_t word = input[2 * i] | ((uint16_t)input[2 * i + 1] << 8);
            if (word & ~mask) {
                error_setg(errp, "PIO input exceeds configured %u-bit word; no transfer performed", p->word_bits);
                return;
            }
        }
    }
    GString *tx = g_string_sized_new(hexlen);
    if (p->active) {
        for (unsigned i = 0; i < units; i++) {
            uint16_t output = p->tx[p->tx_head];
            p->tx_head = (p->tx_head + 1) % ARRAY_SIZE(p->tx);
            p->tx_queued--;
            p->rx[(p->rx_head + p->rx_queued) % ARRAY_SIZE(p->rx)] =
                input[2 * i] | ((uint16_t)input[2 * i + 1] << 8);
            p->rx_queued++;
            p->clocked++;
            g_string_append_printf(tx, "%02x%02x", output & 255, output >> 8);
            serial_pio_update(s, ch);
        }
        g_free(s->serial_last_tx);
        s->serial_last_tx = g_string_free(tx, false);
        fprintf(stderr, "Z9_SERIAL PIO clock ch=%u words=%u rx_queued=%u pending=%x\n",
                ch, units, p->rx_queued, p->pending);
        return;
    }
    for (unsigned i = 0; i < units; i++) {
        uint16_t output = t->tx_fifo[t->head];
        if (address_space_write(&address_space_memory, t->dst + 2 * t->received,
                               MEMTXATTRS_UNSPECIFIED, input + 2 * i, 2) != MEMTX_OK) {
            g_string_free(tx, true);
            error_setg(errp, "serial RX DMA memory transaction failed");
            return;
        }
        g_string_append_printf(tx, "%02x%02x", output & 255, output >> 8);
        t->head = (t->head + 1) % ARRAY_SIZE(t->tx_fifo);
        t->queued--;
        t->received++;
        pdma_progress(s, t->rxch, t->units - t->received);
        if (!serial_refill(s, ch)) {
            g_string_free(tx, true);
            error_setg(errp, "serial TX DMA memory transaction failed");
            return;
        }
    }
    g_free(s->serial_last_tx);
    s->serial_last_tx = g_string_free(tx, false);
    fprintf(stderr, "Z9_SERIAL clock ch=%u words=%u total=%u/%u; host fixture input\n",
            ch, units, t->received, t->units);
}


void set_audio_register_retention(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    if (s->serial_write_peer_words || s->serial_pio[2].active) {
        error_setg(errp,"audio register input immutable after traffic");return;
    }
    if (value && !s->serial_write_peer_enabled) {
        error_setg(errp,"audio register retention needs explicit bounded serial peer");return;
    }
    if (value && !s->audio_register_map) { s->audio_register_map=g_hash_table_new(g_direct_hash,g_direct_equal); }
    s->audio_register_retention=value;
}


bool get_audio_register_retention(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->audio_register_retention;
}


char *get_audio_register_state(Object *obj, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"neutral_reset_input\":true,\"physical_reset_verified\":false,"
        "\"register_writes\":%"PRIu64",\"register_reads\":%"PRIu64",\"neutral_reset_reads\":%"PRIu64
        ",\"program_writes\":%"PRIu64",\"phase\":%u,\"address\":%u,\"dsp_executed\":false,"
        "\"pcm_produced\":false,\"codec_identity_verified\":false,\"register415\":%u}",
        s->audio_register_retention ? "true" : "false",s->audio_register_writes,
        s->audio_register_reads,s->audio_register_reset_reads,s->audio_program_writes,
        s->audio_register_phase,s->audio_register_address,
        s->audio_register_map ? GPOINTER_TO_UINT(g_hash_table_lookup(s->audio_register_map,GUINT_TO_POINTER(0x415))) : 0);
}


void set_serial8_write_peer(Object *obj, const char *value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    uint64_t descriptor, limit;
    char extra;
    if (s->serial_pio[8].active || s->serial_transfer[8].linked) {
        error_setg(errp, "serial write peer input cannot change while channel8 is active");
        return;
    }
    if (!strcmp(value, "off")) {
        s->serial8_write_peer_enabled = false;
        if (s->serial8_write_peer_timer) { timer_del(s->serial8_write_peer_timer); }
        return;
    }
    if (!s->serial_fixture || sscanf(value, "8:%"SCNx64":%"SCNu64"%c",
            &descriptor, &limit, &extra) != 2 ||
            descriptor < UINT64_C(0xa00000000) || (descriptor & 7) ||
            descriptor > UINT64_C(0xa40000000) - 0x68 || !limit || limit > 1048576) {
        error_setg(errp, "serial write peer needs fixture and8:aligned-RAM-descriptor:1..1048576-words");
        return;
    }
    if (s->serial8_write_peer_words) {
        error_setg(errp, "serial write peer budget and source are immutable after first clock");
        return;
    }
    s->serial8_write_peer_descriptor = descriptor;
    s->serial8_write_peer_limit = limit;
    s->serial8_write_peer_fault = NULL;
    if (!s->serial8_write_peer_timer) {
        s->serial8_write_peer_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, serial8_write_peer_tick, s);
        s->serial8_write_peer_source_hash = g_checksum_new(G_CHECKSUM_SHA256);
        s->serial8_write_peer_wire_hash = g_checksum_new(G_CHECKSUM_SHA256);
    }
    s->serial8_write_peer_enabled = true;
}


char *get_serial8_write_peer_state(Object *obj, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    char source[65]="", wire[65]="";
    if (s->serial8_write_peer_source_hash) {
        GChecksum *copy=g_checksum_copy(s->serial8_write_peer_source_hash);
        g_strlcpy(source,g_checksum_get_string(copy),sizeof(source));g_checksum_free(copy);
        copy=g_checksum_copy(s->serial8_write_peer_wire_hash);
        g_strlcpy(wire,g_checksum_get_string(copy),sizeof(wire));g_checksum_free(copy);
    }
    return g_strdup_printf("{\"enabled\":%s,\"channel\":8,\"wire_bits\":8,"
        "\"descriptor\":%"PRIu64",\"word_budget\":%"PRIu64",\"words\":%"PRIu64
        ",\"batches\":%"PRIu64",\"fault\":\"%s\",\"source_sha256\":\"%s\","
        "\"wire_sha256\":\"%s\",\"discarded_rx\":true,\"physical_protocol_verified\":false}",
        s->serial8_write_peer_enabled?"true":"false",s->serial8_write_peer_descriptor,
        s->serial8_write_peer_limit,s->serial8_write_peer_words,s->serial8_write_peer_batches,
        s->serial8_write_peer_fault?s->serial8_write_peer_fault:"",source,wire);
}


void set_serial_write_peer(Object *obj, const char *value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    uint64_t descriptor, limit;
    char extra;
    if (s->serial_pio[2].active || s->serial_transfer[2].linked) {
        error_setg(errp, "serial write peer input cannot change while channel2 is active");
        return;
    }
    if (!strcmp(value, "off")) {
        s->serial_write_peer_enabled = false;
        if (s->serial_write_peer_timer) { timer_del(s->serial_write_peer_timer); }
        return;
    }
    if (!s->serial_fixture || sscanf(value, "2:%"SCNx64":%"SCNu64"%c",
            &descriptor, &limit, &extra) != 2 ||
            descriptor < UINT64_C(0xa00000000) || (descriptor & 7) ||
            descriptor > UINT64_C(0xa40000000) - 0x68 || !limit || limit > 1048576) {
        error_setg(errp, "serial write peer needs fixture and2:aligned-RAM-descriptor:1..1048576-words");
        return;
    }
    if (s->serial_write_peer_words) {
        error_setg(errp, "serial write peer budget and source are immutable after first clock");
        return;
    }
    s->serial_write_peer_descriptor = descriptor;
    s->serial_write_peer_limit = limit;
    s->serial_write_peer_fault = NULL;
    if (!s->serial_write_peer_timer) {
        s->serial_write_peer_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, serial_write_peer_tick, s);
        s->serial_write_peer_source_hash = g_checksum_new(G_CHECKSUM_SHA256);
        s->serial_write_peer_wire_hash = g_checksum_new(G_CHECKSUM_SHA256);
    }
    s->serial_write_peer_enabled = true;
}


char *get_serial_write_peer_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    char source[65] = "", wire[65] = "";
    if (s->serial_write_peer_source_hash) {
        GChecksum *copy = g_checksum_copy(s->serial_write_peer_source_hash);
        g_strlcpy(source, g_checksum_get_string(copy), sizeof(source)); g_checksum_free(copy);
        copy = g_checksum_copy(s->serial_write_peer_wire_hash);
        g_strlcpy(wire, g_checksum_get_string(copy), sizeof(wire)); g_checksum_free(copy);
    }
    return g_strdup_printf("{\"enabled\":%s,\"channel\":2,\"wire_bits\":16,"
        "\"descriptor\":%"PRIu64",\"word_budget\":%"PRIu64",\"words\":%"PRIu64
        ",\"batches\":%"PRIu64",\"fault\":\"%s\",\"source_sha256\":\"%s\","
        "\"wire_sha256\":\"%s\",\"rx_pointer_required_zero\":%s,\"guest_ram_written\":false,"
        "\"pcm_verified\":false,\"codec_verified\":false,\"physical_timing_verified\":false,\"delay_ns\":1000}",
        s->serial_write_peer_enabled ? "true" : "false", s->serial_write_peer_descriptor,
        s->serial_write_peer_limit, s->serial_write_peer_words, s->serial_write_peer_batches,
        s->serial_write_peer_fault ? s->serial_write_peer_fault : "", source, wire,
        s->audio_register_retention ? "false" : "true");
}


bool nand_transfer(NikonZ9State *s, uint32_t command, uint64_t *physical,
                          size_t *amount)
{
    uint32_t *r = s->nand_regs;
    uint32_t first = r[1], count = (command & 255) + 1;
    uint32_t sectors = r[0x400 / 4] & 255;
    uint32_t offset = r[0x400 / 4] >> 16;
    uint32_t sector_size = r[0x404 / 4] & 65535;
    uint32_t last_size = r[0x404 / 4] >> 16;
    bool reading = (command & 0xff00) == 0x2200;
    size_t per_page = sectors ? (sectors - 1) * sector_size + last_size : 0;
    uint64_t local = ((uint64_t)r[3] << 32) | r[2];

    /* Reject the entire request before touching RAM/media. The model stores
     * logical page bytes; no BCH encoding/correction or worn/bad blocks. */
    if (first >= Z9_NAND_PAGES || count > Z9_NAND_PAGES - first ||
        (first % Z9_NAND_PPB) + count > Z9_NAND_PPB ||
        (r[0x400 / 4] & 0xff00) || !sectors || !sector_size || !last_size ||
        offset >= Z9_NAND_PAGE || per_page > Z9_NAND_PAGE - offset ||
        !nand_ram_address(s, local, per_page * count, physical)) {
        return false;
    }
    *amount = per_page * count;
    g_autofree uint8_t *buffer = g_malloc(*amount);
    if (!reading && address_space_read(&address_space_memory, *physical,
              MEMTXATTRS_UNSPECIFIED, buffer, *amount) != MEMTX_OK) {
        return false;
    }
    for (uint32_t n = 0; n < count; n++) {
        gpointer key = GUINT_TO_POINTER(first + n + 1);
        uint8_t *page = g_hash_table_lookup(s->nand_pages, key);
        if (reading) {
            if (page) {
                memcpy(buffer + n * per_page, page + offset, per_page);
            } else {
                memset(buffer + n * per_page, 255, per_page);
            }
        } else {
            if (!page) {
                page = g_malloc(Z9_NAND_PAGE);
                memset(page, 255, Z9_NAND_PAGE);
                g_hash_table_insert(s->nand_pages, key, page);
            }
            for (size_t i = 0; i < per_page; i++) {
                page[offset + i] &= buffer[n * per_page + i];
            }
        }
    }
    return !reading || address_space_write(&address_space_memory, *physical,
              MEMTXATTRS_UNSPECIFIED, buffer, *amount) == MEMTX_OK;
}


bool get_ccomp_gpio_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->ccomp_gpio_model;
}


void set_ccomp_gpio_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "ccomp-gpio-model is immutable after realization"); return;
    }
    s->ccomp_gpio_model = value;
}


char *get_ccomp_gpio_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"request\":%s,\"level\":%s,\"requests\":%" PRIu64
        ",\"responses\":%" PRIu64 ",\"acks\":%" PRIu64 ",\"pending\":%u,\"mask\":%u,"
        "\"physical_timing_verified\":false,\"response_delay_ns\":100000}",
        s->ccomp_gpio_model ? "true" : "false", s->ccomp_gpio_request ? "true" : "false",
        s->ccomp_gpio_level ? "true" : "false", s->ccomp_gpio_requests,
        s->ccomp_gpio_responses, s->ccomp_gpio_acks, s->gpio_irq_config[0][2] & 0x80,
        s->gpio_irq_config[0][0] & 0x80);
}


bool get_capture_gpio_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->capture_gpio_model;
}


void set_capture_gpio_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->capture_gpio_irq[0] && value != s->capture_gpio_model) {
        error_setg(errp, "capture-gpio-model cannot change after realization");
        return;
    }
    s->capture_gpio_model = value;
}


void set_capture_gpio_input(Object *obj, const char *value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (!s->capture_gpio_model || !s->capture_gpio_irq[0] ||
        !value || strlen(value) != 1 || value[0] < '0' || value[0] > '3') {
        error_setg(errp, "capture-gpio-input requires realized capture model and decimal 0..3");
        return;
    }
    uint32_t next = value[0] - '0';
    uint32_t changed = (s->capture_gpio_levels ^ next) << 4;
    uint32_t levels = next << 4;
    /* +18 bits are set by the observed native configuration (mode2).
     * Single-polarity edges latch even while masked; +0 only gates the IRQ.
     * Level-triggered modes and debounce have not been characterized.
     */
    uint32_t matched = changed & ~(levels ^ s->gpio_irq_config[0][5]) &
                       s->gpio_irq_config[0][6] & 0x30;
    s->capture_gpio_levels = next;
    s->syscon[0x100c / 4] = (s->syscon[0x100c / 4] & ~0x30u) | levels;
    s->gpio_irq_config[0][2] |= matched;
    s->capture_gpio_edges += ctpop32(matched);
    capture_gpio_update(s);
}


char *get_capture_gpio_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"levels\":%u,\"pending\":%u,"
        "\"mask\":%u,\"polarity\":%u,\"type\":%u,\"edges\":%" PRIu64
        ",\"acks\":%" PRIu64 ",\"physical_timing_verified\":false}",
        s->capture_gpio_model ? "true" : "false", s->capture_gpio_levels,
        s->gpio_irq_config[0][2] & 0x30, s->gpio_irq_config[0][0] & 0x30,
        s->gpio_irq_config[0][5] & 0x30, s->gpio_irq_config[0][6] & 0x30,
        s->capture_gpio_edges, s->capture_gpio_acks);
}


bool multi_counter_arm(Z9MultiCounter *c)
{
    NikonZ9State *s = c->owner;
    unsigned ch = c->channel;
    uint32_t *cfg = s->multi_io_config[ch];
    if (!(s->multi_io_control[0] & (1u << ch)) ||
        (s->multi_io_control[1] & (1u << ch)) || c->reset) {
        return true;
    }
    if (cfg[1] > 255 || cfg[4] || cfg[7] || cfg[9] > 1 ||
        (cfg[9] && (cfg[10] > 1 || (uint64_t)cfg[11] > (uint64_t)cfg[2]+1)) ||
        cfg[14] > 1 || (cfg[14] && !cfg[15])) {
        fprintf(stderr,"Z9_MULTI_REJECT ch=%u divider=%u terminal=%u preload=%u mode10=%x mode1c=%x mode24=%x finite=%u periods=%u\n",
            ch,cfg[1],cfg[2],c->count,cfg[4],cfg[7],cfg[9],cfg[14],cfg[15]);
        return false; /* no external edge or pixel/recording trigger */
    }
    if (!c->running) {
        /* PWM uses the same explicit lab clock. Requested pulse/polarity
         * become active at first arm or the next period boundary; no GPIO
         * wire, pixel DMA or codec completion is inferred from the phase. */
        if (!c->pwm_initialized) {
            c->pwm_pulse=cfg[11];c->pwm_polarity=cfg[10]!=0;
            c->pwm_initialized=true;
        }
        uint64_t ticks = (uint64_t)(uint32_t)(cfg[2] - c->count) + 1;
        c->epoch_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
        c->running = true;
        timer_mod_ns(c->timer, c->epoch_ns + ticks * multi_counter_tick_ns(s, ch));
    }
    return true;
}


void multi_counter_expire(void *opaque)
{
    Z9MultiCounter *c = opaque;
    NikonZ9State *s = c->owner;
    unsigned ch = c->channel;
    if (!c->running) {
        return;
    }
    c->running = false;
    c->count = 0;
    c->pending |= 1;
    c->periods++;
    c->expirations++;
    c->pwm_pulse=s->multi_io_config[ch][11];
    c->pwm_polarity=s->multi_io_config[ch][10]!=0;
    if (s->multi_io_config[ch][14] && c->periods >= s->multi_io_config[ch][15]) {
        c->pending |= 8;
        s->multi_io_control[0] &= ~(1u << ch);
    }
    multi_counter_irq_update(c);
    if (c->expirations<=8 || !(c->expirations & (c->expirations-1))) {
        fprintf(stderr,"Z9_MULTI_COUNTER expire ch=%u periods=%u pending=%x total=%" PRIu64
            "; functional100MHz clock/PWM phase, no image event\n",ch,c->periods,c->pending,c->expirations);
    }
    if (!multi_counter_arm(c)) {
        unknown_access(s, 0x0e001100 + ch * 256, 0, 4, true);
    }
}


char *get_multi_counter_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *text = g_string_new("{\"clock_hz_assumption\":100000000,");
    g_string_append_printf(text,"\"enable\":%u,\"gate\":%u,\"channels\":[",
        s->multi_io_control[0],s->multi_io_control[1]);
    for (unsigned ch = 0; ch < 10; ch++) {
        Z9MultiCounter *c = &s->multi_counter[ch];
        g_string_append_printf(text,"%s{\"channel\":%u,\"running\":%s,\"counter\":%u,"
            "\"pending\":%u,\"periods\":%u,\"expirations\":%" PRIu64 ","
            "\"reset\":%s,\"epoch_ns\":%" PRIu64 ",\"pwm\":%s,"
            "\"pwm_pulse_active\":%u,\"pwm_polarity_active\":%u,\"pwm_level\":%u,\"config\":[",
            ch ? "," : "",ch,c->running ? "true" : "false",multi_counter_value(c),
            c->pending,c->periods,c->expirations,c->reset ? "true" : "false",c->epoch_ns,
            s->multi_io_config[ch][9] ? "true" : "false",c->pwm_pulse,c->pwm_polarity,
            s->multi_io_config[ch][9] && !c->reset && (s->multi_io_control[0]&(1u<<ch)) ?
                ((multi_counter_value(c)<c->pwm_pulse)^c->pwm_polarity) : c->pwm_polarity);
        for (unsigned i=0;i<16;i++) {
            g_string_append_printf(text,"%s%u",i ? "," : "",s->multi_io_config[ch][i]);
        }
        g_string_append(text,"]}");
    }
    g_string_append(text,"]}");
    return g_string_free(text,false);
}


char *get_stream154c_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"stop_model\":%s,\"empty_only\":true,\"channels\":[",
                           s->stream154c_stop_model ? "true" : "false");
    for (unsigned ch = 0; ch < 3; ch++) {
        g_string_append_printf(out, "%s{\"channel\":%u,\"states\":[%u,%u,%u],"
            "\"stop_requests\":%" PRIu64 ",\"reset_commands\":%" PRIu64 "}",
            ch ? "," : "", ch, s->stream154c_config[ch][0x100 / 4],
            s->stream154c_config[ch][0x200 / 4], s->stream154c_config[ch][0x300 / 4],
            s->stream154c_stop_requests[ch], s->stream154c_reset_commands[ch]);
    }
    g_string_append(out, "],\"processed_frames\":0,\"completion_events\":0}");
    return g_string_free(out, false);
}


bool get_primary_empty_end_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->primary_empty_end_model;
}


bool get_primary19d_config_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->primary19d_config_model;
}


void set_primary19d_config_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->engine150c_irq) {
        error_setg(errp, "primary19d-config-model is immutable after realization");
        return;
    }
    s->primary19d_config_model = value;
}


char *get_primary19d_config_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"enabled\":%s,\"valid\":%" PRIu64
        ",\"writes\":%" PRIu64 ",\"controla0_reads\":%" PRIu64
        ",\"pixel_bytes\":0,\"completion_events\":0,\"fields\":{",
        s->primary19d_config_model ? "true" : "false", s->primary19d_config_valid,
        s->primary19d_config_writes, s->primary19d_config_reads);
    for (unsigned i = 0; i < ARRAY_SIZE(primary19d_config_fields); i++) {
        g_string_append_printf(out, "%s\"0x%x\":%u", i ? "," : "",
            primary19d_config_fields[i].offset, s->primary19d_config_words[i]);
    }
    g_string_append(out, "},\"scope\":\"five original parameter leaves; valid +a0 configuration read only; no command/status/DMA/IRQ or physical readback claim\"}");
    return g_string_free(out, false);
}


bool get_primary19d_submit_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->primary19d_submit_model;
}


void set_primary19d_submit_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->engine150c_irq) {
        error_setg(errp, "primary19d-submit-model is immutable after realization");
        return;
    }
    s->primary19d_submit_model = value;
}


char *get_primary19d_submit_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"enabled\":%s,\"submitted\":%s,\"submits\":%" PRIu64
        ",\"starts\":0,\"pixel_bytes\":0,\"completion_events\":0,\"submitted_fields\":{",
        s->primary19d_submit_model ? "true" : "false",
        (s->engine150c_configured & 1) ? "true" : "false", s->primary19d_submits);
    for (unsigned i = 0; i < ARRAY_SIZE(primary19d_config_fields); i++) {
        g_string_append_printf(out, "%s\"0x%x\":%u", i ? "," : "",
            primary19d_config_fields[i].offset, s->primary19d_submitted_words[i]);
    }
    g_string_append(out, "},\"scope\":\"explicit complete61-word request1 only; submission snapshot is a functional assumption; no latch/start/DMA/status/IRQ\"}");
    return g_string_free(out, false);
}


bool get_primary19bc_config_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->primary19bc_config_model;
}


void set_primary19bc_config_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->engine150c_irq) {
        error_setg(errp, "primary19bc-config-model is immutable after realization");
        return;
    }
    s->primary19bc_config_model = value;
}


bool get_primary19bc_submit_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->primary19bc_submit_model;
}


void set_primary19bc_submit_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->engine150c_irq) {
        error_setg(errp, "primary19bc-submit-model is immutable after realization");
        return;
    }
    s->primary19bc_submit_model = value;
}


char *get_primary19bc_config_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"enabled\":%s,\"pixel_bytes\":0,\"completion_events\":0,\"banks\":[",
                           s->primary19bc_config_model ? "true" : "false");
    for (unsigned bank = 0; bank < 2; bank++) {
        g_string_append_printf(out, "%s{\"object_id\":%u,\"base\":%" PRIu64
            ",\"valid\":%u,\"writes\":%" PRIu64 ",\"fields\":{", bank ? "," : "",
            0x19b + bank, (uint64_t)primary19bc_bases[bank], s->primary19bc_valid[bank], s->primary19bc_writes[bank]);
        for (unsigned i = 0; i < ARRAY_SIZE(primary19bc_fields); i++) {
            g_string_append_printf(out, "%s\"0x%x\":%u", i ? "," : "",
                                   primary19bc_fields[i].offset, s->primary19bc_words[bank][i]);
        }
        g_string_append(out, "}}");
    }
    g_string_append(out, "],\"scope\":\"six original leaves, two independent banks, writes only; no readback/status/geometry/reset/DMA/IRQ claim\"}");
    return g_string_free(out, false);
}


char *get_primary19bc_submit_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"enabled\":%s,\"starts\":0,\"pixel_bytes\":0,\"completion_events\":0,\"banks\":[",
                           s->primary19bc_submit_model ? "true" : "false");
    for (unsigned bank = 0; bank < 2; bank++) {
        uint32_t request = 0x10u << bank;
        g_string_append_printf(out, "%s{\"request\":%u,\"submitted\":%s,\"submits\":%" PRIu64
            ",\"submitted_fields\":{", bank ? "," : "", request,
            (s->engine150c_configured & request) ? "true" : "false", s->primary19bc_submits[bank]);
        for (unsigned i = 0; i < ARRAY_SIZE(primary19bc_fields); i++) {
            g_string_append_printf(out, "%s\"0x%x\":%u", i ? "," : "",
                                   primary19bc_fields[i].offset, s->primary19bc_submitted_words[bank][i]);
        }
        g_string_append(out, "}}");
    }
    g_string_append(out, "],\"scope\":\"complete13-word request10/20 submission snapshots only; functional assumption, no latch/start/status/DMA/IRQ\"}");
    return g_string_free(out, false);
}


bool get_primary194_config_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->primary194_config_model;
}


void set_primary194_config_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->engine150c_irq) {
        error_setg(errp, "primary194-config-model is immutable after realization");
        return;
    }
    s->primary194_config_model = value;
}


char *get_primary194_config_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    uint32_t mask;
    unsigned total = 0, valid = 0;
    g_string_append_printf(out, "{\"enabled\":%s,\"object_id\":404,\"base\":%u,"
        "\"writes\":%" PRIu64 ",\"pixel_bytes\":0,\"completion_events\":0,\"fields\":{",
        s->primary194_config_model ? "true" : "false", 0x150d4000u, s->primary194_writes);
    for (unsigned off = 0; off < sizeof(s->primary194_words); off += 4) {
        if (!primary194_field_mask(off, &mask)) {
            continue;
        }
        g_string_append_printf(out, "%s\"0x%x\":%u", total++ ? "," : "", off, s->primary194_words[off / 4]);
    }
    g_string_append(out, "},\"valid_offsets\":[");
    for (unsigned off = 0; off < sizeof(s->primary194_words); off += 4) {
        if (s->primary194_valid[off / 4]) {
            g_string_append_printf(out, "%s\"0x%x\"", valid++ ? "," : "", off);
        }
    }
    g_string_append_printf(out, "],\"field_count\":%u,\"valid_count\":%u,"
        "\"scope\":\"11 original methods,165 possible words, conditional writes only; no readback/control/reset/geometry/DMA/IRQ claim\"}", total, valid);
    return g_string_free(out, false);
}


bool get_primary194_submit_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->primary194_submit_model;
}


void set_primary194_submit_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->engine150c_irq) {
        error_setg(errp, "primary194-submit-model is immutable after realization");
        return;
    }
    s->primary194_submit_model = value;
}


char *get_primary194_submit_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    uint32_t mask;
    unsigned count = 0;
    g_string_append_printf(out, "{\"enabled\":%s,\"submitted\":%s,\"submits\":%" PRIu64
        ",\"starts\":0,\"pixel_bytes\":0,\"completion_events\":0,\"submitted_fields\":{",
        s->primary194_submit_model ? "true" : "false",
        (s->engine150c_configured & 0x40) ? "true" : "false", s->primary194_submits);
    for (unsigned off = 0; off < sizeof(s->primary194_words); off += 4) {
        if (primary194_field_mask(off, &mask)) {
            g_string_append_printf(out, "%s\"0x%x\":%u", count++ ? "," : "", off,
                                   s->primary194_submitted_words[off / 4]);
        }
    }
    g_string_append(out, "},\"scope\":\"complete165-word request40 snapshot only; functional timing assumption, no latch/start/status/DMA/IRQ\"}");
    return g_string_free(out, false);
}


void set_primary_metadata14c_input(Object *obj, const char *value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    uint64_t word;
    /* QEMU machine options are not applied in command-line order. Check
     * cross-property prerequisites at realization, or at runtime only
     * after the GIC exists; argument parsing must not depend on order. */
    if ((s->engine150c_irq && !s->bootstrap_fixtures) || s->primary_metadata14c_input_valid ||
        !*value || (*value == '0' && value[1]) || *value < '0' || *value > '9' ||
        qemu_strtou64(value, NULL, 10, &word) || word > 127) {
        error_setg(errp, "primary-metadata14c-input requires bootstrap fixtures and one fresh canonical decimal7bit value; opaque diagnostic field only");
        return;
    }
    s->primary_metadata14c_input = word;
    s->primary_metadata14c_input_valid = true;
}


char *get_primary_metadata14c_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"input_valid\":%s,\"input\":%u,\"reads\":%" PRIu64
        ",\"register\":\"0x150c054c\",\"physical_source_verified\":false,"
        "\"pixel_bytes\":0,\"completion_events\":0,"
        "\"scope\":\"explicit opaque7bit diagnostic input; no format meaning, pixels or IRQ\"}",
        s->primary_metadata14c_input_valid ? "true" : "false",
        s->primary_metadata14c_input, s->primary_metadata14c_reads);
}


void set_primary_empty_end_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->engine150c_irq) {
        error_setg(errp, "primary empty end model is immutable after realization");
        return;
    }
    s->primary_empty_end_model = value;
}


char *get_primary_empty_end_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"pending\":%u,\"events\":%" PRIu64
        ",\"acks\":%" PRIu64 ",\"pixel_jobs\":0,\"timing_verified\":false}",
        s->primary_empty_end_model ? "true" : "false", s->primary_empty_end_pending,
        s->primary_empty_end_events, s->primary_empty_end_acks);
}


bool get_statistics_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->statistics_model;
}


void set_statistics_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->engine150c_irq) {
        error_setg(errp, "statistics model is immutable after realization");
        return;
    }
    s->statistics_model = value;
}


char *get_statistics_raw(Object *obj, Error **errp)
{
    return g_strdup(NIKON_Z9_LAB(obj)->statistics_raw_path ?: "");
}


void set_statistics_raw(Object *obj, const char *value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->engine150c_irq) {
        error_setg(errp, "statistics raw input is immutable after realization");
        return;
    }
    g_free(s->statistics_raw_path);
    s->statistics_raw_path = g_strdup(value);
}


char *get_statistics_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"source_sha256\":\"%s\",\"source_samples\":%" PRIu64
        ",\"frames\":%" PRIu64 ",\"bytes_written\":%" PRIu64 ",\"completion_events\":%" PRIu64
        ",\"acks\":%" PRIu64 ",\"descriptor_rejects\":%" PRIu64 ",\"pending\":%u,\"target\":%" PRIu64
        ",\"records_written\":%" PRIu64 ",\"last_records\":%u,\"cancelled_pending\":%" PRIu64
        ",\"width\":30,\"height\":12,\"stride\":64,\"full_isp\":false}",
        s->statistics_model ? "true" : "false", s->statistics_raw_sha256 ?: "",
        s->statistics_source_samples, s->statistics_frames, s->statistics_bytes,
        s->statistics_events, s->statistics_acks, s->statistics_rejects,
        s->statistics_pending, s->statistics_target,
        s->statistics_records, s->statistics_last_records, s->statistics_cancelled);
}


void set_zr_primary_bank1_input(Object *obj, const char *value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    uint32_t bits = !g_strcmp0(value, "0x20") ? 0x20 :
                    !g_strcmp0(value, "0x40") ? 0x40 :
                    !g_strcmp0(value, "0x60") ? 0x60 : 0;
    if (!s->zr_primary_bank1_model || !s->zr_primary_bank1_irq || !bits ||
        !(s->engine150c_active & 2) || (s->engine150c_stop_requested & 2)) {
        error_setg(errp, "zr-primary-bank1-input requires active realized ZR model and 0x20/0x40/0x60");
        return;
    }
    s->zr_primary_bank1_inputs++;
    s->zr_primary_bank1_pending |= bits;
    zr_primary_bank1_irq_update(s);
}


char *get_zr_primary_bank1_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"pending\":%u,\"mask\":%u,"
        "\"inputs\":%" PRIu64 ",\"acks\":%" PRIu64 ",\"active\":%u,"
        "\"stop_requested\":%u,\"intid\":263,\"pixel_bytes\":0,"
        "\"physical_source_verified\":false}",
        s->zr_primary_bank1_model ? "true" : "false", s->zr_primary_bank1_pending,
        s->engine_150c_init[0x248 / 4], s->zr_primary_bank1_inputs, s->zr_primary_bank1_acks,
        s->engine150c_active, s->engine150c_stop_requested);
}


void set_engine150c_bit2_input(Object *obj, const char *value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (!s->engine150c_bit2_model || !s->engine150c_irq ||
        !(s->engine150c_active & 2) || (s->engine150c_stop_requested & 2) ||
        !value || strcmp(value, "1")) {
        error_setg(errp, "engine150c-bit2-input requires an active realized bit2 model and value 1");
        return;
    }
    engine150c_bit2_pulse(s);
}


void set_engine150c_bit6_input(Object *obj, const char *value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (!s->engine150c_bit6_model || !s->engine150c_irq ||
        !(s->engine150c_active & 2) || (s->engine150c_stop_requested & 2) ||
        strcmp(value, "1")) {
        error_setg(errp, "engine150c-bit6-input requires an active realized bit6 model and value 1");
        return;
    }
    engine150c_bit6_pulse(s);
}


/* Functional RAW-derived MVD block-grid adapter. Geometry and row pitch
 * are latched from observed registers, never a fixed21x14 fixture. The
 * covered input width is the complete32-pixel block extent; partial
 * right-edge pixels stay zero in the declared padded row. Original
 * CEVA arithmetic, score mapping and physical timing remain unproved. */
bool engine1524_mvd_process(NikonZ9State *s)
{
    static const unsigned source_low_offsets[] = {
        0x134, 0x138, 0x13c, 0x140, 0x148, 0x14c, 0x150, 0x154,
    };
    static const unsigned destination_low_offsets[] = {
        0x188, 0x18c, 0x190, 0x194, 0x19c, 0x1a0, 0x1a4, 0x1a8,
    };
    uint32_t *fields = s->engine1524_enable_fields;
    unsigned columns = engine1524_parameter(fields, 0x50);
    unsigned rows = engine1524_parameter(fields, 0x54);
    unsigned stride = engine1524_parameter(fields, 0x12c);
    if (!columns || columns > 128 || !rows || rows > 128 ||
            stride < columns * 32 || stride > 8192 || (stride & 1)) {
        s->engine1524_rejects++;
        fprintf(stderr, "Z9_1524_MVD_REJECT reason=geometry-or-pitch\n");
        return false;
    }
    unsigned width = columns * 32, height = rows * 32;
    const size_t luma_bytes = (size_t)stride * height;
    const size_t result_view_bytes = (size_t)columns * rows * 16;
    uint32_t source_hi = engine1524_parameter(fields, 0x130);
    uint32_t destination_hi = engine1524_parameter(fields, 0x184);
    uint64_t source = (uint64_t)source_hi << 32 |
                      engine1524_parameter(fields, source_low_offsets[0]);
    uint64_t destination = (uint64_t)destination_hi << 32 |
                           engine1524_parameter(fields, destination_low_offsets[0]);
    for (unsigned i = 0; i < ARRAY_SIZE(source_low_offsets); i++) {
        if (engine1524_parameter(fields, source_low_offsets[i]) !=
                (uint32_t)source ||
            engine1524_parameter(fields, destination_low_offsets[i]) !=
                (uint32_t)destination) {
            s->engine1524_rejects++;
            fprintf(stderr, "Z9_1524_MVD_REJECT reason=nonuniform-plane-addresses\n");
            return false;
        }
    }
    if (engine1524_parameter(fields, 0x144) != source_hi ||
        engine1524_parameter(fields, 0x198) != destination_hi ||
        source_hi > 0xf || destination_hi > 0xf || !s->raw_pixels ||
        !dma_ram_range(s, source, luma_bytes) ||
        !dma_ram_range(s, destination, result_view_bytes) ||
        !(source + luma_bytes <= destination ||
          destination + result_view_bytes <= source)) {
        s->engine1524_rejects++;
        fprintf(stderr, "Z9_1524_MVD_REJECT reason=source-destination-or-input\n");
        return false;
    }

    uint8_t *yuv = nikon_raw_pixels_yuv(s->raw_pixels, width, height, stride, true);
    if (!yuv) {
        s->engine1524_rejects++;
        fprintf(stderr, "Z9_1524_MVD_REJECT reason=RAW-to-luma-conversion\n");
        return false;
    }
    const uint8_t *current = yuv;
    const uint8_t *previous = s->engine1524_previous_luma_size == luma_bytes &&
                              s->engine1524_input_width == width &&
                              s->engine1524_input_height == height &&
                              s->engine1524_input_stride == stride ?
                              s->engine1524_previous_luma : current;
    uint8_t *records = g_malloc(result_view_bytes);
    cpu_physical_memory_read(destination, records, result_view_bytes);
    unsigned vectors = 0;
    uint64_t absolute_error = 0;
    for (unsigned gy = 0; gy < rows; gy++) {
        for (unsigned gx = 0; gx < columns; gx++) {
            unsigned x = gx * 32, y = gy * 32;
            int best_dx = 0, best_dy = 0;
            uint32_t best_sad = engine1524_luma_sad(current, previous,
                                                    x, y, 0, 0, width, height, stride);
            if (best_sad) {
                for (int dy = -4; dy <= 4; dy++) {
                    for (int dx = -4; dx <= 4; dx++) {
                        if (!dx && !dy) {
                            continue;
                        }
                        uint32_t sad = engine1524_luma_sad(current, previous,
                                                           x, y, dx, dy, width, height, stride);
                        if (sad < best_sad) {
                            best_sad = sad;
                            best_dx = dx;
                            best_dy = dy;
                        }
                    }
                }
            }
            unsigned cell = gy * columns + gx;
            unsigned average_error = MIN(best_sad / 1024, 255);
            /* 1025 is the original consumer's inclusive minimum. The value
             * below carries measured tile similarity in this functional
             * adapter; it is not asserted to be the camera's score formula. */
            uint16_t support_score = 1025 + (1024 - average_error);
            stw_le_p(records + cell * 16, (uint16_t)(int16_t)best_dx);
            stw_le_p(records + cell * 16 + 2, (uint16_t)(int16_t)best_dy);
            stw_le_p(records + cell * 16 + 6, support_score);
            stw_le_p(records + cell * 16 + 8, average_error);
            vectors += !!(best_dx || best_dy);
            absolute_error += average_error;
        }
    }
    g_autofree char *input_sha = g_compute_checksum_for_data(
        G_CHECKSUM_SHA256, current, luma_bytes);
    cpu_physical_memory_write(source, current, luma_bytes);
    cpu_physical_memory_write(destination, records, result_view_bytes);
    g_free(records);
    g_free(s->engine1524_previous_luma);
    s->engine1524_previous_luma = g_memdup2(current, luma_bytes);
    s->engine1524_previous_luma_size = luma_bytes;
    g_free(yuv);

    g_free(s->engine1524_input_sha256);
    s->engine1524_input_sha256 = g_steal_pointer(&input_sha);
    s->engine1524_source_address = source;
    s->engine1524_destination_address = destination;
    s->engine1524_result_pointer = destination;
    s->engine1524_input_width = width;
    s->engine1524_input_height = height;
    s->engine1524_input_stride = stride;
    s->engine1524_input_jobs++;
    s->engine1524_processed_jobs++;
    s->engine1524_input_bytes += luma_bytes;
    s->engine1524_result_bytes += result_view_bytes;
    s->engine1524_status |= 1;
    s->engine1524_completion_events++;
    fprintf(stderr, "Z9_1524_MVD frame=%" PRIu64 " source=%" PRIx64
            " bytes=%zu destination=%" PRIx64 " records=%zu vectors=%u"
            " mean_abs_error=%" PRIu64 " status=1; functional Bayer luma model\n",
            s->engine1524_processed_jobs, source, luma_bytes, destination,
            result_view_bytes / 16, vectors, absolute_error / (columns * rows));
    engine1524_irq_update(s);
    return true;
}


void set_config1524_control100_input(Object *obj, const char *value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    uint64_t word;
    if (!s->config1524_model || s->config1524_control100_input_valid ||
        !*value || (*value == '0' && value[1]) || *value < '0' || *value > '9' ||
        qemu_strtou64(value, NULL, 10, &word) || word > 255) {
        error_setg(errp, "config1524-control100-input requires enabled model and one fresh canonical decimal byte; initial state hypothesis only");
        return;
    }
    s->config1524_control100_initial = word;
    s->config1524_words[18] = word;
    s->config1524_extended_valid |= 1;
    s->config1524_control100_input_valid = true;
}


bool get_config1524_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->config1524_model;
}


bool get_engine1524_control_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->engine1524_control_model;
}


bool get_engine1524_mvd_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->engine1524_mvd_model;
}


bool get_low_service_ram_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->low_service_ram_model;
}


void set_low_service_ram_model(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->low_service_ram_model = value;
}


void set_low_service_status_input(Object *obj, const char *value,
                                         Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    uint64_t status;
    if (!value || !*value || strspn(value, "0123456789") != strlen(value) ||
        (value[0] == '0' && value[1]) ||
        qemu_strtou64(value, NULL, 10, &status) || status > 7) {
        error_setg(errp, "low-service-status-input requires a canonical decimal 3-bit status");
        return;
    }
    s->low_service_status_input = status;
    s->low_service_status_valid = true;
}


char *get_low_service_status_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"valid\":%s,\"input\":%u,\"reads\":%" PRIu64
        ",\"address\":\"0x0c86a010\",\"camera_measured\":false}",
        s->low_service_status_valid ? "true" : "false",
        s->low_service_status_input, s->low_service_status_reads);
}


bool get_service_controller_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->service_controller_model;
}


void set_service_controller_model(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->service_controller_model = value;
}


void set_service_controller_status_input(Object *obj, const char *value,
                                                Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    uint64_t status;
    if (!value || !*value || strspn(value, "0123456789") != strlen(value) ||
        (value[0] == '0' && value[1]) ||
        qemu_strtou64(value, NULL, 10, &status) || status > UINT32_MAX) {
        error_setg(errp, "service-controller-status-input requires a canonical decimal u32");
        return;
    }
    s->service_controller_status_input = status;
    s->service_controller_status_valid = true;
}


void set_service_cluster_inputs(Object *obj, const char *value,
                                       Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    uint32_t inputs[3];
    g_auto(GStrv) parts = value ? g_strsplit(value, ":", -1) : NULL;
    if (!parts || g_strv_length(parts) != ARRAY_SIZE(inputs)) {
        error_setg(errp, "service-cluster-inputs requires ready:busy:completion decimal words");
        return;
    }
    for (unsigned i = 0; i < ARRAY_SIZE(inputs); i++) {
        uint64_t word;
        if (!*parts[i] || strspn(parts[i], "0123456789") != strlen(parts[i]) ||
            (parts[i][0] == '0' && parts[i][1]) ||
            qemu_strtou64(parts[i], NULL, 10, &word) || word > UINT32_MAX) {
            error_setg(errp, "invalid service cluster input %u", i);
            return;
        }
        inputs[i] = word;
    }
    if (!(inputs[0] & 0x10) || (inputs[1] & 1) || !(inputs[2] & 1)) {
        error_setg(errp, "service-cluster-inputs must advertise ready bit4, idle bit0, and completion bit0");
        return;
    }
    s->service_cluster_ready_input = inputs[0];
    s->service_cluster_busy_input = inputs[1];
    s->service_cluster_completion_input = inputs[2];
    s->service_cluster_inputs_valid = true;
}


char *get_service_controller_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"status_valid\":%s,\"status_input\":%u,"
        "\"status_reads\":%" PRIu64 ",\"register_writes\":[%" PRIu64 ",%" PRIu64
        ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 "],"
        "\"registers\":[\"0x0d154340\",\"0x0d154344\",\"0x0d154348\","
        "\"0x0d1508040\",\"0x0d1508000\",\"0x0d1508010\"],"
        "\"hardware_semantics_verified\":false}",
        s->service_controller_model ? "true" : "false",
        s->service_controller_status_valid ? "true" : "false",
        s->service_controller_status_input, s->service_controller_status_reads,
        s->service_controller_writes[0], s->service_controller_writes[1],
        s->service_controller_writes[2], s->service_controller_writes[3],
        s->service_controller_writes[4], s->service_controller_writes[5]);
}


char *get_service_cluster_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"inputs_valid\":%s,\"ready_input\":%u,"
        "\"busy_input\":%u,\"completion_input\":%u,\"completed\":%s,"
        "\"status_reads\":[%" PRIu64 ",%" PRIu64 ",%" PRIu64 "],"
        "\"cluster_writes\":[%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64
        ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 "],\"hardware_measured\":false}",
        s->service_cluster_inputs_valid ? "true" : "false",
        s->service_cluster_ready_input, s->service_cluster_busy_input,
        s->service_cluster_completion_input,
        s->service_cluster_completed ? "true" : "false",
        s->service_cluster_reads[0], s->service_cluster_reads[1],
        s->service_cluster_reads[2], s->service_cluster_writes[0],
        s->service_cluster_writes[1], s->service_cluster_writes[2],
        s->service_cluster_writes[3], s->service_cluster_writes[4],
        s->service_cluster_writes[5], s->service_cluster_writes[6]);
}


void set_engine1524_mvd_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->engine1524_irq) {
        error_setg(errp, "engine1524-mvd-model is immutable after realization");
        return;
    }
    s->engine1524_mvd_model = value;
}


void set_engine1524_control_model(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->engine1524_control_model = value;
}


char *get_engine1524_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"enabled\":%s,\"armed\":%s,\"starts\":%" PRIu64
        ",\"disables\":%" PRIu64 ",\"mvd_input_model\":%s,\"status\":%u,"
        "\"input_jobs\":%" PRIu64 ",\"processed_jobs\":%" PRIu64 ","
        "\"input_bytes\":%" PRIu64 ",\"result_bytes\":%" PRIu64 ","
        "\"completion_events\":%" PRIu64 ",\"acks\":%" PRIu64 ","
        "\"rejects\":%" PRIu64 ",\"source_address\":\"0x%" PRIx64 "\","
        "\"destination_address\":\"0x%" PRIx64 "\","
        "\"result_pointer\":\"0x%" PRIx64 "\",\"input_sha256\":\"%s\","
        "\"enable_fields\":{",
        s->engine1524_control_model ? "true" : "false", s->engine1524_armed ? "true" : "false",
        s->engine1524_starts, s->engine1524_disables,
        s->engine1524_mvd_model ? "true" : "false", s->engine1524_status,
        s->engine1524_input_jobs, s->engine1524_processed_jobs,
        s->engine1524_input_bytes, s->engine1524_result_bytes,
        s->engine1524_completion_events, s->engine1524_acks,
        s->engine1524_rejects, s->engine1524_source_address,
        s->engine1524_destination_address, s->engine1524_result_pointer,
        s->engine1524_input_sha256 ?: "");
    for (unsigned i = 0; i < ARRAY_SIZE(config1524_fields); i++) {
        g_string_append_printf(out, "%s\"0x%x\":%u", i ? "," : "",
            config1524_fields[i].offset, s->engine1524_enable_fields[i]);
    }
    g_string_append_printf(out,
        "},\"input_width\":%u,\"input_height\":%u,\"input_stride\":%u,\"scope\":\"%s\"}",
        s->engine1524_input_width, s->engine1524_input_height, s->engine1524_input_stride,
        s->engine1524_mvd_model ?
        "opt-in RAW-derived luma using latched32-pixel block grid and row pitch, padded rows and16-byte ARM records, masked W1C and INTID308; CEVA scores, partial edge pixels and physical timing remain unverified" :
        "complete configuration then enable/disable only; no input/processing/status/IRQ; physical latching unproven");
    return g_string_free(out, false);
}


void set_config1524_model(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->config1524_model = value;
}


char *get_config1524_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"enabled\":%s,\"valid\":%u,\"writes\":%" PRIu64
        ",\"extended_valid\":%" PRIu64 ",\"control100_input_valid\":%s,"
        "\"control100_initial\":%u,\"control100_reads\":%" PRIu64
        ",\"pixel_bytes\":0,\"fields\":{", s->config1524_model ? "true" : "false",
        s->config1524_valid, s->config1524_writes, s->config1524_extended_valid,
        s->config1524_control100_input_valid ? "true" : "false",
        s->config1524_control100_initial, s->config1524_control100_reads);
    for (unsigned i = 0; i < ARRAY_SIZE(config1524_fields); i++) {
        g_string_append_printf(out, "%s\"0x%x\":%u", i ? "," : "",
            config1524_fields[i].offset, s->config1524_words[i]);
    }
    g_string_append(out, "},\"scope\":\"original parameter stores and explicit initial +100 read-modify-write only; no transfer/status/completion or physical reset claim\"}");
    return g_string_free(out, false);
}


char *get_setup1524_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"control44\":%u,\"control48\":%u,"
        "\"pulse_asserted\":%s,\"control_pulses\":%" PRIu64
        ",\"pixel_bytes\":0,\"scope\":\"observed setup stores and 1-to-0 control pulse only; no physical reset, transfer or IRQ\"}",
        s->setup1524_control44, s->setup1524_control48,
        s->setup1524_pulse_asserted ? "true" : "false",
        s->setup1524_control_pulses);
}


/* Read-only scheduling evidence. A qtest socket is distinct from the qtest
 * accelerator; connecting the socket does not disable TCG's idle warp. */
bool get_service_core_event_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->service_core_event_model;
}


void set_service_core_event_model(Object *obj, bool value, Error **errp)
{
    if (first_cpu) {
        error_setg(errp, "service-core-event-model is a startup-only option");
        return;
    }
    NIKON_Z9_LAB(obj)->service_core_event_model = value;
}


bool get_primary_d980_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->primary_d980_model;
}


void set_primary_d980_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "primary-d980-config-model is immutable after realization");
        return;
    }
    s->primary_d980_model = value;
}


bool get_primary_d980_stream_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->primary_d980_stream_model;
}


void set_primary_d980_stream_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "primary-d980-stream-model is immutable after realization");
        return;
    }
    s->primary_d980_stream_model = value;
}


bool get_primary_d980_packed14_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->primary_d980_packed14_model;
}


void set_primary_d980_packed14_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "primary-d980-packed14-model is immutable after realization"); return;
    }
    s->primary_d980_packed14_model = value;
}


bool get_primary20_empty_reset_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->primary20_empty_reset_model;
}


void set_primary20_empty_reset_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "primary20-empty-reset-model is immutable after realization"); return;
    }
    s->primary20_empty_reset_model = value;
}


char *get_primary20_reset_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"asserted\":%s,\"asserts\":%" PRIu64
        ",\"releases\":%" PRIu64 ",\"pixel_bytes\":0,\"completion_events\":0,"
        "\"scope\":\"observed logical20/reset-ID1 initial empty reset; no device processing or ready status\"}",
        s->primary20_empty_reset_model ? "true" : "false", s->primary20_reset_asserted ? "true" : "false",
        s->primary20_reset_asserts, s->primary20_reset_releases);
}


char *get_yuvcmp_empty_reset_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"released\":%s,\"asserts\":%" PRIu64
        ",\"releases\":%" PRIu64 ",\"jobs\":0,\"pixel_bytes\":0,\"completion_events\":0}",
        s->bootstrap_fixtures ? "true" : "false", s->yuvcmp_released ? "true" : "false",
        s->yuvcmp_reset_asserts, s->yuvcmp_reset_releases);
}


char *get_primary_routing_reset_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"routes\":["
        "{\"unit\":20,\"reset_id\":1,\"asserted\":%s,\"asserts\":%" PRIu64 ",\"releases\":%" PRIu64 "},"
        "{\"unit\":21,\"reset_id\":21,\"asserted\":%s,\"asserts\":%" PRIu64 ",\"releases\":%" PRIu64 "}],"
        "\"pixel_bytes\":0,\"completion_events\":0,\"scope\":\"empty route reset only; no device processing\"}",
        s->primary20_empty_reset_model ? "true" : "false",
        s->primary20_reset_asserted ? "true" : "false", s->primary20_reset_asserts, s->primary20_reset_releases,
        s->primary21_reset_asserted ? "true" : "false", s->primary21_reset_asserts, s->primary21_reset_releases);
}


bool get_primary_d980_single_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->primary_d980_single_model;
}


void set_primary_d980_single_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "primary-d980-single-frame-model is immutable after realization");
        return;
    }
    s->primary_d980_single_model = value;
}


char *get_primary_d980_single_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"armed\":%s,\"epoch\":%" PRIu64
        ",\"completed_epoch\":%" PRIu64 ",\"frames\":%" PRIu64 ",\"requests\":%" PRIu64
        ",\"cancelled\":%" PRIu64 ",\"attempts\":%u,\"scope\":\"functional one-frame external input after original front2-to3 and bitmap200; physical protocol unproved\"}",
        s->primary_d980_single_model ? "true" : "false", s->primary_d980_single_armed ? "true" : "false",
        s->primary_d980_input_epoch, s->primary_d980_single_epoch, s->primary_d980_single_frames,
        s->primary_d980_single_requests, s->primary_d980_single_cancelled, s->primary_d980_single_attempts);
}


bool get_primary_d980_source_notify_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->primary_d980_source_notify_model;
}


void set_primary_d980_source_notify_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "primary-d980-source-notify-model is immutable after realization");
        return;
    }
    s->primary_d980_source_notify_model = value;
}


char *get_primary_d980_source_notify_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"notifications\":%" PRIu64
        ",\"scope\":\"existing source boundary after complete single-frame DMA; timing hypothesis\"}",
        s->primary_d980_source_notify_model ? "true" : "false", s->primary_d980_source_notifications);
}


bool get_primary_d980_live_single_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->primary_d980_live_single_model; }


void set_primary_d980_live_single_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "primary-d980-live-single-model is immutable after realization");
        return;
    }
    s->primary_d980_live_single_model = value;
}


bool get_primary_d980_prepared_start_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->primary_d980_prepared_start_model;
}


void set_primary_d980_prepared_start_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "primary-d980-prepared-start-model is immutable after realization");
        return;
    }
    s->primary_d980_prepared_start_model = value;
}


char *get_primary_d980_prepared_start_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"prepared\":%s,\"requests\":%" PRIu64
        ",\"starts\":%" PRIu64 ",\"cancelled\":%" PRIu64
        ",\"scope\":\"bounded preparation after reset before full unit start; input timing hypothesis\"}",
        s->primary_d980_prepared_start_model ? "true" : "false", s->primary_d980_prepared ? "true" : "false",
        s->primary_d980_prepare_requests, s->primary_d980_prepared_starts, s->primary_d980_prepare_cancelled);
}


bool get_primary_d980_channel_boundary_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->primary_d980_channel_boundary_model;
}


void set_primary_d980_channel_boundary_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "primary-d980-channel-boundary-model is immutable after realization");
        return;
    }
    s->primary_d980_channel_boundary_model = value;
}


char *get_primary_d980_channel_boundary_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"boundaries\":%" PRIu64
        ",\"coalesced\":%" PRIu64 ",\"scope\":\"channel0 external boundary after complete single-frame DMA; timing hypothesis\"}",
        s->primary_d980_channel_boundary_model ? "true" : "false",
        s->primary_d980_channel_boundaries, s->primary_d980_channel_coalesced);
}


bool get_primary_capture_direct_stop_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->primary_capture_direct_stop_model;
}


void set_primary_capture_direct_stop_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "primary-capture-direct-stop-model is immutable after realization");
        return;
    }
    s->primary_capture_direct_stop_model = value;
}


char *get_primary_capture_direct_stop_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"drains\":%"PRIu64
        ",\"coalesced_idle_units\":%u,\"deferred\":%s,\"deferred_epoch\":%"PRIu64
        ",\"deferred_requests\":%"PRIu64
        ",\"command_pending\":%u,\"command_events\":%"PRIu64
        ",\"command_acks\":%"PRIu64",\"scope\":\"401e pixel drain waits for real input/channel ACK; optional empty control stop creates no image\"}",
        s->primary_capture_direct_stop_model?"true":"false",s->primary_capture_direct_stops,
        s->primary_capture_direct_coalesced_units,s->primary_capture_deferred?"true":"false",
        s->primary_capture_deferred_epoch,s->primary_capture_deferred_requests,
        s->primary_capture_command_pending,s->primary_capture_command_events,s->primary_capture_command_acks);
}


char *get_primary_d980_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"enabled\":%s,\"valid\":%u,\"writes\":%" PRIu64
        ",\"submits\":%" PRIu64 ",\"stream_enabled\":%s,\"pixel_dma_bytes\":%" PRIu64
        ",\"frames\":%" PRIu64 ",\"pending\":%u,\"acks\":%" PRIu64 ",\"cancelled\":%" PRIu64
        ",\"rejects\":%" PRIu64 ",\"last_encoded\":%" PRIu64 ",\"last_physical\":%" PRIu64
        ",\"scope\":\"functional external Bayer writer; packed12 and slot cycling are hypotheses; native capture/save unproven\",",
        s->primary_d980_model ? "true" : "false", s->primary_d980_valid,
        s->primary_d980_writes, s->primary_d980_submits,
        s->primary_d980_stream_model ? "true" : "false", s->primary_d980_bytes,
        s->primary_d980_frames, s->primary_d980_pending, s->primary_d980_acks,
        s->primary_d980_cancelled, s->primary_d980_rejects,
        s->primary_d980_last_encoded, s->primary_d980_last_physical);
    g_string_append_printf(out, "\"packed14_enabled\":%s,\"cache_format\":%u,\"packing_physical_verified\":false,",
        s->primary_d980_packed14_model ? "true" : "false", s->primary_d980_cache_format);
    g_string_append(out, "\"shadow\":{");
    for (unsigned bank = 0; bank < 3; bank++) {
        const uint32_t *words = bank == 0 ? s->primary_d980_words :
            bank == 1 ? s->primary_d980_submitted : s->primary_d980_latched;
        if (bank) { g_string_append_printf(out, "},\"%s\":{", bank == 1 ? "submitted" : "latched"); }
        for (unsigned i = 0; i < ARRAY_SIZE(primary_d980_fields); i++) {
            g_string_append_printf(out, "%s\"0x%x\":%u", i ? "," : "",
                primary_d980_fields[i].offset, words[i]);
        }
    }
    g_string_append(out, "}}");
    return g_string_free(out, false);
}


bool get_primary_stopped_source_reset_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->primary_stopped_source_reset_model;
}


void set_primary_stopped_source_reset_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "primary-stopped-source-reset-model is immutable after realization");
        return;
    }
    s->primary_stopped_source_reset_model = value;
}


bool get_primary_preview_reset_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->primary_preview_reset_model; }


void set_primary_preview_reset_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "primary-preview-reset-model is immutable after realization");
        return;
    }
    s->primary_preview_reset_model = value;
}


char *get_primary_preview_reset_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"resets\":%" PRIu64
        ",\"pixel_bytes\":0,\"completion_events\":0,\"physical_reset_verified\":false}",
        s->primary_preview_reset_model ? "true" : "false", s->primary_preview_resets);
}


bool get_primary_reset_idle_stop_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->primary_reset_idle_stop_model;
}


void set_primary_reset_idle_stop_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "primary-reset-idle-stop-model is immutable after realization");
        return;
    }
    s->primary_reset_idle_stop_model = value;
}


bool get_primary_reset_queued_start_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->primary_reset_queued_start_model; }

void set_primary_reset_queued_start_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp,"queued start policy is immutable after realization"); return;
    }
    s->primary_reset_queued_start_model=value;
}

char *get_primary_reset_queued_start_state(Object *obj, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"pending_units\":%u,\"queued\":%"PRIu64
        ",\"resumed\":%"PRIu64",\"masked_end_restarts\":%"PRIu64
        ",\"empty_capture_stops\":%"PRIu64",\"empty_capture_epoch\":%"PRIu64",\"physical_reset_verified\":false}",
        s->primary_reset_queued_start_model?"true":"false",s->primary_reset_queued_units,
        s->primary_reset_queued_starts,s->primary_reset_resumed_starts,s->primary_masked_end_restarts,
        s->primary_empty_capture_stops,s->primary_empty_capture_epoch);
}


char *get_primary_reset_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"stage\":%u,\"completed\":%" PRIu64
        ",\"idle_stop_enabled\":%s,\"previous_units\":%u,\"idle_stop_requested\":%u,\"idle_direct_done\":%u,\"idle_stop_requests\":%" PRIu64
        ",\"idle_pulse_resets\":%" PRIu64
        ",\"scope\":\"modeled reset cancellation; idle-generation STOP and quiescent prefix-free pulse; no pixel/ISR completion\"}",
        s->primary_reset_stage, s->primary_reset_count,
        s->primary_reset_idle_stop_model ? "true" : "false", s->primary_reset_previous_units,
        s->engine150c_idle_stop_requested, s->primary_idle_direct_done, s->primary_reset_idle_stop_requests,
        s->primary_idle_pulse_resets);
}



bool get_primary_reset_parameter_retention_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->primary_reset_parameter_retention_model; }


void set_primary_reset_parameter_retention_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "primary-reset-parameter-retention-model is immutable after realization"); return;
    }
    s->primary_reset_parameter_retention_model = value;
}


char *get_primary_reset_parameter_retention_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"supported_units\":16414,\"last_retained\":%u,"
        "\"retention_events\":%" PRIu64 ",\"pixel_bytes\":0,\"completion_events\":0,"
        "\"physical_reset_semantics_verified\":false,"
        "\"scope\":\"retain only previously configured capture401e parameter validity across bounded reset; activity/latch/events still cancel\"}",
        s->primary_reset_parameter_retention_model ? "true" : "false",
        s->primary_reset_parameter_retained, s->primary_reset_parameter_retention_events);
}

bool get_video_forced_stop_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->video_forced_stop_model; }

void set_video_forced_stop_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp,"video forced stop immutable after realization");return;
    }
    s->video_forced_stop_model=value;
}

char *get_video_forced_stop_state(Object *obj, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"requests\":%" PRIu64 ",\"commands\":%" PRIu64
        ",\"cancelled_unused_frames\":%" PRIu64 ",\"pixel_bytes\":0,"
        "\"descriptor_ready\":%s,\"active\":%u,\"requested\":%u,\"done\":%u,\"direct_done\":%u,"
        "\"last_rejection\":{\"valid\":%s,\"value\":%u,\"size\":%u,\"descriptor_ready\":%s,\"video_route\":%s,"
        "\"active\":%u,\"requested\":%u,\"done\":%u,\"direct_done\":%u,\"allowed\":%u},"
        "\"scope\":\"known active source stop independent of current DMA descriptor; preserve owners until hold/kick/drain; no IRQ ACK injection\"}",
        s->video_forced_stop_model ? "true" : "false",s->video_forced_stop_requests,
        s->video_forced_stop_commands,s->video_forced_stop_cancelled_frames,
        video_raw_descriptor(s) ? "true" : "false",s->engine150c_active,s->engine150c_stop_requested,
        s->engine150c_stop_done,s->engine150c_direct_stop_done,
        s->video_stop_reject_valid ? "true" : "false",s->video_stop_reject_value,s->video_stop_reject_size,
        s->video_stop_reject_descriptor ? "true" : "false",s->video_stop_reject_route ? "true" : "false",
        s->video_stop_reject_active,s->video_stop_reject_requested,s->video_stop_reject_done,
        s->video_stop_reject_direct_done,s->video_stop_reject_allowed);
}


bool get_primary_parameter_control_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->primary_parameter_control_model;
}


void set_primary_parameter_control_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->engine150c_irq) {
        error_setg(errp, "primary-parameter-control-model is immutable after realization");
        return;
    }
    s->primary_parameter_control_model = value;
}


char *get_primary_parameter_control_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    uint32_t mask;
    unsigned count = 0, bank;
    g_string_append_printf(out, "{\"enabled\":%s,\"latched\":%u,\"active\":%u,\"commits\":%" PRIu64
        ",\"starts\":%" PRIu64 ",\"pixel_bytes\":0,\"completion_events\":0,\"groups\":{\"0x1\":{",
        s->primary_parameter_control_model ? "true" : "false", s->engine150c_latched & 0x40071,
        s->engine150c_active & 0x40071, s->primary_parameter_commits, s->primary_parameter_starts);
    for (unsigned i = 0; i < ARRAY_SIZE(primary19d_config_fields); i++) {
        g_string_append_printf(out, "%s\"0x%x\":%u", i ? "," : "", primary19d_config_fields[i].offset,
                               s->primary_parameter19d_latched[i]);
    }
    for (unsigned b = 0; b < 2; b++) {
        g_string_append_printf(out, "},\"0x%x\":{", b ? 0x20 : 0x10);
        for (unsigned i = 0; i < ARRAY_SIZE(primary19bc_fields); i++) {
            g_string_append_printf(out, "%s\"0x%x\":%u", i ? "," : "", primary19bc_fields[i].offset,
                                   s->primary_parameter19bc_latched[b][i]);
        }
    }
    g_string_append(out, "},\"0x40\":{");
    for (unsigned off = 0; off < sizeof(s->primary_parameter194_latched); off += 4) {
        if (primary194_field_mask(off, &mask)) {
            g_string_append_printf(out, "%s\"0x%x\":%u", count++ ? "," : "", off,
                                   s->primary_parameter194_latched[off / 4]);
        }
    }
    count = 0;
    g_string_append(out, "},\"0x40000\":{");
    for (unsigned off = 0; off < sizeof(s->primary_parameter150d_latched); off += 4) {
        if (config150d_word(s, 0x150d2000 + off, 4, &mask, &bank)) {
            g_string_append_printf(out, "%s\"0x%x\":%u", count++ ? "," : "", off,
                                   s->primary_parameter150d_latched[off / 4]);
        }
    }
    g_string_append(out, "}},\"scope\":\"selected submitted-parameter latch/start; functional timing, waiting for external work, no pixel/IRQ completion\"}");
    return g_string_free(out, false);
}


char *get_engine150c_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"enabled\":%s,\"configured\":%u,\"latched\":%u,"
        "\"active\":%u,\"commits\":%" PRIu64 ",\"starts\":%" PRIu64
        ",\"processed_jobs\":0,\"completion_events\":0,\"upper_targets\":[",
        s->engine150c_control_model ? "true" : "false", s->engine150c_configured,
        s->engine150c_latched, s->engine150c_active, s->engine150c_commits, s->engine150c_starts);
    for (unsigned i = 0; i < 6; i++) {
        g_string_append_printf(out, "%s%" PRIu64, i ? "," : "", s->engine150c_upper_targets[i]);
    }
    g_string_append(out, "],\"e_targets\":[");
    for (unsigned i = 0; i < 4; i++) {
        g_string_append_printf(out, "%s%" PRIu64, i ? "," : "", s->engine150c_e_targets[i]);
    }
    g_string_append(out, "],\"upper_fields\":[");
    for (unsigned i = 0; i < 9; i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", s->engine150c_upper_latched[i]);
    }
    g_string_append(out, "],\"upper_table\":[");
    for (unsigned i = 0; i < ARRAY_SIZE(s->engine150c_table_latched); i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", s->engine150c_table_latched[i]);
    }
    g_string_append(out, "],\"upper_lut\":[");
    for (unsigned bank = 0; bank < 4; bank++) {
        for (unsigned i = 0; i < 17; i++) {
            g_string_append_printf(out, "%s%u", bank || i ? "," : "",
                                   s->engine150c_lut_latched[bank][i]);
        }
    }
    g_string_append(out, "],\"primary_fields\":[");
    for (unsigned i = 0; i < ARRAY_SIZE(s->engine150c_primary_latched); i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", s->engine150c_primary_latched[i]);
    }
    g_string_append_printf(out, "],\"upper_control\":%u,\"e_fields\":[",
                           s->engine_150c_upper_control);
    for (unsigned i = 0; i < ARRAY_SIZE(s->engine150c_e_latched); i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", s->engine150c_e_latched[i]);
    }
    g_string_append(out, "],\"second_upper_targets\":[");
    for (unsigned i = 0; i < 6; i++) {
        g_string_append_printf(out, "%s%" PRIu64, i ? "," : "", s->engine150c_second_targets[i]);
    }
    g_string_append(out, "],\"second_e_targets\":[");
    for (unsigned i = 0; i < 4; i++) {
        g_string_append_printf(out, "%s%" PRIu64, i ? "," : "", s->engine150c_second_e_targets[i]);
    }
    g_string_append(out, "],\"second_upper_fields\":[");
    for (unsigned i = 0; i < 9; i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", s->engine150c_second_latched[i]);
    }
    g_string_append(out, "],\"second_upper_table\":[");
    for (unsigned i = 0; i < ARRAY_SIZE(s->engine150c_second_table_latched); i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", s->engine150c_second_table_latched[i]);
    }
    g_string_append(out, "],\"second_upper_lut\":[");
    for (unsigned bank = 0; bank < 4; bank++) {
        for (unsigned i = 0; i < 17; i++) {
            g_string_append_printf(out, "%s%u", bank || i ? "," : "",
                                   s->engine150c_second_lut_latched[bank][i]);
        }
    }
    g_string_append(out, "],\"second_primary_fields\":[");
    for (unsigned i = 0; i < ARRAY_SIZE(s->engine150c_second_primary_latched); i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", s->engine150c_second_primary_latched[i]);
    }
    g_string_append_printf(out, "],\"second_upper_control\":%u,\"second_e_fields\":[",
                           s->engine_150c_second_control);
    for (unsigned i = 0; i < ARRAY_SIZE(s->engine150c_second_e_latched); i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", s->engine150c_second_e_latched[i]);
    }
    g_string_append(out, "],\"e_parameters\":[");
    for (unsigned i = 0; i < ARRAY_SIZE(s->engine150ce_parameters_latched[0]); i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", s->engine150ce_parameters_latched[0][i]);
    }
    g_string_append(out, "],\"second_e_parameters\":[");
    for (unsigned i = 0; i < ARRAY_SIZE(s->engine150ce_parameters_latched[1]); i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", s->engine150ce_parameters_latched[1][i]);
    }
    g_string_append(out, "],\"ea_config\":[");
    for (unsigned i = 0; i < ARRAY_SIZE(s->engine150cea_config_latched); i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", s->engine150cea_config_latched[i]);
    }
    g_string_append(out, "],\"d5_config\":[");
    for (unsigned i = 0; i < ARRAY_SIZE(s->engine150d5_config_latched); i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", s->engine150d5_config_latched[i]);
    }
    g_string_append(out, "],\"d51_config\":[");
    for (unsigned i = 0; i < ARRAY_SIZE(s->engine150d51_config_latched); i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", s->engine150d51_config_latched[i]);
    }
    g_string_append(out, "],\"d52_config\":[");
    for (unsigned i = 0; i < ARRAY_SIZE(s->engine150d52_config_latched); i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", s->engine150d52_config_latched[i]);
    }
    g_string_append(out, "],\"d6_config\":[");
    for (unsigned i = 0; i < ARRAY_SIZE(s->engine150d6_config_latched); i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", s->engine150d6_config_latched[i]);
    }
    g_string_append(out, "],\"d8_config\":[");
    for (unsigned i = 0; i < ARRAY_SIZE(s->engine150d8_config_latched); i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", s->engine150d8_config_latched[i]);
    }
    g_string_append(out, "],\"d9a_config\":[");
    for (unsigned i = 0; i < ARRAY_SIZE(s->engine150d9a_latched); i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", s->engine150d9a_latched[i]);
    }
    g_string_append_printf(out, "],\"ea_flags\":[%u,%u],\"stop_model\":%s,\"stop_requested\":%u,"
        "\"stop_done\":%u,\"stop_pending\":%u,\"stop_reset_asserted\":%u,"
        "\"stop_reset_released\":%u,\"stop_requests\":%" PRIu64
        ",\"stop_events\":%" PRIu64 ",\"stop_acks\":%" PRIu64
        ",\"direct_stop_done\":%u,\"direct_stop_pending\":%u,\"direct_stop_pending1\":%u"
        ",\"direct_stop_requests\":%" PRIu64 ",\"direct_stop_events\":%" PRIu64
        ",\"direct_stop_acks\":%" PRIu64
        ",\"bit2_model\":%s,\"bit2_pending\":%u,\"bit2_inputs\":%" PRIu64
        ",\"bit2_acks\":%" PRIu64
        ",\"bit6_model\":%s,\"bit6_pending\":%u,\"bit6_inputs\":%" PRIu64
        ",\"bit6_acks\":%" PRIu64 "}",
        s->engine150cea_latched[0], s->engine150cea_latched[1],
        s->engine150c_stop_model ? "true" : "false", s->engine150c_stop_requested,
        s->engine150c_stop_done, s->engine150c_stop_pending,
        s->engine150c_stop_reset_asserted, s->engine150c_stop_reset_released,
        s->engine150c_stop_requests, s->engine150c_stop_events, s->engine150c_stop_acks,
        s->engine150c_direct_stop_done, s->engine150c_direct_stop_pending, s->engine150c_direct_stop_pending1,
        s->engine150c_direct_stop_requests, s->engine150c_direct_stop_events,
        s->engine150c_direct_stop_acks, s->engine150c_bit2_model ? "true" : "false",
        s->engine150c_bit2_pending, s->engine150c_bit2_inputs, s->engine150c_bit2_acks,
        s->engine150c_bit6_model ? "true" : "false", s->engine150c_bit6_pending,
        s->engine150c_bit6_inputs, s->engine150c_bit6_acks);
    return g_string_free(out, false);
}


char *get_engine1518_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new("{\"processed_jobs\":0,\"completion_events\":0,\"instances\":[");
    for (unsigned i = 0; i < ARRAY_SIZE(s->engine1518); i++) {
        Z9Engine1518 *e = &s->engine1518[i];
        g_string_append_printf(out, "%s{\"drains\":%" PRIu64
            ",\"drain_acks\":%" PRIu64 ",\"irq\":%s,",
            i ? "," : "", e->drains, e->drain_acks,
            e->irq_level ? "true" : "false");
        g_string_append_printf(out, "\"pending\":%u,\"reset_pulses\":%" PRIu64
            ",\"lut_bank\":%u,\"lut_cursor\":%u,\"lut_selected\":%s,"
            "\"lut_low_pending\":%s,\"lut_low\":%u,\"lut_entries\":%" PRIu64 ",\"config\":[",
            e->pending, e->reset_pulses, e->lut_bank, e->lut_cursor,
            e->lut_selected ? "true" : "false", e->lut_low_pending ? "true" : "false",
            e->lut_low, e->lut_entries);
        for (unsigned j = 0; j < ARRAY_SIZE(e->config); j++) {
            g_string_append_printf(out, "%s%u", j ? "," : "", e->config[j]);
        }
        g_string_append(out, "],\"luts\":[");
        for (unsigned bank = 0; bank < 8; bank++) {
            g_string_append_printf(out, "%s[", bank ? "," : "");
            for (unsigned j = 0; j < 128; j++) {
                g_string_append_printf(out, "%s%" PRIu64, j ? "," : "", e->lut[bank][j]);
            }
            g_string_append_c(out, ']');
        }
        g_string_append(out, "]}");
    }
    g_string_append(out, "]}");
    return g_string_free(out, false);
}


bool get_engine152_control_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->engine152_control_model;
}


void set_engine152_control_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->engine150c_irq) {
        error_setg(errp, "engine152-control-model is immutable after realization");
        return;
    }
    s->engine152_control_model = value;
}


bool get_primary19bc_zero_results_input(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->primary19bc_zero_results_input;
}


void set_primary19bc_zero_results_input(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->engine150c_irq) {
        error_setg(errp, "primary19bc-zero-results-input is immutable after realization");
        return;
    }
    s->primary19bc_zero_results_input = value;
}


char *get_primary19bc_result_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"diagnostic_zero_input\":%s,\"reads\":[%" PRIu64 ",%" PRIu64 "],"
        "\"pixel_derived\":false,\"camera_acceptance\":false}",
        s->primary19bc_zero_results_input ? "true" : "false",
        s->primary19bc_result_reads[0], s->primary19bc_result_reads[1]);
}


bool get_pipeline_aux_zero_input(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->pipeline_aux_zero_input;
}


void set_pipeline_aux_zero_input(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->engine150c_irq) {
        error_setg(errp, "pipeline-aux-zero-input is immutable after realization");
        return;
    }
    s->pipeline_aux_zero_input = value;
}


char *get_engine152_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"reset\":%s,\"reset_asserts\":%" PRIu64
        ",\"reset_releases\":%" PRIu64 ",\"pending\":%u,"
        "\"control_enabled\":%s,\"active\":%s,\"starts\":%" PRIu64 ",\"stops\":%" PRIu64 ","
        "\"processed_jobs\":0,\"completion_events\":0,\"config\":[",
        s->engine152_reset ? "true" : "false", s->engine152_reset_asserts,
        s->engine152_reset_releases, s->engine152_pending,
        s->engine152_control_model ? "true" : "false", s->engine152_active ? "true" : "false",
        s->engine152_starts, s->engine152_stops);
    for (unsigned i = 0; i < ARRAY_SIZE(s->engine152_config); i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", s->engine152_config[i]);
    }
    g_string_append(out, "]}");
    return g_string_free(out, false);
}


bool get_engine151_control_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->engine151_control_model;
}


void set_engine151_control_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->engine150c_irq) {
        error_setg(errp, "engine151-control-model is immutable after realization");
        return;
    }
    s->engine151_control_model = value;
}

bool get_engine151_active_program_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->engine151_active_program_model; }

void set_engine151_active_program_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp,"active ISP program selection immutable after realization");return;
    }
    s->engine151_active_program_model=value;
}

char *get_engine151_active_program_state(Object *obj, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);GString *out=g_string_new(NULL);
    g_string_append_printf(out,"{\"enabled\":%s,\"instances\":[",s->engine151_active_program_model?"true":"false");
    for (unsigned i=0;i<2;i++) {
        g_string_append_printf(out,"%s{\"active\":%s,\"running_ready\":%s,\"next_start_ready\":%s,"
            "\"latched_parameter_valid\":%"PRIu64",\"shadow_enable\":%u,\"latched_enable\":%u,"
            "\"shadow_input_mode\":%u,\"latched_input_mode\":%u}",
            i?",":"",s->engine151_active[i]?"true":"false",engine151_running_ready(s,i)?"true":"false",
            engine151_control_ready(s,i)?"true":"false",s->engine151_latched_parameter_valid[i],
            s->engine151_config[i][0x1c/4],s->engine151_latched[i][0x1c/4],
            s->engine151_config[i][0x218/4],s->engine151_latched[i][0x218/4]);
    }
    g_string_append(out,"],\"scope\":\"functional admitted active snapshot while next shadow configuration changes; START/hold/reset/STOP/live IRQ ownership remain checked; physical control staging and original algorithms unverified\"}");
    return g_string_free(out,false);
}


char *get_engine151_control_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"enabled\":%s,\"pixel_bytes\":0,\"completion_events\":0,\"instances\":[",
                           s->engine151_control_model ? "true" : "false");
    for (unsigned i = 0; i < 2; i++) {
        bool comma = false;
        g_string_append_printf(out, "%s{\"base\":%u,\"ready\":%s,\"active\":%s,"
            "\"starts\":%" PRIu64 ",\"stops\":%" PRIu64 ",\"parameter_valid\":%" PRIu64 ",\"latched\":{",
            i ? "," : "", 0x15100000 + i * 0x40000,
            engine151_control_ready(s, i) ? "true" : "false",
            s->engine151_active[i] ? "true" : "false",
            s->engine151_starts[i], s->engine151_stops[i], s->engine151_parameter_valid[i]);
        for (unsigned j = 0; j < ARRAY_SIZE(s->engine151_latched[i]); j++) {
            if (s->engine151_latched[i][j]) {
                g_string_append_printf(out, "%s\"0x%x\":%u", comma ? "," : "", j * 4,
                                       s->engine151_latched[i][j]);
                comma = true;
            }
        }
        g_string_append(out, "}}");
    }
    g_string_append(out, "],\"scope\":\"functional start/stop and request snapshot; no parameter DMA, pixel processing, completion IRQ or physical timing proof\"}");
    return g_string_free(out, false);
}


bool get_engine151_raw_output_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->engine151_raw_output_model; }


void set_engine151_raw_output_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "engine151-raw-output-model is immutable after realization"); return;
    }
    s->engine151_raw_output_model = value;
}


char *get_engine151_raw_output_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"jobs\":%" PRIu64
        ",\"bytes\":%" PRIu64 ",\"source\":%" PRIu64 ",\"target\":%" PRIu64
        ",\"frame\":%" PRIu64 ",\"acks\":%" PRIu64 ",\"pending\":%s,"
        "\"physical_algorithm_verified\":false,"
        "\"scope\":\"neutral full packed14 RAM side copy with existing NV16, both written before shared bit1 IRQ; no LUT/NR/compression proof\"}",
        s->engine151_raw_output_model ? "true" : "false", s->engine151_raw_output_jobs,
        s->engine151_raw_output_bytes, s->engine151_raw_output_source, s->engine151_raw_output_target,
        s->engine151_raw_output_frame, s->engine151_capture_acks,
        s->engine151_capture_pending ? "true" : "false");
}


char *get_engine151_capture_wait_state(Object *obj, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"waiting\":%s,\"failed\":%s,\"bank\":%u,"
        "\"after_frame\":%" PRIu64 ",\"requests\":%" PRIu64 ",\"completions\":%" PRIu64
        ",\"cancels\":%" PRIu64 ",\"physical_timing_verified\":false}",
        s->engine151_capture_waiting?"true":"false",s->engine151_capture_wait_failed?"true":"false",
        s->engine151_capture_wait_bank,s->engine151_capture_wait_after,s->engine151_capture_wait_requests,
        s->engine151_capture_wait_completions,s->engine151_capture_wait_cancels);
}


bool get_engine151_capture_pixels_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->engine151_capture_pixels_model;
}


void set_engine151_capture_pixels_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->engine150c_irq) {
        error_setg(errp, "engine151-capture-pixels-model is immutable after realization"); return;
    }
    s->engine151_capture_pixels_model = value;
}


char *get_engine151_capture_pixels_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"jobs\":%" PRIu64 ",\"bytes\":%" PRIu64
        ",\"acks\":%" PRIu64 ",\"pending\":%s,\"consumed_dma_frame\":%" PRIu64
        ",\"source\":%" PRIu64 ",\"y\":%" PRIu64 ",\"uv\":%" PRIu64
        ",\"width\":%u,\"height\":%u,\"stride\":%u,\"physical_algorithm_verified\":false,"
        "\"scope\":\"actual D980 RAM; crop/RGGB cell/sRGB/BT601 NV16 approximation; no parameter LUT/denoise; bit1 completion timing hypothesis\"}",
        s->engine151_capture_pixels_model ? "true" : "false", s->engine151_capture_jobs,
        s->engine151_capture_bytes, s->engine151_capture_acks,
        s->engine151_capture_pending ? "true" : "false", s->engine151_capture_consumed_frame,
        s->engine151_capture_source, s->engine151_capture_y, s->engine151_capture_uv,
        s->engine151_capture_width, s->engine151_capture_height, s->engine151_capture_stride);
}

bool get_video_secondary_parallel_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->video_secondary_parallel_model; }

void set_video_secondary_parallel_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp,"parallel secondary input immutable after realization");return;
    }
    s->video_secondary_parallel_model=value;
}

bool get_video_secondary_sensor_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->video_secondary_sensor_model; }

void set_video_secondary_sensor_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp,"secondary sensor input immutable after realization");return;
    }
    s->video_secondary_sensor_model=value;
}

char *get_video_secondary_sensor_state(Object *obj, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    char *state=g_strdup_printf("{\"enabled\":%s,\"route\":%s,\"ready\":%s,"
        "\"epoch\":%"PRIu64",\"consumed\":%"PRIu64",\"sample_bytes\":%"PRIu64
        ",\"cancels\":%"PRIu64",\"samples_sha256\":\"%s\","
        "\"scope\":\"functional declared sensor clock/Bayer source to ISP1; independent input with stopped decoder, optional parallel receiver; no original DSP/ISP or physical topology proof\"}",
        s->video_secondary_sensor_model?"true":"false",video_secondary_sensor_route(s)?"true":"false",
        s->video_secondary_sensor_ready?"true":"false",s->video_secondary_sensor_epoch,
        s->video_secondary_sensor_consumed,s->video_secondary_sensor_bytes,s->video_secondary_sensor_cancels,
        s->video_secondary_sensor_sha256?s->video_secondary_sensor_sha256:"");

    GString *out=g_string_new_len(state,strlen(state)-1);g_free(state);
    g_string_append_printf(out,",\"parallel_enabled\":%s,\"parallel_route\":%s",
        s->video_secondary_parallel_model?"true":"false",
        video_secondary_parallel_route(s)?"true":"false");
    g_string_append_printf(out,",\"parallel_packet_epoch\":%"PRIu64
        ",\"parallel_waiting_for_packet\":%s",s->video_secondary_parallel_epoch,
        (s->engine152c_stream_requested && video_secondary_parallel_route(s) &&
         (!s->video_raw_packet_owned || s->video_secondary_parallel_epoch>=s->video_raw_epoch))
         ?"true":"false");
    g_string_append_printf(out,",\"gates\":{\"descriptor\":%s,\"clock\":%s,\"primary_reset\":%u,"
        "\"primary_active\":%u,\"primary_hold\":%u,\"packet_owned\":%s,\"decoded_owned\":%s,"
        "\"source_gate\":%u,\"isp_pending\":%u,\"source_pending\":%u,\"headers\":[%u,%u,%u]}}",
        video_raw_descriptor(s)?"true":"false",s->event_timing_active?"true":"false",s->primary_reset_stage,
        s->engine150c_active,s->engine_150c_init[0x18/4],s->video_raw_packet_owned?"true":"false",
        s->video_raw_frame_ready?"true":"false",s->engine1518[2].config[0x30/4],s->engine151_pending[1],
        s->engine1518[2].pending,s->engine1542_pending[1],s->engine1542_pending[10],s->engine1542_pending[11]);
    return g_string_free(out,false);
}


bool get_video_secondary_source_end_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->video_secondary_source_end_model; }

void set_video_secondary_source_end_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp,"secondary source end immutable after realization");return;
    }
    s->video_secondary_source_end_model=value;
}

char *get_video_secondary_source_end_state(Object *obj, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"group_transfers\":%u,\"ends\":%"PRIu64
        ",\"acks\":%"PRIu64",\"cancels\":%"PRIu64",\"pending\":%u,"
        "\"scope\":\"functional source1 end after three actual secondary sensor/ISP transfers; original bit29 client and W1C own retirement; physical framing/original algorithms unverified\"}",
        s->video_secondary_source_end_model?"true":"false",s->video_secondary_source_group,
        s->video_secondary_source_ends,s->video_secondary_source_acks,s->video_secondary_source_cancels,
        s->engine1518[2].pending&0x20000000);
}


/* Original primary group0 status bits3/4 become source events2/3.
 * This functional combined path posts both only after an independently owned
 * internal RAW input and all six submitted Y/UV RAM transfers have completed.
 * Native ISR/W1C owns notification and retirement. Physical staging/timing
 * and original arithmetic remain unverified; no software flag is written. */
bool get_video_primary_boundaries_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->video_primary_boundaries_model; }

void set_video_primary_boundaries_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp,"video primary boundaries immutable after realization");return;
    }
    s->video_primary_boundaries_model=value;
}

bool get_video_primary_input_boundary_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->video_primary_input_boundary_model; }

void set_video_primary_input_boundary_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp,"input boundary selection immutable after realization");return;
    }
    s->video_primary_input_boundary_model=value;
}


char *get_video_primary_boundaries_state(Object *obj, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"pending\":%u,\"mask\":%u,"
        "\"decoded_input_epoch\":%"PRIu64",\"sensor_input_epoch\":%"PRIu64","
        "\"separate_input\":%s,\"input_frames\":%"PRIu64",\"input_epoch\":%"PRIu64","
        "\"frames\":%"PRIu64",\"input_acks\":%"PRIu64",\"output_acks\":%"PRIu64
        ",\"cancels\":%"PRIu64",\"scope\":\"functional primary input/output boundaries: combined default or independent owned uncompressed RAW; output requires six actual Y/UV transfers; native ISR/W1C only; physical timing and original algorithms unverified\"}",
        s->video_primary_boundaries_model?"true":"false",s->video_primary_boundaries_pending,
        s->engine_150c_init[0x200/4],s->video_primary_decoded_input_epoch,s->video_primary_sensor_input_epoch,
        s->video_primary_input_boundary_model?"true":"false",
        s->video_primary_input_frames,s->video_primary_input_epoch,s->video_primary_boundaries_frames,
        s->video_primary_input_acks,s->video_primary_output_acks,s->video_primary_boundaries_cancels);
}


bool get_video_receiver_before_supplier_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->video_receiver_before_supplier_model; }

void set_video_receiver_before_supplier_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp,"video receiver ordering immutable after realization");return;
    }
    s->video_receiver_before_supplier_model=value;
}


bool get_video_secondary_isp_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->video_secondary_isp_model; }

void set_video_secondary_isp_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp,"secondary video ISP immutable after realization");return;
    }
    s->video_secondary_isp_model=value;
}

char *get_video_secondary_isp_state(Object *obj, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"ready\":%s,\"frames\":%"PRIu64
        ",\"scope\":\"bounded ISP1/internal video RAW to posted Y/UV; original IRQ ownership; functional approximation, original arithmetic/physical route unverified\"}",
        s->video_secondary_isp_model?"true":"false",video_secondary_isp_ready(s)?"true":"false",
        s->video_secondary_isp_frames);
}


bool get_video_source_end_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->video_source_end_model; }

void set_video_source_end_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp,"video source frame end immutable after realization");return;
    }
    s->video_source_end_model=value;
}

char *get_video_source_end_state(Object *obj, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"group_transfers\":%u,\"ends\":%"PRIu64
        ",\"acks\":%"PRIu64",\"cancels\":%"PRIu64",\"pending\":%u,"
        "\"scope\":\"functional source0 group after three actual RAW/ISP transfers; original client/W1C own delivery; physical framing and original algorithms unverified\"}",
        s->video_source_end_model?"true":"false",s->video_source_group_transfers,
        s->video_source_group_ends,s->video_source_group_acks,s->video_source_group_cancels,
        s->engine1518[0].pending&0x20000000);
}


bool get_video_yuv_output_events_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->video_yuv_output_events_model; }

void set_video_yuv_output_events_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp,"video YUV output events immutable after realization");return;
    }
    s->video_yuv_output_events_model=value;
}

char *get_video_yuv_output_state(Object *obj, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"frames\":%"PRIu64
        ",\"refills\":%"PRIu64",\"banks\":%"PRIu64",\"waits\":%"PRIu64
        ",\"scope\":\"experimental C0 completion after actual YUV DMA from internal RAW; C1 ownership separate, fresh output banks required; physical/original algorithms unverified\"}",
        s->video_yuv_output_events_model?"true":"false",s->video_yuv_output_frames,
        s->video_yuv_output_refills,s->video_yuv_output_banks,s->video_yuv_output_waits);
}


bool get_engine151_video_stream_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->engine151_video_stream_model;
}


void set_engine151_video_stream_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp,"video ISP stream model immutable after realization");return;
    }
    s->engine151_video_stream_model = value;
}


char *get_engine151_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new("{\"processed_jobs\":0,\"completion_events\":0,\"instances\":[");
    for (unsigned i = 0; i < 2; i++) {
        g_string_append_printf(out, "%s{\"drains\":%" PRIu64 ",\"drain_acks\":%" PRIu64 ",",
            i ? "," : "", s->engine151_drains[i], s->engine151_drain_acks[i]);
        g_string_append_printf(out, "\"hold\":%u,\"reset_flags\":%u,\"pending\":%u,"
            "\"empty_stops\":%" PRIu64 ",\"initializations\":%" PRIu64 ",\"config\":[",
            s->engine151_hold[i], s->engine151_reset_flags[i],
            s->engine151_pending[i], s->engine151_empty_stops[i], s->engine151_initializations[i]);
        for (unsigned j = 0; j < ARRAY_SIZE(s->engine151_config[i]); j++) {
            g_string_append_printf(out, "%s%u", j ? "," : "", s->engine151_config[i][j]);
        }
        g_string_append(out, "]}");
    }
    g_string_append(out, "]}");
    return g_string_free(out, false);
}


bool get_engine1543_control_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->engine1543_control_model;
}


void set_engine1543_control_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->engine150c_irq) {
        error_setg(errp, "engine1543-control-model is immutable after realization");
        return;
    }
    s->engine1543_control_model = value;
}



bool get_engine1543_capture_control_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->engine1543_capture_control_model;
}


void set_engine1543_capture_control_model(Object *obj, bool value,
                                                 Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->engine150c_irq) {
        error_setg(errp, "engine1543-capture-control-model is immutable after realization");
        return;
    }
    s->engine1543_capture_control_model = value;
}


bool get_engine1543_video_control_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->engine1543_video_control_model;
}


void set_engine1543_video_control_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp,"engine1543 video model immutable after realization");return;
    }
    s->engine1543_video_control_model = value;
}


bool get_capture_stream_rearm_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->capture_stream_rearm_model;
}


void set_capture_stream_rearm_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "capture-stream-rearm-model is immutable after realization");
        return;
    }
    s->capture_stream_rearm_model = value;
}


char *get_capture_stream_rearm_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"rearms\":%" PRIu64
        ",\"physical_control_verified\":false}",
        s->capture_stream_rearm_model ? "true" : "false", s->capture_stream_rearms);
}

bool get_engine1543_retained_start_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->engine1543_retained_start_model; }

void set_engine1543_retained_start_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp,"retained header START model immutable after realization");return;
    }
    s->engine1543_retained_start_model=value;
}


char *get_engine1543_control_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"enabled\":%s,\"capture_control_enabled\":%s,\"pixel_bytes\":0,\"completion_events\":0,\"blocks\":[",
                           s->engine1543_control_model ? "true" : "false",
                           s->engine1543_capture_control_model ? "true" : "false");
    for (unsigned j = 0; j < 3; j++) {
        g_string_append_printf(out, "%s{\"base\":%u,\"ready\":%s,\"config_valid\":%u,"
            "\"buffer_valid\":\"%016" PRIx64 "\",\"active\":%s,\"held\":%s,"
            "\"starts\":%" PRIu64 ",\"stops\":%" PRIu64 ",\"holds\":%" PRIu64 ",\"latched\":{",
            j ? "," : "", engine1542_bases[j + 10],
            (engine1543_ready(s, j) || z63_engine1543_standby_ready(s, j))
                ? "true" : "false",
            s->engine1543_valid[j], s->engine1543_buffer_valid[j],
            s->engine1543_active[j] ? "true" : "false", s->engine1543_held[j] ? "true" : "false",
            s->engine1543_starts[j], s->engine1543_stops[j], s->engine1543_holds[j]);
        bool comma = false;
        for (unsigned k = 0; k < ARRAY_SIZE(s->engine1543_latched[j]); k++) {
            if (s->engine1543_latched[j][k]) {
                g_string_append_printf(out, "%s\"0x%x\":%u", comma ? "," : "", k * 4, s->engine1543_latched[j][k]);
                comma = true;
            }
        }
        g_string_append(out, "}}");
    }
    g_string_append_printf(out, "],\"video_control_enabled\":%s,\"retained_start_enabled\":%s,"
        "\"prior_video_program_known\":%s,\"retained_starts\":%" PRIu64
        ",\"scope\":\"header control; optional previously accepted own-program START while adjacent configuration changes; data readiness unchanged, no pixels/IRQ\"}",
        s->engine1543_video_control_model ? "true" : "false",s->engine1543_retained_start_model ? "true" : "false",
        s->engine1543_video_program_known ? "true" : "false",s->engine1543_retained_starts);
    return g_string_free(out, false);
}


bool get_engine1542_ram_input_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->engine1542_ram_input_model; }


void set_engine1542_ram_input_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "engine1542-ram-input-control-model is immutable after realization"); return;
    }
    s->engine1542_ram_input_model = value;
}


char *get_engine1542_ram_input_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"enabled\":%s,\"active\":%s,\"ready\":%s,\"base\":%u,"
        "\"config_valid\":%u,\"starts\":%" PRIu64 ",\"stops\":%" PRIu64 ",\"latched\":{",
        s->engine1542_ram_input_model ? "true" : "false",
        s->engine1542_ram_input_active ? "true" : "false",
        engine1542_ram_input_ready(s) ? "true" : "false", 0x15421200,
        s->engine1542_ram_input_valid, s->engine1542_ram_input_starts, s->engine1542_ram_input_stops);
    bool comma = false;
    for (unsigned j = 0; j < ARRAY_SIZE(s->engine1542_ram_input_latched); j++) {
        if (s->engine1542_ram_input_latched[j]) {
            g_string_append_printf(out, "%s\"0x%x\":%u", comma ? "," : "", j * 4, s->engine1542_ram_input_latched[j]);
            comma = true;
        }
    }
    g_string_append(out, "},\"pixel_bytes\":0,\"completion_events\":0,\"physical_protocol_verified\":false,"
        "\"scope\":\"native510 A2 finite RAM input control snapshot/stop; no data, results or completion IRQ\"}");
    return g_string_free(out, false);
}


char *get_engine1542_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new("{\"processed_jobs\":0,\"completion_events\":0,\"blocks\":[");
    for (unsigned i = 0; i < ARRAY_SIZE(engine1542_bases); i++) {
        g_string_append_printf(out, "%s{\"base\":%u,\"pending\":%u,\"acknowledgements\":%" PRIu64 ",\"config\":{",
            i ? "," : "", engine1542_bases[i], s->engine1542_pending[i], s->engine1542_acks[i]);
        bool comma = false;
        for (unsigned j = 0; j < ARRAY_SIZE(s->engine1542_config[i]); j++) {
            if (s->engine1542_config[i][j]) {
                g_string_append_printf(out, "%s\"0x%x\":%u", comma ? "," : "", j * 4, s->engine1542_config[i][j]);
                comma = true;
            }
        }
        g_string_append(out, "}}");
    }
    g_string_append(out, "]}");
    return g_string_free(out, false);
}


void set_adc_input(Object *obj, const char *value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    uint16_t input[4] = { 0 };
    const char *p = value;
    for (unsigned ch = 0; ch < 4; ch++) {
        unsigned n = 0, digits = 0;
        while (*p >= '0' && *p <= '9' && digits < 4) {
            n = n * 10 + (*p++ - '0');
            digits++;
        }
        if (!digits || n > 1023 || *p != (ch == 3 ? '\0' : ':')) {
            error_setg(errp, "adc-input requires four decimal 10-bit values, e.g. 256:512:768:1023");
            return;
        }
        input[ch] = n;
        if (ch < 3) { p++; }
    }
    memcpy(s->adc_input, input, sizeof(input));
    s->adc_input_valid = true;
}


char *get_adc_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"fixture\":%s,\"input_valid\":%s,\"conversions\":%"
                           PRIu64 ",\"control\":%u,\"config\":%u,\"status\":%u,"
                           "\"samples\":[%u,%u,%u,%u]}",
                           s->adc_fixture ? "true" : "false",
                           s->adc_input_valid ? "true" : "false", s->adc_conversions,
                           s->adc_control, s->adc_config, s->adc_status,
                           s->adc_samples[0], s->adc_samples[1],
                           s->adc_samples[2], s->adc_samples[3]);
}


bool get_engine153_deferred_input(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->engine153_deferred_input_model; }


void set_engine153_deferred_input(Object *obj,bool value,Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp,"engine153-deferred-input-model is immutable after realization");return;
    }
    s->engine153_deferred_input_model=value;
}


char *get_engine153_deferred_state(Object *obj, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);GString *out=g_string_new(NULL);
    g_string_append_printf(out,"{\"enabled\":%s,\"physical_timing_verified\":false,\"banks\":[",
        s->engine153_deferred_input_model ? "true":"false");
    for (unsigned b=0;b<2;b++) {
        g_string_append_printf(out,"%s{\"waiting\":%s,\"failed\":%s,\"after_frame\":%" PRIu64
            ",\"requests\":%" PRIu64 ",\"completions\":%" PRIu64 ",\"cancels\":%" PRIu64 "}",
            b ? ",":"",s->engine153_waiting[b] ? "true":"false",s->engine153_wait_failed[b] ? "true":"false",
            s->engine153_wait_after[b],s->engine153_wait_requests[b],s->engine153_wait_completions[b],s->engine153_wait_cancels[b]);
    }
    g_string_append(out,"]}");return g_string_free(out,false);
}


bool get_engine153_alternate_bank_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->engine153_alternate_bank_model;
}


void set_engine153_alternate_bank_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "engine153-alternate-bank-model is immutable after realization");
        return;
    }
    s->engine153_alternate_bank_model = value;
}


char *get_engine153_alternate_bank_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"jobs\":[%" PRIu64 ",%" PRIu64
        "],\"acks\":[%" PRIu64 ",%" PRIu64 "],\"pending\":[%u,%u],"
        "\"consumed_dma_frames\":[%" PRIu64 ",%" PRIu64 "],"
        "\"physical_algorithm_verified\":false,"
        "\"scope\":\"neutral RAW in-place transport through alternating banks\"}",
        s->engine153_alternate_bank_model ? "true" : "false",
        s->engine153_jobs[0], s->engine153_jobs[1], s->engine153_acks[0], s->engine153_acks[1],
        s->engine153_pending[0], s->engine153_pending[1],
        s->engine153_consumed_dma_frame[0], s->engine153_consumed_dma_frame[1]);
}


bool get_engine153_frame_pass_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->engine153_frame_pass_model;
}


void set_engine153_frame_pass_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "engine153-frame-pass-model is immutable after realization"); return;
    }
    s->engine153_frame_pass_model = value;
}


char *get_engine153_frame_pass_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"enabled\":%s,\"physical_algorithm_verified\":false,\"scope\":\"neutral full-frame copy; internal multiscale processing and scratch unsupported; statusbit0 and mask20 hypotheses\",\"banks\":[",
        s->engine153_frame_pass_model ? "true" : "false");
    for (unsigned b = 0; b < 2; b++) {
        g_string_append_printf(out, "%s{\"jobs\":%" PRIu64 ",\"bytes\":%" PRIu64
            ",\"pending\":%u,\"acks\":%" PRIu64 ",\"source\":%" PRIu64
            ",\"target\":%" PRIu64 ",\"consumed_dma_frame\":%" PRIu64 "}",
            b ? "," : "", s->engine153_jobs[b], s->engine153_bytes[b], s->engine153_pending[b],
            s->engine153_acks[b], s->engine153_last_source[b], s->engine153_last_target[b],
            s->engine153_consumed_dma_frame[b]);
    }
    g_string_append(out, "]}"); return g_string_free(out, false);
}



bool get_engine153_inplace_identity_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->engine153_inplace_identity_model;
}


void set_engine153_inplace_identity_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "engine153-inplace-identity-model is immutable after realization"); return;
    }
    s->engine153_inplace_identity_model = value;
}


char *get_engine153_inplace_identity_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"jobs\":%" PRIu64 ",\"bytes\":%" PRIu64
        ",\"acks\":%" PRIu64 ",\"pending\":%u,\"source\":%" PRIu64
        ",\"target\":%" PRIu64 ",\"consumed_dma_frame\":%" PRIu64
        ",\"last_actual_ram_fnv1a64\":%" PRIu64
        ",\"physical_algorithm_verified\":false,\"scope\":\"diagnostic neutral NR convention; actual full RAM read/write in place; D8/pyramid/scratch roles unproved and untouched\"}",
        s->engine153_inplace_identity_model ? "true" : "false", s->engine153_jobs[1],
        s->engine153_bytes[1], s->engine153_acks[1], s->engine153_pending[1],
        s->engine153_last_source[1], s->engine153_last_target[1],
        s->engine153_consumed_dma_frame[1], s->engine153_identity_hash);
}


bool get_yuvcmp_config_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->yuvcmp_config_model;
}


void set_yuvcmp_config_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "yuvcmp-config-model is immutable after realization"); return;
    }
    s->yuvcmp_config_model = value;
}


bool get_yuvcmp_channels_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->yuvcmp_channels_model;
}


void set_yuvcmp_channels_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "yuvcmp-channels-model is immutable after realization"); return;
    }
    s->yuvcmp_channels_model = value;
}


char *get_yuvcmp_config_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"enabled\":%s,\"channels_enabled\":%s,\"writes\":%" PRIu64
        ",\"empty_resets\":%" PRIu64 ",\"arms\":%" PRIu64 ",\"stops\":%" PRIu64
        ",\"jobs\":0,\"pixel_bytes\":0,\"completion_events\":0,\"registers\":[",
        s->yuvcmp_config_model ? "true" : "false", s->yuvcmp_channels_model ? "true" : "false",
        s->yuvcmp_config_writes, s->yuvcmp_local_resets, s->yuvcmp_arms, s->yuvcmp_stops);
    bool comma = false;
    for (unsigned i = 0; i < ARRAY_SIZE(s->yuvcmp_config); i++) {
        if (!s->yuvcmp_config[i]) { continue; }
        g_string_append_printf(out, "%s{\"address\":%u,\"value\":%u}",
            comma ? "," : "", 0x15640000 + i * 4, s->yuvcmp_config[i]);
        comma = true;
    }
    g_string_append(out, "]}");
    return g_string_free(out, false);
}

bool get_video_processing_config_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->video_processing_config_model; }

void set_video_processing_config_model(Object *obj,bool value,Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp,"video processing config immutable after realization");return;
    }
    s->video_processing_config_model=value;
}

char *get_video_processing_config_state(Object *obj,Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    GString *g=g_string_new(NULL);
    g_string_append_printf(g,"{\"enabled\":%s,\"writes\":%" PRIu64 ",\"reads\":%" PRIu64
        ",\"status_acks\":%" PRIu64 ",\"global\":[%u,%u,%u,%u],\"ports\":[",
        s->video_processing_config_model ? "true" : "false",s->video_processing_writes,
        s->video_processing_reads,s->video_processing_status_acks,s->video_processing_global[0],
        s->video_processing_global[1],s->video_processing_global[2],s->video_processing_global[3]);
    for (unsigned p=0;p<2;p++) {
        g_string_append_printf(g,"%s{\"base\":%u,\"initialized\":%s,\"words\":[",
            p ? "," : "",0x16019000+p*0x1000,video_processing_port_initialized(s,p) ? "true" : "false");
        for (unsigned i=0;i<192;i++) { g_string_append_printf(g,"%s%u",i ? "," : "",s->video_processing_ports[p][i]); }
        g_string_append(g,"]}");
    }
    g_string_append(g,"],\"pixel_bytes\":0,\"completion_events\":0,\"physical_algorithm_verified\":false,"
        "\"scope\":\"retained original global/two-port/eight-slot initialization; aggregate VPU completion owned by explicit codec model; no raw processing, DMA or shader result\"}");
    return g_string_free(g,false);
}

bool get_video_initial_reset_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->video_initial_reset_model; }

void set_video_initial_reset_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "video initial reset mode is immutable after realization"); return;
    }
    s->video_initial_reset_model = value;
}

char *get_video_initial_reset_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"initial_nr_releases\":[%" PRIu64 ",%" PRIu64
        "],\"reset15_released\":%s,\"reset15_asserts\":%" PRIu64 ",\"reset15_releases\":%" PRIu64
        ",\"pixel_bytes\":0,\"completion_events\":0,\"physical_unit_identity_verified\":false,"
        "\"scope\":\"unarmed NR initialization with preserved upstream ownership; observed empty unit15 reset; no processing/DMA/IRQ result\"}",
        s->video_initial_reset_model ? "true" : "false", s->video_nr_initial_releases[0], s->video_nr_initial_releases[1],
        s->video_reset15_released ? "true" : "false", s->video_reset15_asserts, s->video_reset15_releases);
}

bool get_video_nr_reset_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->video_nr_reset_model; }

void set_video_nr_reset_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp,"video NR reset immutable after realization");return;
    }
    s->video_nr_reset_model=value;
}

char *get_video_nr_reset_state(Object *obj, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"asserts\":[%" PRIu64 ",%" PRIu64
        "],\"releases\":[%" PRIu64 ",%" PRIu64 "],\"release_latch\":%u,"
        "\"pixel_bytes\":0,\"completion_events\":0,\"physical_nr_verified\":false,"
        "\"scope\":\"original reset IDs4a/4b empty lifecycle after source/backend/ISP owners retire; not NR computation\"}",
        s->video_nr_reset_model ? "true" : "false",s->video_nr_reset_asserts[0],s->video_nr_reset_asserts[1],
        s->video_nr_reset_releases[0],s->video_nr_reset_releases[1],s->peripheral_release8);
}


bool get_video_peripheral_control_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->video_peripheral_control_model; }

void set_video_peripheral_control_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp,"video peripheral control immutable after realization");return;
    }
    s->video_peripheral_control_model=value;
}

char *get_video_peripheral_control_state(Object *obj, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"selection\":%u,\"latched\":%u,\"pending\":%s,"
        "\"commands\":%" PRIu64 ",\"polls\":%" PRIu64 ",\"front_active\":%s,"
        "\"front_starts\":%" PRIu64 ",\"front_stops\":%" PRIu64 ","
        "\"pixel_bytes\":0,\"irq_events\":0,\"physical_control_verified\":false}",
        s->video_peripheral_control_model ? "true" : "false",s->video_peripheral_selection,
        s->video_peripheral_latched,s->video_peripheral_pending ? "true" : "false",
        s->video_peripheral_commands,s->video_peripheral_polls,s->engine1530_active ? "true" : "false",
        s->engine1530_starts,s->engine1530_stops);
}

bool get_video_backend_drain_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->video_backend_drain_model; }

void set_video_backend_drain_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp,"video backend drain immutable after realization");return;
    }
    s->video_backend_drain_model=value;
}

char *get_video_backend_drain_state(Object *obj, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);GString *out=g_string_new(NULL);
    g_string_append_printf(out,"{\"enabled\":%s,\"backends\":[",s->video_backend_drain_model ? "true" : "false");
    for (unsigned i=0;i<2;i++) {
        g_string_append_printf(out,"%s{\"base\":%u,\"requested\":%s,\"done\":%s,\"requests\":%" PRIu64
            ",\"events\":%" PRIu64 ",\"acks\":%" PRIu64 "}",i ? "," : "",i ? 0x15300000 : 0x152c0000,
            s->video_backend_drain_requested[i] ? "true" : "false",s->video_backend_drain_done[i] ? "true" : "false",
            s->video_backend_drain_requests[i],s->video_backend_drain_events[i],s->video_backend_drain_acks[i]);
    }
    g_string_append_printf(out,"],\"pixel_bytes\":0,\"physical_timing_verified\":false,"
        "\"last_rejection\":{\"valid\":%s,\"port\":%u,\"size\":%u,\"value\":%" PRIu64
        ",\"descriptor_ready\":%s,\"active\":%s,\"source_active\":%u,\"source_hold\":%u,\"hold\":%u,"
        "\"owned\":%s,\"pending\":%u,\"requested\":%s,\"done\":%s},"
        "\"scope\":\"known active or explicitly disabled backend STOP; local hold fences its own producer; actual packet/data/end owners retained; no guest wait edits\"}",
        s->video_backend_reject_valid ? "true" : "false",s->video_backend_reject_port,
        s->video_backend_reject_size,s->video_backend_reject_value,
        s->video_backend_reject_descriptor ? "true" : "false",s->video_backend_reject_active ? "true" : "false",
        s->video_backend_reject_source_active,s->video_backend_reject_source_hold,s->video_backend_reject_hold,
        s->video_backend_reject_owned ? "true" : "false",s->video_backend_reject_pending,
        s->video_backend_reject_requested ? "true" : "false",s->video_backend_reject_done ? "true" : "false");
    return g_string_free(out,false);
}


char *get_engine1530_config_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"enabled\":%s,\"held\":%s,\"writes\":%" PRIu64
        ",\"empty_resets\":%" PRIu64 ",\"jobs\":0,\"pixel_bytes\":0,\"completion_events\":0,\"front\":[",
        s->engine153_config_model ? "true" : "false", s->engine1530_config[0x404 / 4] ? "true" : "false",
        s->engine1530_writes, s->engine1530_empty_resets);
    for (unsigned i = 0; i < ARRAY_SIZE(s->engine1530_config); i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", s->engine1530_config[i]);
    }
    g_string_append(out, "],\"core\":[");
    for (unsigned i = 0; i < ARRAY_SIZE(s->engine15b0_config); i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", s->engine15b0_config[i]);
    }
    g_string_append(out, "],\"scope\":\"observed object1fb empty init and configuration; processing unimplemented\"}");
    return g_string_free(out, false);
}


bool get_engine153_config_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->engine153_config_model;
}


void set_engine153_config_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "engine153-config-model is immutable after realization"); return;
    }
    s->engine153_config_model = value;
}


char *get_engine153_config_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"enabled\":%s,\"jobs\":0,\"completion_events\":0,\"scope\":\"sparse original configuration retention; start and processing unsupported\",\"banks\":[",
        s->engine153_config_model ? "true" : "false");
    for (unsigned bank = 0; bank < 2; bank++) {
        g_string_append_printf(out, "%s{\"writes\":%" PRIu64 ",\"reset_pulses\":%" PRIu64 ",\"fields\":[",
            bank ? "," : "", s->engine153_config_writes[bank], s->engine153_reset_pulses[bank]);
        for (unsigned word = 0; word < 0x150 / 4; word++) {
            g_string_append_printf(out, "%s%u", word ? "," : "", s->engine153_config[bank][word]);
        }
        g_string_append(out, "]}");
    }
    g_string_append(out, "]}");
    return g_string_free(out, false);
}


void engine15e2_deferred_input_notify(NikonZ9State *s)
{
    unsigned b = s->engine15e2_active_bank;
    if (!engine15e2_deferred_armed(s, b) || s->engine15e2_deferred_failed) { return; }
    s->engine15e2_deferred_notifications++;
    if (!engine15e2_jpeg_source_ready(s, b)) { return; }
    if (!engine15e2_jpeg_pixels(s, b)) {
        /* Codec/capacity failure does not invent an original error cause.
         * Retain busy, report failure, and wait for explicit future modeling. */
        s->engine15e2_deferred_failed = true;
        fprintf(stderr, "Z9_15E2_DEFERRED_FAILED; no new output/completion\n");
        return;
    }
    engine15e2_jpeg_irq_update(s);
}


bool get_engine15e2_deferred_input_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->engine15e2_deferred_input_model; }


void set_engine15e2_deferred_input_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "engine15e2-deferred-input-model is immutable after realization"); return;
    }
    s->engine15e2_deferred_input_model = value;
}


char *get_engine15e2_deferred_input_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    unsigned b = s->engine15e2_active_bank;
    bool waiting = engine15e2_deferred_armed(s, b) && !engine15e2_jpeg_source_ready(s, b);
    return g_strdup_printf("{\"enabled\":%s,\"waiting_for_source\":%s,\"failed\":%s,"
        "\"waits\":%" PRIu64 ",\"producer_notifications\":%" PRIu64 ","
        "\"physical_timing_verified\":false,\"native_file_saved\":false,"
        "\"scope\":\"bounded immutable JPEG request; only actual matching owned RAM permits encoding; missing producer remains busy\"}",
        s->engine15e2_deferred_input_model ? "true" : "false", waiting ? "true" : "false",
        s->engine15e2_deferred_failed ? "true" : "false", s->engine15e2_deferred_waits,
        s->engine15e2_deferred_notifications);
}



bool get_engine15e2_preflight_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->engine15e2_preflight_model; }


void set_engine15e2_preflight_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "engine15e2-preflight-model is immutable after realization"); return;
    }
    s->engine15e2_preflight_model = value;
}


char *get_engine15e2_preflight_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"last_count_only\":%s,\"count_jobs\":%" PRIu64
        ",\"count_dma_bytes\":0,\"thumbnail_committed_generation\":%" PRIu64
        ",\"physical_counter_units_verified\":false,"
        "\"scope\":\"owned count/commit JPEG lifetime; count mode measures actual encoding without output DMA; original CPU thumbnail borders checked\"}",
        s->engine15e2_preflight_model ? "true" : "false", s->engine15e2_last_count_only ? "true" : "false",
        s->engine15e2_count_jobs, s->engine15e2_thumbnail_consumed);
}


bool get_engine15e2_result474_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->engine15e2_result474_model; }


void set_engine15e2_result474_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "model must be selected before realization"); return;
    }
    s->engine15e2_result474_model = value;
}


bool get_engine15e2_limit_disabled_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->engine15e2_limit_disabled_model; }


void set_engine15e2_limit_disabled_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "engine15e2-limit-disabled-model is immutable after realization"); return;
    }
    s->engine15e2_limit_disabled_model = value;
}


char *get_engine15e2_limit_disabled_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"jobs\":%" PRIu64
        ",\"temporary_codec_ceiling\":134217728,\"encoded_width\":%u,\"encoded_height\":%u,\"scale_shift\":%u,\"physical_algorithm_verified\":false,"
        "\"native_file_saved\":false,\"scope\":\"actual fresh owned small/mid RAM, original limit-disable mode2; only complete actual stream written after RAM/nonoverlap validation; temporary ceiling is not DMA allocation\"}",
        s->engine15e2_limit_disabled_model ? "true" : "false", s->engine15e2_limit_disabled_jobs,
        s->engine15e2_encoded_width, s->engine15e2_encoded_height, s->engine15e2_encoded_scale);
}


bool get_engine15e2_alternate_bank_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->engine15e2_alternate_bank_model; }


void set_engine15e2_alternate_bank_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "engine15e2-alternate-bank-model is immutable after realization"); return;
    }
    s->engine15e2_alternate_bank_model = value;
}


char *get_engine15e2_alternate_bank_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj); GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"enabled\":%s,\"active_bank\":%u,\"parallel_encoding_verified\":false,\"banks\":[",
        s->engine15e2_alternate_bank_model ? "true" : "false", s->engine15e2_active_bank);
    for (unsigned b = 0; b < 2; b++) {
        Ex7JPEGPort *p = &s->jpeg_ports[b];
        g_string_append_printf(out, "%s{\"bank\":%u,\"irq_intid\":%u,\"jobs\":%" PRIu64
            ",\"acks\":%" PRIu64 ",\"core_acks\":%" PRIu64 ",\"pending\":%u,\"core\":%u,\"result_valid\":%s,\"last_bytes\":%" PRIu64 "}",
            b ? "," : "", b, 121 + b, p->jobs, p->acks, p->core_acks, p->pending, p->core,
            p->result_valid ? "true" : "false", p->bytes);
    }
    g_string_append(out, "]}"); return g_string_free(out, false);
}


bool get_engine15e2_jpeg_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->engine15e2_jpeg_model;
}


void set_engine15e2_jpeg_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "engine15e2-jpeg-model is immutable after realization"); return;
    }
    s->engine15e2_jpeg_model = value;
}


char *get_engine15e2_jpeg_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"requested\":%s,\"result_valid\":%s,"
        "\"requests\":%" PRIu64 ",\"jobs\":%" PRIu64 ",\"bytes\":%" PRIu64
        ",\"input_bytes\":%" PRIu64 ",\"acks\":%" PRIu64 ",\"core_acks\":%" PRIu64
        ",\"consumed151job\":%" PRIu64 ",\"pending\":%u,\"core\":%u,"
        "\"output\":%" PRIu64 ",\"last_bytes\":%" PRIu64 ",\"capacity\":%" PRIu64
        ",\"y\":%" PRIu64 ",\"uv\":%" PRIu64 ",\"width\":%u,\"height\":%u,\"stride\":%u,"
        "\"input_chroma_divisor\":%u,\"physical_algorithm_verified\":false,\"scope\":\"actual generated151 RAM -> baseline libjpeg whole-stream; original cause subscriptions; 470=input lines and physical header/units/timing provisional; no file-save proof\"}",
        s->engine15e2_jpeg_model ? "true" : "false", s->engine15e2_jpeg_requested ? "true" : "false",
        s->engine15e2_jpeg_result_valid ? "true" : "false", s->engine15e2_jpeg_requests,
        s->engine15e2_jpeg_jobs, s->engine15e2_jpeg_bytes, s->engine15e2_jpeg_input_bytes,
        s->engine15e2_jpeg_acks, s->engine15e2_jpeg_core_acks, s->engine15e2_jpeg_consumed_job,
        s->engine15e2_jpeg_pending, s->engine15e2_jpeg_core, s->engine15e2_jpeg_output,
        s->engine15e2_jpeg_last_bytes, s->engine15e2_jpeg_capacity, s->engine15e2_jpeg_y,
        s->engine15e2_jpeg_uv, s->engine15e2_jpeg_width, s->engine15e2_jpeg_height, s->engine15e2_jpeg_stride,
        s->engine15e2_jpeg_chroma_divisor ? s->engine15e2_jpeg_chroma_divisor : 1);
}


bool get_engine15e2_config_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->engine15e2_config_model;
}


void set_engine15e2_config_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "engine15e2-config-model is immutable after realization"); return;
    }
    s->engine15e2_config_model = value;
}


char *get_engine15e2_config_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"enabled\":%s,\"jobs\":0,\"completion_events\":0,\"scope\":\"original configuration; immediate idle reset approximation; processing/results unsupported\",\"banks\":[",
        s->engine15e2_config_model ? "true" : "false");
    for (unsigned b = 0; b < 2; b++) {
        g_string_append_printf(out, "%s{\"writes\":%" PRIu64 ",\"idle_resets\":%" PRIu64 ",\"fields\":[",
            b ? "," : "", s->engine15e2_config_writes[b], s->engine15e2_idle_resets[b]);
        for (unsigned w = 0; w < 0x500 / 4; w++) {
            g_string_append_printf(out, "%s%u", w ? "," : "", s->engine15e2_config[b][w]);
        }
        g_string_append(out, "]}");
    }
    g_string_append(out, "]}"); return g_string_free(out, false);
}



bool get_engine151_average_result_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->engine151_average_result_model;
}


void set_engine151_average_result_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->engine150c_irq) {
        error_setg(errp, "engine151-average-result-model is immutable after realization"); return;
    }
    s->engine151_average_result_model = value;
}


char *get_engine151_average_result_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"valid\":%s,\"green_means\":[%u,%u],"
        "\"samples_per_lane\":%" PRIu64 ",\"cancelled_pixel_causes\":%" PRIu64
        ",\"physical_statistic_verified\":false,\"scope\":\"provisional cropped raw green-lane means, actual RAM; physical statistic/ROI/units unknown; reads only after pixel output and before reset\"}",
        s->engine151_average_result_model ? "true" : "false",
        s->engine151_average_valid ? "true" : "false",
        s->engine151_green_means[0], s->engine151_green_means[1],
        s->engine151_green_samples, s->engine151_capture_cancels);
}


/* Original program setter40e31464..31580 uploads descriptor+64's
 * counted words. Native393 retains14, not a physical64-word FIFO claim;
 * native394 appended successive14-word programs until the old cap failed.
 * Front reset rewinds a bounded replacement cursor while retaining the
 * previous core words. First new write replaces them only while stopped.
 * Words remain opaque: this does not interpret Nikon codec instructions. */
bool get_backend_program_epoch_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->backend_program_epoch_model; }

void set_backend_program_epoch_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp,"backend program epoch immutable after realization");return;
    }
    s->backend_program_epoch_model=value;s->backend_program_fresh=value;
}

char *get_backend_program_epoch_state(Object *obj, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"reset_epochs\":%" PRIu64 ",\"uploads\":%" PRIu64
        ",\"uploaded_words\":%" PRIu64 ",\"latches\":%" PRIu64 ",\"cursor\":%u,"
        "\"retained_words\":%u,\"replacement_armed\":%s,\"dirty\":%s,"
        "\"program_execution_verified\":false,\"scope\":\"bounded opaque program retention and reset/replacement epochs; not physical FIFO size or Nikon codec execution\"}",
        s->backend_program_epoch_model ? "true" : "false",s->backend_program_reset_epochs,
        s->backend_program_uploads,s->backend_program_words,s->backend_program_latches,
        s->backend_program_cursor,s->engine152c_fifo_words,s->backend_program_fresh ? "true" : "false",
        s->backend_program_dirty ? "true" : "false");
}


bool get_engine152c_stream_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->engine152c_stream_model; }

bool get_engine152c_stream_copy_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->engine152c_stream_copy_model; }

void set_engine152c_stream_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp,"stream receiver immutable after realization");return;
    }
    s->engine152c_stream_model=value;
}

void set_engine152c_stream_copy_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp,"stream byte transport immutable after realization");return;
    }
    s->engine152c_stream_copy_model=value;
}

char *get_engine152c_stream_state(Object *obj, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    GString *out=g_string_new(NULL);
    g_string_append_printf(out,"{\"enabled\":%s,\"byte_transport_enabled\":%s,\"requested\":%s,"
        "\"requests\":%" PRIu64 ",\"cancels\":%" PRIu64 ",\"jobs\":%" PRIu64 ","
        "\"bytes\":%" PRIu64 ",\"acks\":%" PRIu64 ",\"rejects\":%" PRIu64 ",\"pending\":%u,"
        "\"row\":%u,\"capacity\":%u,\"width_field\":%u,\"height_field\":%u,"
        "\"output_valid\":%u,\"input_valid\":%u,\"last_input\":%" PRIu64 ",\"outputs\":[",
        s->engine152c_stream_model ? "true" : "false",s->engine152c_stream_copy_model ? "true" : "false",
        s->engine152c_stream_requested ? "true" : "false",s->engine152c_stream_requests,
        s->engine152c_stream_cancels,s->engine152c_stream_jobs,s->engine152c_stream_bytes,
        s->engine152c_stream_acks,s->engine152c_stream_rejects,s->engine152c_stream_pending,
        s->engine152c_stream_row,s->engine152c_stream_capacity,s->engine152c_stream_width,
        s->engine152c_stream_height,s->engine152c_stream_outputs_valid,s->engine152c_stream_inputs_valid,
        s->engine152c_stream_last_input);
    for (unsigned j=0;j<4;j++) { g_string_append_printf(out,"%s%" PRIu64,j ? "," : "",s->engine152c_stream_outputs[j]); }
    g_string_append(out,"],\"codec_verified\":false,\"dimensions_are_pixels_verified\":false,"
        "\"scope\":\"native receiver before supplier, latched bounded output ring; opt-in opaque actual-RAM byte transport, no Nikon compression or host supplied completion\"}");
    return g_string_free(out,false);
}


bool get_engine152c_request_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->engine152c_request_model;
}


void set_engine152c_request_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "engine152c-request-model is immutable after realization"); return;
    }
    s->engine152c_request_model = value;
}


char *get_engine152c_request_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"pending\":%s,\"requests\":%" PRIu64
        ",\"cancellations\":%" PRIu64 ",\"jobs\":0,\"pixel_bytes\":0,\"completion_events\":0,"
        "\"input\":%" PRIu64 ",\"output\":%" PRIu64 ",\"capacity\":%u,"
        "\"width\":%u,\"height\":%u,\"pitch\":%u,\"codec\":%u,"
        "\"physical_protocol_verified\":false,\"input_role_verified\":false,"
        "\"scope\":\"original receiver request only; waiting for actual supplier, codec/results/IRQ unsupported\"}",
        s->engine152c_request_model ? "true" : "false",
        s->engine152c_request_pending ? "true" : "false", s->engine152c_requests,
        s->engine152c_request_cancellations, s->engine152c_request_in, s->engine152c_request_out,
        s->engine152c_request_capacity, s->engine152c_request_width, s->engine152c_request_height,
        s->engine152c_request_pitch, s->engine152c_request_codec);
}


bool get_engine152c_config_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->engine152c_config_model;
}


void set_engine152c_config_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "engine152c-config-model is immutable after realization"); return;
    }
    s->engine152c_config_model = value;
}


char *get_engine152c_config_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"enabled\":%s,\"jobs\":0,\"pixel_bytes\":0,"
        "\"completion_events\":0,\"empty_resets\":%" PRIu64 ",\"fifo_words\":%u,"
        "\"scope\":\"original sparse152c/15ac inputs, empty reset and enable fields; bounded64-word configuration FIFO hypothesis; data start/results unsupported\",\"banks\":[",
        s->engine152c_config_model ? "true" : "false", s->engine152c_empty_resets,
        s->engine152c_fifo_words);
    for (unsigned b = 0; b < 2; b++) {
        g_string_append_printf(out, "%s{\"writes\":%" PRIu64 ",\"fields\":[", b ? "," : "", s->engine152c_writes[b]);
        for (unsigned i = 0; i < 0x600 / 4; i++) {
            g_string_append_printf(out, "%s%u", i ? "," : "", s->engine152c_config[b][i]);
        }
        g_string_append(out, "]}");
    }
    g_string_append(out, "],\"fifo\":[");
    for (unsigned i = 0; i < s->engine152c_fifo_words; i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", s->engine152c_fifo[i]);
    }
    g_string_append(out, "]}"); return g_string_free(out, false);
}


bool get_engine1544_neutral_copy_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->engine1544_neutral_copy_model; }


void set_engine1544_neutral_copy_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "engine1544-neutral-copy-model is immutable after realization"); return;
    }
    s->engine1544_neutral_copy_model = value;
}


char *get_engine1544_neutral_copy_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"jobs\":%" PRIu64 ",\"bytes\":%" PRIu64
        ",\"source\":%" PRIu64 ",\"target\":%" PRIu64 ",\"fnv64\":%" PRIu64
        ",\"readback_fnv64\":%" PRIu64 ",\"nonzero_input_bytes\":%" PRIu64
        ",\"acks\":%" PRIu64 ",\"pending\":%u,\"irq_intid\":253,\"completion_events\":%" PRIu64
        ",\"source_producer_verified\":false,\"physical_algorithm_verified\":false,"
        "\"native_nef_saved\":false,\"scope\":\"actual small RAM copy, same format2 and disabled filters/unity gains; auxiliary source image and output allocation ownership unverified\"}",
        s->engine1544_neutral_copy_model ? "true" : "false", s->engine1544_copy_jobs,
        s->engine1544_copy_bytes, s->engine1544_copy_source, s->engine1544_copy_target,
        s->engine1544_copy_hash, s->engine1544_copy_readback, s->engine1544_copy_nonzero,
        s->engine1544_copy_acks, s->engine1544_copy_pending, s->engine1544_copy_jobs);
}


bool get_engine1544_config_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->engine1544_config_model; }


void set_engine1544_config_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "engine1544-config-model is immutable after realization"); return;
    }
    s->engine1544_config_model = value;
}


char *get_engine1544_config_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"enabled\":%s,\"writes\":%" PRIu64 ",\"empty_resets\":%" PRIu64
        ",\"empty_w1cs\":%" PRIu64 ",\"jobs\":0,\"pixel_bytes\":0,\"completion_events\":0,"
        "\"physical_protocol_verified\":false,\"fields\":[", s->engine1544_config_model ? "true" : "false",
        s->engine1544_writes, s->engine1544_empty_resets, s->engine1544_empty_w1cs);
    for (unsigned i = 0; i < ARRAY_SIZE(s->engine1544_config); i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", s->engine1544_config[i]);
    }
    g_string_append(out, "],\"scope\":\"original sparse1544 parameters/gates; optional data/cause owner is engine1544-neutral-copy-state\"}");
    return g_string_free(out, false);
}


bool get_engine1540_alternate_bank_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->engine1540_alternate_bank_model; }


void set_engine1540_alternate_bank_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "engine1540-alternate-bank-model is immutable after realization"); return;
    }
    s->engine1540_alternate_bank_model = value;
}


char *get_engine1540_alternate_bank_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"enabled\":%s,\"physical_algorithm_verified\":false,\"banks\":[",
        s->engine1540_alternate_bank_model ? "true" : "false");
    for (unsigned bank = 0; bank < 2; bank++) {
        Ex7RawTransport *p = &s->raw_transport[bank];
        g_string_append_printf(out, "%s{\"bank\":%u,\"irq_intid\":%u,\"jobs\":%" PRIu64
            ",\"bytes\":%" PRIu64 ",\"frame\":%" PRIu64 ",\"acks\":%" PRIu64
            ",\"pending\":%u,\"source\":%" PRIu64 ",\"target\":%" PRIu64
            ",\"fnv64\":%" PRIu64 ",\"readback_fnv64\":%" PRIu64
            ",\"last_result_bytes\":%u,\"parameter_writes\":%" PRIu64
            ",\"descriptor_writes\":%" PRIu64 "}",
            bank ? "," : "", bank, 0x130 + bank, p->frame_jobs, p->frame_bytes,
            p->last_conversion ? 0 : p->frame_frame, p->frame_acks, p->frame_pending, p->frame_source, p->frame_target,
            p->frame_hash, p->frame_readback, p->frame_result_bytes, p->parameter_writes, p->descriptor_writes);
    }
    g_string_append(out, "]}"); return g_string_free(out, false);
}


bool engine1540_descriptor_write(NikonZ9State *s, hwaddr addr, uint64_t value, unsigned size)
{
    unsigned i, bank; uint32_t mask;
    if (!engine1540_descriptor_address(s, addr, &i, &mask, &bank)) { return false; }
    if (s->raw_transport[bank].frame_pending || s->engine1540_waiting[bank]) { unknown_access(s, addr, value, size, true); return true; }
    /* The two original setters generate selector values 0, 2 or 3 only. */
    if (size != 4 || !mask || (value & ~(uint64_t)mask) || ((i == 0 || i == 5) && value == 1)) {
        unknown_access(s, addr, value, size, true); return true;
    }
    s->raw_transport[bank].descriptors[i] = value; s->raw_transport[bank].descriptor_writes++;
    fprintf(stderr, "Z9_1540_DESCRIPTOR offset=%x value=%" PRIx64 "; parameters only, no processing\n", (unsigned)(addr & 0xffff), value);
    return true;
}


bool get_engine1540_descriptors_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->engine1540_descriptors_model; }


void set_engine1540_descriptors_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "engine1540-descriptors-model is immutable after realization"); return;
    }
    s->engine1540_descriptors_model = value;
}


char *get_engine1540_descriptors_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj); GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"enabled\":%s,\"writes\":%" PRIu64 ",\"jobs\":0,\"pixel_bytes\":0,\"completion_events\":0,\"physical_protocol_verified\":false,\"fields\":[",
        s->engine1540_descriptors_model ? "true" : "false", s->raw_transport[1].descriptor_writes);
    for (unsigned i = 0; i < ARRAY_SIZE(s->raw_transport[1].descriptors); i++) {
        g_string_append_printf(out, "%s%u", i ? "," : "", s->raw_transport[1].descriptors[i]);
    }
    g_string_append(out, "],\"first_offset\":420,\"scope\":\"two original1540 routing descriptors only; main parameters/LUT/data/results/IRQ unsupported\"}");
    return g_string_free(out, false);
}


bool get_engine1540_parameters_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->engine1540_parameters_model; }


void set_engine1540_parameters_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "engine1540-parameters-model is immutable after realization"); return;
    }
    s->engine1540_parameters_model = value;
}


char *get_engine1540_parameters_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj); GString *out = g_string_new(NULL);
    g_string_append_printf(out, "{\"enabled\":%s,\"writes\":%" PRIu64 ",\"jobs\":0,\"pixel_bytes\":0,\"completion_events\":0,\"physical_protocol_verified\":false,\"fields\":[",
        s->engine1540_parameters_model ? "true" : "false", s->raw_transport[1].parameter_writes);
    for (unsigned i = 0; i < ARRAY_SIZE(s->raw_transport[1].parameters); i++) {
        uint32_t v = i == 0x44 / 4 ? s->engine_pair_init[1][2] : s->raw_transport[1].parameters[i];
        g_string_append_printf(out, "%s%u", i ? "," : "", v);
    }
    g_string_append(out, "],\"covered_offsets\":[64,68,72,76,80,84,88,92,96,100,104,108,112,116,120,124,128,132,136,140,144,148,152,156,160,164,168,172,176,180,184,188,192,196,200,204,208,212,216,220,224,228,232,236,240,244,248,252,256,260,264,268,272,276,280,284,288,292,296,300,304,308,312,316,320,324,328,332,336,340,344,348,352,356,360,364,368,372,376,380,384,388,392,396,400,416,472,476,512,516,520,524,528,532,536,540,544,548,552,556,560,564,568,572,576,580,584,588,592,596,600,604,608,612,616,620,624,628,632,636,640,644,648,652,656,660,664,668,672,676,680,684,688,692,696,700,704,708,712,716,720,724,728,732,736,740,744,748,752,756,760,764,768,772,776,780,784,788,792,796,800,804,808,812,816,820,824,828,832,836,840,844,848,852,856,860,864,868,872,876,880,884,888,892,896,900,904,908,912,916,920,924,928,932,936,940,944,948,952,956,960,964,968,972,976,980,984,988,992,996,1000,1004,1008,1012,1016,1020,1024,1028,1032,1056,1060,1064],\"scope\":\"original1540 sparse parameters/LUT with shared legacy44 shadow; descriptor fields separate; data/results/IRQ unsupported\"}");
    return g_string_free(out, false);
}


char *get_engine1540_reencode_state(Object *obj, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"jobs\":[%"PRIu64",%"PRIu64"],\"input_hash\":[%"PRIu64",%"PRIu64"],"
        "\"reprogram_fields\":[%u,%u],\"scope\":\"complete new codec descriptor from unchanged owned RAW; never a new capture\"}",
        s->raw_transport[0].reencode_jobs,s->raw_transport[1].reencode_jobs,
        s->raw_transport[0].frame_input_hash,s->raw_transport[1].frame_input_hash,
        s->raw_transport[0].reprogram_fields,s->raw_transport[1].reprogram_fields);
}


char *get_engine1540_conversion_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *out = g_string_new("{\"banks\":[");
    for (unsigned b = 0; b < 2; b++) {
        Ex7RawTransport *t = &s->raw_transport[b];
        g_string_append_printf(out, "%s{\"jobs\":%" PRIu64 ",\"bytes\":%" PRIu64
            ",\"last_conversion\":%s,\"last_consumed_151_frame\":%" PRIu64 "}",
            b ? "," : "", t->conversion_jobs, t->conversion_bytes,
            t->last_conversion ? "true" : "false", t->frame_frame);
    }
    g_string_append(out, "],\"scope\":\"same-format packed14 RAM copy; not a new capture, codec or NEF acceptance\"}");
    return g_string_free(out, false);
}


char *get_engine1540_wait_state(Object *obj, Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);GString *out=g_string_new("{\"banks\":[");
    for (unsigned b=0;b<2;b++) {
        g_string_append_printf(out,"%s{\"waiting\":%s,\"failed\":%s,\"after_frame\":%" PRIu64
            ",\"requests\":%" PRIu64 ",\"completions\":%" PRIu64 ",\"cancels\":%" PRIu64 "}",
            b?",":"",s->engine1540_waiting[b]?"true":"false",s->engine1540_wait_failed[b]?"true":"false",
            s->engine1540_wait_after[b],s->engine1540_wait_requests[b],s->engine1540_wait_completions[b],s->engine1540_wait_cancels[b]);
    }
    g_string_append(out,"],\"physical_timing_verified\":false}");return g_string_free(out,false);
}


bool get_engine1540_lossless14(Object *obj,Error **errp)
{ return NIKON_Z9_LAB(obj)->engine1540_lossless14_model; }

void set_engine1540_lossless14(Object *obj,bool value,Error **errp)
{
    NikonZ9State *s=NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp,"choose F0 entropy coding before realization");return;
    }
    s->engine1540_lossless14_model=value;
}


bool get_engine1540_frame_pass_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->engine1540_frame_pass_model; }


void set_engine1540_frame_pass_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "engine1540-frame-pass-model is immutable after realization"); return;
    }
    s->engine1540_frame_pass_model = value;
}


char *get_engine1540_frame_pass_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"jobs\":%" PRIu64 ",\"bytes\":%" PRIu64
        ",\"source\":%" PRIu64 ",\"target\":%" PRIu64 ",\"frame\":%" PRIu64
        ",\"fnv64\":%" PRIu64 ",\"readback_fnv64\":%" PRIu64 ",\"acks\":%" PRIu64
        ",\"pending\":%u,\"irq_intid\":305,\"completion_events\":%" PRIu64
        ",\"results\":[0,%u,0],\"last_result_bytes\":%u,\"physical_algorithm_verified\":false,\"native_nef_saved\":false,"
        "\"encoding\":\"%s\",\"scope\":\"actual RAM output; frame0 denotes identity conversion, not capture; optional F0 is not original Nikon codec\"}",
        s->engine1540_frame_pass_model ? "true" : "false", s->raw_transport[1].frame_jobs, s->raw_transport[1].frame_bytes,
        s->raw_transport[1].frame_source, s->raw_transport[1].frame_target,
        s->raw_transport[1].last_conversion ? 0 : s->raw_transport[1].frame_frame,
        s->raw_transport[1].frame_hash, s->raw_transport[1].frame_readback, s->raw_transport[1].frame_acks,
        s->raw_transport[1].frame_pending, s->raw_transport[1].frame_jobs,
        s->raw_transport[1].frame_result_bytes, s->raw_transport[1].frame_result_bytes,
        s->raw_transport[1].last_conversion ? "packed14-identity-conversion" :
        s->engine1540_lossless14_model ? "nikon-f0-lossless14" : "packed14-transport");
}


bool get_engine1540_control_model(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->engine1540_control_model; }


void set_engine1540_control_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "engine1540-control-model is immutable after realization"); return;
    }
    s->engine1540_control_model = value;
}


char *get_engine1540_control_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"interface\":%u,\"subscription\":%u,\"pending\":%u,\"writes\":%" PRIu64
        ",\"empty_w1cs\":%" PRIu64 ",\"jobs\":0,\"pixel_bytes\":0,\"completion_events\":0,\"physical_protocol_verified\":false,"
        "\"scope\":\"original1540 command14 (role unverified), subscription and cause/W1C; data producer accounted separately\"}",
        s->engine1540_control_model ? "true" : "false", s->raw_transport[1].iface, s->raw_transport[1].subscription,
        s->raw_transport[1].frame_pending, s->raw_transport[1].control_writes, s->raw_transport[1].empty_w1cs);
}
