// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


/* Functional interpretation of ZR 4024b3b0..4024b648's four Q11 affine
 * branches, not silicon scaler/filter timing. The 11-word command supplies
 * output/source extents and signed coordinate increments. Pixel work reuses
 * the shared RAM aperture, color LUTs and packed YYUV + alpha helpers.
 * Output origins must be zero; source crops use the original 4c3/4c4 bounds.
 * Only orthogonal transforms are supported; all spans/geometry
 * are checked before any target byte changes. No built-in picture or glyphs.
 */
bool zr_secondary_resample(NikonZ9State *s)
{
    Z9Graphics *g = &s->graphics;
    uint32_t *v = g->geometry2;
    unsigned width = (v[1] & 0xffff) + 1, height = (v[1] >> 16) + 1;
    unsigned sw = (v[3] & 0xffff) + 1, sh = (v[3] >> 16) + 1;
    unsigned pitch = g->config48[0x21] >> 16;
    unsigned sp = g->config48[0x4b3] & 0xffff;
    unsigned rows = g->config48[0x4b3] >> 16;
    unsigned cx = g->config48[0x4c3] >> 16;
    unsigned cy = g->config48[0x4c3] & 0xffff;
    int32_t b = v[4], a = v[5], ox = v[6];
    int32_t oy = v[7], d = v[8], c = v[9];
    uint64_t src, color, alpha;
    uint64_t sb = (uint64_t)(cy + sh - 1) * sp * 4 + (cx + sw) * 4;
    uint64_t cb = (uint64_t)(height - 1) * pitch * 2 + width * 2;
    uint64_t ab = (uint64_t)(height - 1) * pitch + width;
    if (!s->zr_secondary_resample_model || !s->graphics_image_model ||
        !object_dynamic_cast(OBJECT(s), MACHINE_TYPE_NAME("nikon-zr-lab")) ||
        g->geometry2_received != 10 || v[0] || v[2] ||
        !width || width > 8192 || !height || height > 8192 ||
        !sw || sw > 8192 || !sh || sh > 8192 || (width & 1) || (pitch & 1) ||
        cx + sw > sp || cy + sh > rows || pitch < width ||
        g->regs2[4] != v[1] || g->config48[0x4b4] != 3 ||
        g->config48[0x4c4] != ((cx + sw - 1) << 16 | (cy + sh - 1)) ||
        (g->config48[0x21] & 0xffff) != 0x72 ||
        g->config48[0x2a] != g->config48[0x2b] ||
        !g->yuv_forward_valid || g->config48[0x900] != 0x4e4e0002 ||
        !graphics_color_ready(g) || g->image_pending || g->path_pending ||
        g->clear_phase || g->header || g->fault || g->ring_pending || g->ring_fault ||
        !((a && d && !b && !c) || (b && c && !a && !d)) ||
        llabs((int64_t)a) > 65536 || llabs((int64_t)b) > 65536 ||
        llabs((int64_t)c) > 65536 || llabs((int64_t)d) > 65536 ||
        sb > 64 * MiB || cb > 64 * MiB || ab > 32 * MiB ||
        !graphics_dma_address(s, g->config48[0x4b2], sb, &src) ||
        !graphics_dma_address(s, g->config48[0x20], cb, &color) ||
        !graphics_dma_address(s, g->config48[0x2a], ab, &alpha) ||
        graphics_spans_overlap(src, sb, color, cb) ||
        graphics_spans_overlap(src, sb, alpha, ab) ||
        graphics_spans_overlap(color, cb, alpha, ab)) {
        return false;
    }
    /* Affine extrema occur at the four corners. A one-texel edge margin
     * accounts for the native -step endpoint; samples clamp at the edge.
     * Rounded sample/filter precision remains a functional assumption. */
    for (unsigned yy = 0; yy < 2; yy++) {
        for (unsigned xx = 0; xx < 2; xx++) {
            int64_t x = xx ? width - 1 : 0, y = yy ? height - 1 : 0;
            int64_t sx = ox + x * a + y * b, sy = oy + x * c + y * d;
            if (sx < -2048 || sx >= (int64_t)sw * 2048 ||
                sy < -2048 || sy >= (int64_t)sh * 2048) {
                return false;
            }
        }
    }
    g_autofree uint8_t *input = g_try_malloc(sb);
    g_autofree uint8_t *output = g_try_malloc(cb);
    g_autofree uint8_t *coverage = g_try_malloc(ab);
    if (!input || !output || !coverage) {
        return false;
    }
    cpu_physical_memory_read(src, input, sb);
    cpu_physical_memory_read(color, output, cb);
    cpu_physical_memory_read(alpha, coverage, ab);
    Z9ImageInput in = {.bytes = input + ((uint64_t)cy * sp + cx) * 4,
                       .width = sw, .height = sh,
                       .stride = sp * 4, .filter = g->config48[0x4b7] == 1};
    if (g->config48[0x4b7] > 1) {
        return false;
    }
    for (unsigned y = 0; y < height; y++) {
        for (unsigned x = 0; x < width; x += 2) {
            uint8_t rgba[2][4];
            for (unsigned p = 0; p < 2; p++) {
                double sx = (ox + (int64_t)(x + p) * a + (int64_t)y * b) / 2048.0;
                double sy = (oy + (int64_t)(x + p) * c + (int64_t)y * d) / 2048.0;
                sx = CLAMP(sx, 0, sw - 0.000001);
                sy = CLAMP(sy, 0, sh - 0.000001);
                graphics_image_sample(g, &in, sx, sy, rgba[p]);
                coverage[(uint64_t)y * pitch + x + p] = rgba[p][3];
            }
            graphics_yuv_encode(g, rgba, output + (uint64_t)y * pitch * 2 + x * 2);
        }
    }
    cpu_physical_memory_write(color, output, cb);
    cpu_physical_memory_write(alpha, coverage, ab);
    g->zr_secondary_jobs++;
    g->zr_secondary_pixels += (uint64_t)width * height;
    g->zr_secondary_source = src;
    g->zr_secondary_color = color;
    g->zr_secondary_alpha = alpha;
    g->zr_secondary_width = width;
    g->zr_secondary_height = height;
    fprintf(stderr, "ZR_SECONDARY_RESAMPLE source=%" PRIx64 " color=%" PRIx64
            " alpha=%" PRIx64 " width=%u height=%u; actual RAM pixels committed\n",
            src, color, alpha, width, height);
    return true;
}


