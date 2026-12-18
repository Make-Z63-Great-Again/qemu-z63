// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


void provision_bus_windows(NikonZ9State *s)
{
    /* Explicit lab hypothesis: default 128 MiB local apertures. Groups 1/2
     * need 512 MiB per read/write pair (original 40caa888..40caaa2c).
     * Graphics group 15 needs the same capacity: 402e51d0..402e520c requests
     * six 512 MiB ranges through ports b4..b9 and ba..bf. Native port table
     * maps those directions to even/odd hardware slots, respectively.
     * Native 4118ac48 adds the 0x200000000 bias.
     * Group 16 has only the upper bank; keep it unsupported for transfers.
     * These values make query/remap experiments possible, not hardware claims.
     */
    for (unsigned group = 0; group < 17; group++) {
        unsigned paired = (0x418 >> group) & 1;
        for (unsigned bank = 0; bank < 2; bank++) {
            if (!window_bases[group][bank]) {
                continue;
            }
            for (unsigned entry = 0; entry < window_bases[group][2]; entry++) {
                uint64_t *words = s->bus_windows[group][bank][entry];
                words[0] = 0x40000000 + (entry >> paired) * 0x08000000;
                bool upper = group == 16 || (group == 1 && entry < 4);
                if (bank == 0 && !upper) {
                    words[0] |= 0x10; /* select lower bank in native query */
                }
                words[1] = UINT64_C(0xff8000000); /* -128 MiB, 36-bit */
                if (group == 1 || group == 2 || group == 15) {
                    words[0] = 0x40000000 + (entry / 2) * 0x20000000;
                    if (bank == 0 && !upper) {
                        words[0] |= 0x10;
                    }
                    words[1] = UINT64_C(0xfe0000000); /* -512 MiB */
                }
                /* Explicit bootloader input: first DSP RAM aperture covers
                 * mapped work RAM. ARM still constructs/translates its own
                 * region table. No task completion or pixel is produced.
                 * Physical bootloader values remain unmeasured. */
                if (s->dsp_ram_aperture_fixture && group >= 3 && group <= 5 &&
                        (entry == 0 || (paired && entry == 1))) {
                    words[1] = (UINT64_C(1) << 36) - s->ram_size;
                }
                /* Native600 allocates PCM near a1e90c000. The original
                 * group0 translator scans eight ports per direction; all old
                 * 128MiB windows miss that buffer and return local address0.
                 * Extend only each direction's last explicit lab aperture to
                 * 512MiB. Earlier aliases/port order stay intact and these
                 * final spans do not overlap another port in that direction.
                 * This is boot input, not a measured physical-camera map. */
                if (group == 0 && entry >= 14) {
                    words[1] = UINT64_C(0xfe0000000);
                }
                if (group == 16) {
                    words[0] = 0x80000000;
                    words[1] = UINT64_C(0xfc0000000); /* 1 GiB aperture */
                }
            }
        }
    }
    fprintf(stderr, "Z9_FIXTURE bus windows v3: default 128MiB, groups1/2/15 512MiB; "
            "bootloader values unmeasured; group16 transfer unsupported\n");
}


void graphics_image_sample(Z9Graphics *g, const Z9ImageInput *in,
                                  double sx, double sy, uint8_t *out)
{
    unsigned bpp = in->a8 ? 1 : 4;
    uint8_t rgba[4];
    if (!in->filter) {
        const uint8_t *p = in->bytes + (unsigned)sy * in->stride + (unsigned)sx * bpp;
        if (in->a8) {
            memset(rgba, 255, 3); rgba[3] = p[0];
        } else {
            memcpy(rgba, p, 4);
        }
    } else {
        /* Functional bilinear sampling at texel centers, edge clamping and
         * premultiplied interpolation. Native quality selects 4b7=1; the
         * specific kernel, precision and placement before the color LUTs
         * remain model choices, not measured GV380T behavior. */
        int ix = floor(sx - 0.5), iy = floor(sy - 0.5);
        double fx = sx - 0.5 - ix, fy = sy - 0.5 - iy;
        double alpha = 0, rgb[3] = {0};
        for (unsigned dy = 0; dy < 2; dy++) {
            for (unsigned dx = 0; dx < 2; dx++) {
                unsigned xx = CLAMP(ix + (int)dx, 0, (int)in->width - 1);
                unsigned yy = CLAMP(iy + (int)dy, 0, (int)in->height - 1);
                const uint8_t *p = in->bytes + yy * in->stride + xx * bpp;
                double weight = (dx ? fx : 1 - fx) * (dy ? fy : 1 - fy);
                double a = p[in->a8 ? 0 : 3] * weight;
                alpha += a;
                if (!in->a8) {
                    for (unsigned c = 0; c < 3; c++) {
                        rgb[c] += p[c] * a;
                    }
                }
            }
        }
        rgba[3] = CLAMP((int)floor(alpha + 0.5), 0, 255);
        for (unsigned c = 0; c < 3; c++) {
            rgba[c] = in->a8 ? 255 : alpha ? CLAMP((int)floor(rgb[c] / alpha + 0.5), 0, 255) : 0;
        }
    }
    if (in->stencil) {
        memcpy(out, in->paint, 4);
        out[3] = (rgba[3] * in->paint[3] + 127) / 255;
    } else {
        graphics_color_pixel(g, rgba, out);
    }
}