uint32_t zr_dsi_phy_status(NikonZ9State *s)
{
    if (!(s->zr_display_output_config[0xa0 / 4] & 1)) {
        return 0;
    }
    if (s->zr_dsi_ulps == 5) {
        return 1; /* functional ULPS: lock only, no stop/ULPS-active bits */
    }
    uint32_t status = 0xd; /* lock, clock stop, clock ULPS inactive */
    static const uint32_t lane_idle[] = {0x30, 0x180, 0x600, 0x1800};
    unsigned lanes = 1 + (s->zr_display_output_config[0xa4 / 4] & 3);
    for (unsigned i = 0; i < lanes; i++) {
        status |= lane_idle[i];
    }
    if (s->zr_display_output_config[0x94 / 4] & 1) {
        status &= ~4u; /* requested high-speed clock */
    }
    return status;
}


bool zr_dsi_write(NikonZ9State *s, hwaddr addr, uint64_t value, unsigned size)
{
    if (!zr_dsi_enabled(s) || size != 4) {
        return false;
    }
    if (addr == 0x1548d004) {
        if (value > 1) {
            return false;
        }
        s->zr_display_output_config[4 / 4] = value;
        if (!value) {
            s->zr_dsi_payload_bytes = 0;
            s->zr_dsi_error_status = 0;
            s->zr_display_output_config[0x6c / 4] = 0;
            s->zr_display_output_config[0x70 / 4] = 0;
        }
        return true; /* controller reset cancels unsent bytes, no completion */
    }
    if (addr == 0x1548d0a8) {
        if (value != 0 && value != 5 && value != 0xf) {
            return false;
        }
        s->zr_dsi_ulps = value;
        return true;
    }
    if (addr != 0x1548d070 && addr != 0x1548d06c) {
        return false;
    }
    if (!(s->zr_display_output_config[4 / 4] & 1) ||
        !(s->zr_display_output_config[0xa0 / 4] & 1) || s->zr_dsi_ulps == 5) {
        return false;
    }
    if (addr == 0x1548d070) {
        if (s->zr_dsi_payload_bytes + 4 > sizeof(s->zr_dsi_payload)) {
            return false;
        }
        stl_le_p(s->zr_dsi_payload + s->zr_dsi_payload_bytes, value);
        s->zr_dsi_payload_bytes += 4;
        s->zr_display_output_config[0x70 / 4] = value;
        return true;
    }
    if (value & ~UINT64_C(0xffffff)) {
        return false;
    }
    unsigned type = value & 0x3f, count;
    if (type == 0x29 || type == 0x39) {
        count = value >> 8;
        if (!count || count > sizeof(s->zr_dsi_payload) ||
            s->zr_dsi_payload_bytes > ((count + 3) & ~3u)) {
            return false;
        }
        if (s->zr_dsi_payload_bytes < ((count + 3) & ~3u)) {
            s->zr_dsi_error_status |= 1u << 10; /* GPTXE */
            s->zr_dsi_underflows++;
            s->zr_dsi_bad_header = value;
            s->zr_dsi_bad_bytes = s->zr_dsi_payload_bytes;
            s->zr_dsi_missing_bytes = count - s->zr_dsi_payload_bytes;
            s->zr_display_output_config[0x6c / 4] = value;
            fprintf(stderr, "ZR_DSI_UNDERFLOW number=%" PRIu64
                    " header=%06x staged=%u expected=%u payload=",
                    s->zr_dsi_underflows, (unsigned)value,
                    s->zr_dsi_payload_bytes, count);
            for (unsigned i = 0; i < s->zr_dsi_payload_bytes; i++) {
                fprintf(stderr, "%02x", s->zr_dsi_payload[i]);
            }
            fprintf(stderr, "; GPTXE, corrupted packet discarded, no panel effect\n");
            s->zr_dsi_payload_bytes = 0;
            return true;
        }
        memcpy(s->zr_dsi_last_payload, s->zr_dsi_payload, count);
    } else if (type == 5 || type == 0x15) {
        if (s->zr_dsi_payload_bytes) {
            return false;
        }
        count = type == 5 ? 1 : 2;
        s->zr_dsi_last_payload[0] = value >> 8;
        s->zr_dsi_last_payload[1] = value >> 16;
    } else {
        return false; /* reads/BTA/other packet types remain strict */
    }
    s->zr_dsi_last_header = value;
    s->zr_dsi_last_bytes = count;
    s->zr_dsi_payload_bytes = 0;
    s->zr_dsi_packets++;
    s->zr_dsi_bytes += count;
    s->zr_display_output_config[0x6c / 4] = value;
    if (type == 5 || type == 0x15 || type == 0x39) {
        switch (s->zr_dsi_last_payload[0]) {
        case 0x10: s->zr_dsi_sleep_out = false; break;
        case 0x11: s->zr_dsi_sleep_out = true; break;
        case 0x28: s->zr_dsi_display_on = false; break;
        case 0x29: s->zr_dsi_display_on = true; break;
        default: break;
        }
    }
    fprintf(stderr, "ZR_DSI_PACKET number=%" PRIu64 " header=%06x bytes=%u payload=",
            s->zr_dsi_packets, s->zr_dsi_last_header, count);
    for (unsigned i = 0; i < count; i++) {
        fprintf(stderr, "%02x", s->zr_dsi_last_payload[i]);
    }
    fprintf(stderr, "; functional transmitter, no frame/IRQ\n");
    return true;
}


bool zr_lcd_control_enabled(NikonZ9State *s)
{
    return s->zr_lcd_control_fixture && s->bootstrap_fixtures &&
           s->i2c_fixture &&
           object_dynamic_cast(OBJECT(s), MACHINE_TYPE_NAME("nikon-zr-lab"));
}


/* ZR native 402e3140 sends LCD control through bus index0. Runtime
 * 40eb11a0 and descriptor a02814bb0 identify I2C0, address11. Supply
 * an explicit write-only laboratory slave: monitor ACK or consume the
 * actual bounded bytes then COMP. It has no guessed register map,
 * read response, panel identity or pixel effect. Existing GIC/W1C code
 * delivers the real driver callback; no software flag is written here. */
bool zr_lcd_control_transfer(NikonZ9State *s, unsigned ch)
{
    uint32_t *r = s->i2c[ch];
    unsigned n = s->i2c_tx_count[ch];
    if (r[0] & 1) {
        return false; /* no hardware-derived read response */
    }
    if ((r[0] & 0x20) && !n) {
        s->i2c_monitor[ch] = true;
        s->zr_lcd_control_monitors++;
        r[4] |= 0x10;
        fprintf(stderr, "ZR_LCD_CONTROL monitor ACK ch=0 addr=11; explicit lab peer\n");
        return true;
    }
    if (!n || n > sizeof(s->zr_lcd_control_last_payload)) {
        return false;
    }
    memcpy(s->zr_lcd_control_last_payload, s->i2c_tx[ch], n);
    s->zr_lcd_control_last_bytes = n;
    s->zr_lcd_control_writes++;
    s->i2c_tx_count[ch] = 0;
    r[5] = 0;
    r[4] |= 1;
    fprintf(stderr, "ZR_LCD_CONTROL write=%" PRIu64 " bytes=%u payload=",
            s->zr_lcd_control_writes, n);
    for (unsigned i = 0; i < n; i++) {
        fprintf(stderr, "%02x", s->zr_lcd_control_last_payload[i]);
    }
    fprintf(stderr, "; bounded write ACK, no pixels\n");
    return true;
}