bool graphics_render_image(NikonZ9State *s)
{
    /* Opt-in functional implementation, not a reconstruction of the GV380T
     * instruction set. Commit at the observed 46/4a=1 end marker is a model
     * assumption; physical scheduling and subpixel/filter precision remain
     * unmeasured. The supported color chain is validated before rendering. */
    Z9Graphics *g = &s->graphics;
    static const uint32_t src_coeff[8] = {0, 0x10000, 0, 0x10000, 0, 0x10000, 0, 0};
    static const uint32_t over_coeff[8] = {0, 0x81100, 0, 0x81100, 0, 0x81100, 1, 0x80100};
    bool over = !memcmp(&g->config48[0x780], over_coeff, sizeof(over_coeff));
    bool a8 = g->config48[0x4b4] == 0x21;
    bool planar = (g->config48[0x21] & 0xffff) == 0x71;
    bool yuva = planar || (g->config48[0x21] & 0xffff) == 0x72;
    /* Native image STENCIL selects alpha coverage for RGBA as well as A8. */
    bool stencil = g->config48[0x610] == 0x39 && g->config48[0x611] == 2 &&
                   g->config48[0x630] == 0 && g->config48[0x650] == 0;
    bool normal = g->config48[0x610] == 0 && g->config48[0x611] == 0 &&
                  g->config48[0x630] == (a8 ? 3 : 0) && g->config48[0x650] == (a8 ? 2 : 0);
    unsigned source_bpp = a8 ? 1 : 4;
    unsigned width = graphics_float(g->image_geometry[0]);
    unsigned height = graphics_float(g->image_geometry[1]);
    unsigned source_x = g->config48[0x4c3] >> 16;
    unsigned source_y = g->config48[0x4c3] & 0xffff;
    unsigned src_stride = (g->config48[0x4b3] & 0xffff) * source_bpp;
    unsigned target_bpp = planar ? 1 : yuva ? 2 : 4;
    unsigned dst_stride = (g->config48[0x21] >> 16) * target_bpp;
    unsigned x0 = g->config47[0xe0] >> 16, y0 = g->config47[0xe0] & 0xffff;
    unsigned x1 = g->config47[0xe1] >> 16, y1 = g->config47[0xe1] & 0xffff;
    uint64_t src_offset = (uint64_t)source_y * src_stride + source_x * source_bpp;
    uint64_t src_bytes = src_offset + (uint64_t)(height - 1) * src_stride + width * source_bpp;
    unsigned surface_height;
    if (!graphics_surface_height(g, g->image_control[0], y0, y1, &surface_height)) {
        return false;
    }
    unsigned last_row = MAX(graphics_surface_row(g->image_control[0], surface_height, y0),
                            graphics_surface_row(g->image_control[0], surface_height, y1));
    uint64_t dst_bytes = (uint64_t)last_row * dst_stride + (x1 + 1) * target_bpp;
    uint64_t src, dst = 0;
    double m[9];
    for (unsigned i = 0; i < 9; i++) {
        m[i] = graphics_float(g->image_matrix[i]);
        if (!isfinite(m[i]) || fabs(m[i]) > 8192) {
            return false;
        }
    }
    double determinant = m[0] * m[4] - m[1] * m[3];
    /* Non-antialiased affine RGBA8888 and A8 subset. Z9's original late
     * producer identifies A8's byte pitch and NORMAL/STENCIL selectors.
     * A8 expands to white RGB; a solid stencil applies paint with image
     * alpha coverage. Packed paint is premultiplied, as at 4022318c.
     * Alpha-product rounding is a functional model, not measured silicon.
     * Validate the whole request
     * before touching target RAM. Unknown modes never inherit copy behavior. */
    if (!g->image_initialized || !graphics_color_ready(g) ||
        g->config46[0x70] != 0 || g->config46[0x60] != 0x48 ||
        g->image_control[1] != 0 ||
        g->config47[0xc0] != 0x10004 || (!stencil && g->config47[0xc1] != 255) ||
        g->config48[0x4b1] != 1 || (!stencil && !normal) ||
        g->config48[0x620] != 0 || g->config48[0x640] != 0 ||
        m[6] != 0 || m[7] != 0 || m[8] != 1 || fabs(determinant) < 1e-8 ||
        (!over && memcmp(&g->config48[0x780], src_coeff, sizeof(src_coeff))) ||
        (!a8 && g->config48[0x4b4] != 3) || (!yuva && (g->config48[0x21] & 0xffff) != 3) ||
        g->config48[0x23] != g->config48[0x21] || g->config48[0x20] != g->config48[0x22] ||
        g->config48[0x4c0] != 0x101 || g->config48[0x4c2] != 1 ||
        g->config48[0x350] != 0 || g->config48[0x4b8] != 0 ||
        g->config48[0x4c4] != ((source_x + width - 1) << 16 | (source_y + height - 1)) ||
        g->config47[0x72] != width || g->config47[0x73] != height ||
        g->config47[0xdf] != 1 || x0 > x1 || y0 > y1 ||
        source_x + width > 8192 || source_y + height > 8192 ||
        src_stride < (source_x + width) * source_bpp || (g->config48[0x4b3] >> 16) < source_y + height ||
        dst_stride < (x1 + 1) * target_bpp || g->config48[0x4b7] > 1 ||
        src_bytes > 64 * MiB || dst_bytes > 64 * MiB ||
        !graphics_dma_address(s, g->config48[0x4b2], src_bytes, &src) ||
        (!yuva && (!graphics_dma_address(s, g->config48[0x20], dst_bytes, &dst) ||
         graphics_spans_overlap(src, src_bytes, dst, dst_bytes)))) {
        return false;
    }
    uint8_t paint[4] = {255, 255, 255, 255};
    if (stencil) {
        uint32_t packed = g->config47[0xc1];
        uint8_t rgba[4] = {0, 0, 0, packed & 255};
        for (unsigned c = 0; c < 3; c++) {
            unsigned value = extract32(packed, 24 - 8 * c, 8);
            if (value > rgba[3]) {
                return false;
            }
            rgba[c] = rgba[3] ? (value * 255 + rgba[3] / 2) / rgba[3] : 0;
        }
        graphics_color_pixel(g, rgba, paint);
    }
    g_autofree uint8_t *source = g_try_malloc(src_bytes);
    if (!source) {
        return false;
    }
    cpu_physical_memory_read(src, source, src_bytes);
    Z9ImageInput input = {
        /* 402129d0 emits child origin/end from image+10/+14 and parent
         * pitch/height from its texture. Geometry remains child-relative;
         * clamp filtering to that child rectangle, not to adjacent pixels. */
        .bytes = source + src_offset, .width = width, .height = height, .stride = src_stride,
        .a8 = a8, .stencil = stencil, .filter = g->config48[0x4b7] == 1,
        .determinant = determinant,
    };
    memcpy(input.matrix, m, sizeof(m));
    memcpy(input.paint, paint, sizeof(paint));
    uint64_t pixels = 0;
    if (yuva) {
        if (!graphics_render_yuva(s, &input, over, src, src_bytes, surface_height, &dst, &pixels)) {
            return false;
        }
    } else {
        g_autofree uint8_t *target = g_try_malloc(dst_bytes);
        if (!target) {
            return false;
        }
        cpu_physical_memory_read(dst, target, dst_bytes);
        for (unsigned y = y0; y <= y1; y++) {
            for (unsigned x = x0; x <= x1; x++) {
                double sx, sy;
                if (!graphics_image_position(&input, x, y, &sx, &sy)) {
                    continue;
                }
                uint8_t converted[4];
                graphics_image_sample(g, &input, sx, sy, converted);
                unsigned row = graphics_surface_row(g->image_control[0], surface_height, y);
                graphics_image_blend(converted, target + row * dst_stride + x * 4, over);
                pixels++;
            }
        }
        cpu_physical_memory_write(dst, target, dst_bytes);
    }
    g->image_pending = false;
    g->image_jobs++;
    g->image_pixels += pixels;
    g->image_source = src;
    g->image_target = dst;
    fprintf(stderr, "Z9_GRAPHICS_IMAGE job=%" PRIu64 " source=%" PRIx64
            " target=%" PRIx64 " size=%ux%u pixels=%" PRIu64
            " blend=%s color=%x source_format=%s mode=%s target_format=%s filter=%u; functional affine image model, no measured timing\n",
            g->image_jobs, src, dst, width, height, pixels, over ? "SRC_OVER" : "SRC",
            g->config48[0x200], a8 ? "A8" : "RGBA8888", stencil ? "STENCIL" : "NORMAL",
            planar ? "Y+UV" : yuva ? "YYUV+A" : "RGBA8888", input.filter);
    return true;
}