/* ZR C1.11 40e8f97c configuration and 40e9109c sample consumer.
 * Explicit, unidentified stationary diagnostic peer at ch3/address68.
 * Register76 selects the three banks actually used by captured item18;
 * bank0 register1f returns six signed LE16 bytes. Native scale is 1/16384.
 * No chip identity, self-test, sample clock, GPIO or physical calibration
 * is claimed. Unprovided reads/configuration fail before FIFO completion.
 */
bool zr_orientation_enabled(NikonZ9State *s)
{
    return s->zr_orientation_fixture && s->bootstrap_fixtures &&
           s->i2c_fixture &&
           object_dynamic_cast(OBJECT(s), MACHINE_TYPE_NAME("nikon-zr-lab"));
}


bool zr_orientation_config_byte(unsigned bank, unsigned reg)
{
    switch (bank) {
    case 0:
        return reg == 0x11 || reg == 0x13 || reg == 0x4c ||
               reg == 0x4e || (reg >= 0x50 && reg <= 0x53);
    case 1:
        return reg == 0x7a || reg == 0x7c;
    case 2:
        return reg >= 3 && reg <= 5;
    default:
        return false;
    }
}


bool zr_orientation_transfer(NikonZ9State *s, unsigned ch)
{
    const uint8_t *stationary = zr_orientation_sample(s);
    uint32_t *r = s->i2c[ch];
    unsigned bank = s->zr_orientation_bank;
    if ((r[0] & 0x21) == 0x20 && !s->i2c_tx_count[ch]) {
        s->i2c_monitor[ch] = true;
        s->zr_orientation_monitors++;
        r[4] |= 0x10;
        return true;
    }
    if (r[0] & 1) {
        unsigned n = r[5], start = s->zr_orientation_pointer;
        if (!n || n > 16 || start + n > 0x80 || s->i2c_rx_count[ch]) {
            return false;
        }
        bool sample = bank == 0 && start == 0x1f && n == 6;
        for (unsigned i = start; !sample && i < start + n; i++) {
            if (!(s->zr_orientation_written[bank][i / 64] &
                  (UINT64_C(1) << (i % 64)))) {
                return false;
            }
        }
        for (unsigned i = 0; i < n; i++) {
            s->i2c_rx[ch][i] = sample ? stationary[i] :
                                       s->zr_orientation_regs[bank][start + i];
        }
        s->i2c_rx_count[ch] = n;
        s->i2c_rx_head[ch] = 0;
        s->zr_orientation_pointer += n;
        s->zr_orientation_reads++;
        s->zr_orientation_samples += sample;
        r[5] = 0;
    } else {
        unsigned n = s->i2c_tx_count[ch];
        if (!n || s->i2c_tx[ch][0] >= 0x80) {
            return false;
        }
        unsigned start = s->i2c_tx[ch][0];
        if (start + n - 1 > 0x80) {
            return false;
        }
        if (n > 1 && start == 0x76) {
            if (n != 2 || s->i2c_tx[ch][1] > 2) {
                return false;
            }
            s->zr_orientation_bank = s->i2c_tx[ch][1];
        } else {
            for (unsigned i = 1; i < n; i++) {
                if (!zr_orientation_config_byte(bank, start + i - 1)) {
                    return false;
                }
            }
            for (unsigned i = 1; i < n; i++) {
                unsigned reg = start + i - 1;
                s->zr_orientation_regs[bank][reg] = s->i2c_tx[ch][i];
                s->zr_orientation_written[bank][reg / 64] |=
                    UINT64_C(1) << (reg % 64);
            }
        }
        s->zr_orientation_pointer = start + n - 1;
        s->zr_orientation_writes++;
        if (n > 1) {
            fprintf(stderr, "ZR_ORIENTATION bank=%u reg=%02x payload=", bank, start);
            for (unsigned i = 1; i < n; i++) {
                fprintf(stderr, "%02x", s->i2c_tx[ch][i]);
            }
            fprintf(stderr, "; diagnostic configuration retained\n");
        }
        s->i2c_tx_count[ch] = 0;
    }
    r[4] |= 1;
    return true;
}