bool graphics_path_arc(Z9PathEdge *edges, unsigned *count, double tol,
                              unsigned op, double x, double y, const double *v)
{
    /* OpenVG endpoint arcs. Endpoint-to-center conversion follows SVG's
     * implementation notes, including radius correction and rotation. This
     * is a bounded geometric approximation, not the GV380T tessellator. */
    double rx = fabs(v[0]), ry = fabs(v[1]), phi = v[2] * M_PI / 180;
    double nx = v[3], ny = v[4], c = cos(phi), sn = sin(phi);
    bool large = op >= 22, ccw = op == 18 || op == 22;
    if (nx == x && ny == y) {
        return true;
    }
    if (!rx || !ry) {
        return graphics_path_line(edges, count, x, y, nx, ny);
    }
    double dx = (x - nx) / 2, dy = (y - ny) / 2;
    double xp = c * dx + sn * dy, yp = -sn * dx + c * dy;
    double lambda = xp * xp / (rx * rx) + yp * yp / (ry * ry);
    if (lambda > 1) {
        double scale = sqrt(lambda);
        rx *= scale; ry *= scale;
    }
    double denom = rx * rx * yp * yp + ry * ry * xp * xp;
    if (!isfinite(denom) || denom <= 0) {
        return false;
    }
    double k = sqrt(MAX(0, (rx * rx * ry * ry - denom) / denom));
    if (large == ccw) {
        k = -k;
    }
    double cxp = k * rx * yp / ry, cyp = -k * ry * xp / rx;
    double cx = c * cxp - sn * cyp + (x + nx) / 2;
    double cy = sn * cxp + c * cyp + (y + ny) / 2;
    double ux = (xp - cxp) / rx, uy = (yp - cyp) / ry;
    double vx = (-xp - cxp) / rx, vy = (-yp - cyp) / ry;
    double start = atan2(uy, ux), delta = atan2(ux * vy - uy * vx, ux * vx + uy * vy);
    if (ccw && delta < 0) {
        delta += 2 * M_PI;
    } else if (!ccw && delta > 0) {
        delta -= 2 * M_PI;
    }
    unsigned steps = graphics_arc_steps(MAX(rx, ry), delta, tol);
    if (!steps) {
        return false;
    }
    double px = x, py = y;
    for (unsigned i = 1; i <= steps; i++) {
        double a = start + delta * i / steps;
        double qx = i == steps ? nx : cx + c * rx * cos(a) - sn * ry * sin(a);
        double qy = i == steps ? ny : cy + sn * rx * cos(a) + c * ry * sin(a);
        if (!graphics_path_line(edges, count, px, py, qx, qy)) {
            return false;
        }
        px = qx; py = qy;
    }
    return true;
}



bool graphics_black_path_yuva(NikonZ9State *s, const uint8_t *mask,
                                    unsigned pitch, unsigned height,
                                    unsigned samples, bool over, unsigned source_alpha,
                                    uint64_t *target)
{
    if (!source_alpha) {
        return graphics_zero_path_yuva(s, mask, pitch, height, samples, over, target);
    }
    Z9Graphics *g = &s->graphics;
    bool planar = (g->config48[0x21] & 0xffff) == 0x71;
    unsigned bpp = planar ? 1 : 2;
    uint64_t cb = UINT64_MAX, ce = 0, ab = UINT64_MAX, ae = 0, color, alpha;
    /* Reuse image conversion and its pair/alpha ownership. This does not
     * interpret another paint mode or implement a proprietary shader. */
    if ((pitch & 1) || !g->yuv_forward_valid || !g->yuv_inverse_valid ||
        g->config48[0x900] != 0x4e4e0002 || g->config48[0x2a] != g->config48[0x2b] ||
        g->config48[0x912] || g->config48[0x919] ||
        g->config48[0x911] != g->config48[0x914] || g->config48[0x911] != g->config48[0x917]) {
        return false;
    }
    for (unsigned y = 0; y < height; y++) {
        for (unsigned x = 0; x < pitch; x += 2) {
            uint64_t at = (uint64_t)y * pitch + x;
            if (mask[at] || mask[at + 1]) {
                cb = MIN(cb, at * bpp); ce = MAX(ce, (at + 2) * bpp);
                ab = MIN(ab, at); ae = MAX(ae, at + 2);
            }
        }
    }
    if (ce > 64 * MiB || ae > 32 * MiB ||
        !graphics_dma_address(s, g->config48[0x20], MAX(ce, 2 * bpp), &color) ||
        !graphics_dma_address(s, g->config48[0x2a], MAX(ae, 2), &alpha) ||
        (ce && graphics_spans_overlap(color + cb, ce - cb, alpha + ab, ae - ab))) {
        return false;
    }
    *target = color;
    if (!ce) { return true; }
    g_autofree uint8_t *colors = g_try_malloc(ce);
    g_autofree uint8_t *alphas = g_try_malloc(ae);
    if (!colors || !alphas) { return false; }
    cpu_physical_memory_read(color, colors, ce);
    cpu_physical_memory_read(alpha, alphas, ae);
    for (unsigned y = 0; y < height; y++) {
        unsigned first = pitch, last = 0;
        for (unsigned x = 0; x < pitch; x += 2) {
            uint64_t at = (uint64_t)y * pitch + x;
            if (!mask[at] && !mask[at + 1]) { continue; }
            first = MIN(first, x); last = x + 2;
            uint8_t *pair = colors + at * bpp, *aa = alphas + at;
            uint8_t rgba[2][4], packed[4];
            const uint8_t opaque[2] = {255, 255};
            uint8_t yyuv[4] = {pair[0], pair[1], planar ? aa[0] : pair[2],
                              planar ? aa[1] : pair[3]};
            graphics_yuv_decode(g, yyuv, planar ? opaque : aa, rgba);
            for (unsigned p = 0; p < 2; p++) {
                unsigned k = mask[at + p];
                if (!k) { continue; }
                unsigned denom = samples * (over ? 255 : 1);
                unsigned source_weight = k * (over ? 255 : 1);
                unsigned keep = over ? denom - source_alpha * k : samples - k;
                unsigned result_alpha = source_alpha * source_weight + rgba[p][3] * keep;
                for (unsigned c = 0; c < 3; c++) {
                    uint64_t value = (uint64_t)rgba[p][c] * rgba[p][3] * keep;
                    rgba[p][c] = result_alpha ? (value + result_alpha / 2) / result_alpha : 0;
                }
                rgba[p][3] = (result_alpha + denom / 2) / denom;
                if (!planar) { aa[p] = rgba[p][3]; }
            }
            graphics_yuv_encode(g, rgba, packed);
            if (mask[at]) {
                pair[0] = packed[0];
                if (planar) { aa[0] = packed[2]; aa[1] = packed[3]; }
                else { pair[2] = packed[2]; pair[3] = packed[3]; }
            }
            if (mask[at + 1]) { pair[1] = packed[1]; }
        }
        if (last) {
            uint64_t off = (uint64_t)y * pitch + first;
            cpu_physical_memory_write(color + off * bpp, colors + off * bpp, (last - first) * bpp);
            cpu_physical_memory_write(alpha + off, alphas + off, last - first);
        }
    }
    return true;
}