/* ZR 40e1ff78 reads/W1C bank1 and passes event41110002. Original
 * 40eb83cc accumulates payload+c bits5/6. This explicit external input
 * models that notification path only; active bit1 is a lab gate, not a
 * measured sensor relationship. The opt-in is rejected on Z9. */
void zr_primary_bank1_irq_update(NikonZ9State *s)
{
    if (s->zr_primary_bank1_model && s->zr_primary_bank1_irq) {
        qemu_set_irq(s->zr_primary_bank1_irq,
                     !!(s->zr_primary_bank1_pending & s->engine_150c_init[0x248 / 4]));
    }
}


bool zr_primary_bank1_read(NikonZ9State *s, hwaddr addr, unsigned size, uint64_t *value)
{
    if (!s->zr_primary_bank1_model || size != 4) {
        return false;
    }
    switch (addr) {
    case 0x150c024c:
        *value = s->zr_primary_bank1_pending & s->engine_150c_init[0x248 / 4];
        return true;
    case 0x150c0250:
        *value = s->zr_primary_bank1_pending;
        return true;
    case 0x150c0258: case 0x150c025c: case 0x150c0264: case 0x150c0268:
        *value = 0; /* unprovided independent groups, not frame completion */
        return true;
    default:
        return false;
    }
}


bool zr_primary_bank1_write(NikonZ9State *s, hwaddr addr, uint64_t value, unsigned size)
{
    if (!s->zr_primary_bank1_model ||
        (addr != 0x150c024c && addr != 0x150c0258 && addr != 0x150c0264)) {
        return false;
    }
    uint32_t allowed = addr == 0x150c024c ? 0x60 : 0;
    if (size != 4 || (value & ~allowed)) {
        unknown_access(s, addr, value, size, true);
        return true;
    }
    if (addr == 0x150c024c) {
        s->zr_primary_bank1_acks += !!(s->zr_primary_bank1_pending & value);
        s->zr_primary_bank1_pending &= ~value;
        zr_primary_bank1_irq_update(s);
    }
    return true;
}