bool zr_dsi_read(NikonZ9State *s, hwaddr addr, unsigned size, uint64_t *value)
{
    if (!zr_dsi_enabled(s) || size != 4) {
        return false;
    }
    switch (addr) {
    case 0x1548d000:
        *value = 0; /* unknown IP version, only copied by native snapshot */
        return true;
    case 0x1548d074:
        *value = 0x11 |
                 (s->zr_dsi_payload_bytes ? 0 : 4) |
                 (s->zr_dsi_payload_bytes == sizeof(s->zr_dsi_payload) ? 8 : 0);
        return true; /* command empty, read FIFO empty, actual payload state */
    case 0x1548d0b0: *value = zr_dsi_phy_status(s); return true;
    case 0x1548d0a8: *value = s->zr_dsi_ulps; return true;
    case 0x1548d06c: case 0x1548d070:
        *value = s->zr_display_output_config[(addr - 0x1548d000) / 4];
        return true; /* native ignored read before the exact FIFO writes */
    /* Exact diagnostic-only reads in 402b7894. No fabricated hardware
     * version, error source, counter or panel identification is supplied. */
    case 0x1548d140: case 0x1548d144: case 0x1548d148: case 0x1548d14c:
    case 0x1548d150: case 0x1548d154: case 0x1548d158: case 0x1548d15c:
    case 0x1548d160: case 0x1548d190: *value = 0; return true;
    default: return false;
    }
}


void statistics_load(NikonZ9State *s)
{
    g_autofree gchar *raw = NULL;
    gsize size;
    if (!s->statistics_raw_path || !g_file_get_contents(s->statistics_raw_path, &raw, &size, NULL) ||
        size < 32 || memcmp(raw, "NZ9RAW1\0", 8)) {
        error_report("statistics model requires an NZ9RAW1 Bayer input file");
        exit(1);
    }
    unsigned w = ldl_le_p(raw + 8), h = ldl_le_p(raw + 12), bits = ldl_le_p(raw + 16);
    unsigned cfa = ldl_le_p(raw + 20), black = ldl_le_p(raw + 24), white = ldl_le_p(raw + 28);
    if (w < 60 || h < 24 || w > NIKON_RAW_MAX_DIMENSION ||
        h > NIKON_RAW_MAX_DIMENSION || ((w | h) & 1) ||
        !bits || bits > 16 || cfa || black >= white || white >= (1U << bits) ||
        (uint64_t)w * h > NIKON_RAW_MAX_SAMPLES || size != 32 + (uint64_t)w * h * 2) {
        error_report("statistics Bayer input has invalid dimensions, CFA, range or length");
        exit(1);
    }
    for (uint64_t i = 0; i < (uint64_t)w * h; i++) {
        if (lduw_le_p(raw + 32 + i * 2) >= (1U << bits)) {
            error_report("statistics Bayer sample exceeds declared bit depth");
            exit(1);
        }
    }
    for (unsigned y = 0; y < 12; y++) {
        unsigned y0 = 2 * ((h / 2) * y / 12), y1 = 2 * ((h / 2) * (y + 1) / 12);
        for (unsigned x = 0; x < 30; x++) {
            unsigned x0 = 2 * ((w / 2) * x / 30), x1 = 2 * ((w / 2) * (x + 1) / 30);
            uint64_t sum = 0, count = (uint64_t)(x1 - x0) * (y1 - y0);
            for (unsigned yy = y0; yy < y1; yy++) {
                for (unsigned xx = x0; xx < x1; xx++) {
                    sum += lduw_le_p(raw + 32 + ((uint64_t)yy * w + xx) * 2);
                }
            }
            s->statistics_means[y][x] = (sum + count / 2) / count;
        }
    }
    s->statistics_source_samples = (uint64_t)w * h;
    if (s->raw_pipeline_model) {
        s->raw_pixels = nikon_raw_pixels_new((const uint8_t *)raw + 32, w, h, black, white);
        if (!s->raw_pixels) {
            error_report("functional RAW pixel source rejected");
            exit(1);
        }
    }
    s->statistics_raw_sha256 = g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)raw, size);
    s->statistics_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, statistics_tick, s);
}
