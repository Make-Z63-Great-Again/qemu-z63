// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


bool graphics_table_range(uint32_t address, unsigned count,
                                 unsigned *bank, unsigned *index)
{
    *bank = (address >> 16) - 0x60;
    *index = address & 0xffff;
    return *bank < 2 && *index < 192 && count && count <= 192 - *index;
}


float graphics_float(uint32_t word)
{
    float value;
    memcpy(&value, &word, sizeof(value));
    return value;
}


bool graphics_color_range(uint32_t address, unsigned count,
                                 unsigned *bank, unsigned *index)
{
    unsigned family = (address >> 16) - 0x20;
    unsigned channel = (address >> 8) & 0xff;
    unsigned limit = family == 0 ? 256 : 32;
    *bank = family * 3 + channel;
    *index = address & 0xff;
    return family < 2 && channel < 3 && count &&
           *index < limit && count <= limit - *index;
}


bool graphics_color_ready(Z9Graphics *g)
{
    if (g->config48[0x200] == 0) {
        return true;
    }
    if (g->config48[0x200] != 15 || !g->color_matrix_valid || !g->color_offset_valid) {
        return false;
    }
    for (unsigned bank = 0; bank < 6; bank++) {
        for (unsigned i = 0; i < (bank < 3 ? 256 : 32); i++) {
            if (!g->color_written[bank][i]) {
                return false;
            }
        }
    }
    return true;
}


bool graphics_image48(unsigned reg, uint32_t value)
{
    /* Parameter writes measured at native image production. No parameter
     * write here generates completion. Rendering is separately validated. */
    switch (reg) {
    case 0x710: return value == 0x40000101;
    case 0x20: case 0x22: case 0x4b2:
        return value >= 0x40000000 && !(value & 3);
    case 0x21: case 0x23:
        return ((value & 0xffff) == 3 || (value & 0xffff) == 0x71 ||
                (value & 0xffff) == 0x72) &&
               (value >> 16) > 0 && (value >> 16) <= 8192;
    case 0x2a: case 0x2b:
        return value == UINT32_MAX || (value >= 0x40000000 && !(value & 3));
    case 0x4b3: return (value & 0xffff) && (value & 0xffff) <= 8192 && (value >> 16) <= 8192;
    case 0x4c3: case 0x4c4: return !(value & ~UINT32_C(0x1fff1fff));
    case 0x4b0: return value > 0 && value <= 8192;
    case 0x4b4: return value == 3 || value == 0x21;
    case 0x750: case 0x790: return value == 3;
    case 0x610: return value == 0 || value == 0x39;
    case 0x611: return value == 0 || value == 2;
    case 0x630: return value == 0 || value == 3;
    case 0x650: return value == 0 || value == 2;
    case 0x486: case 0x7b0: return value == 2;
    case 0x4c0: return value == 0x101;
    case 0x351: case 0x760: case 0x4b1: case 0x4c2: case 0x4d4: case 0x7f0:
        return value == 1;
    case 0x900: return value == 0x4e4e0002;
    case 0x4b7: return value <= 1;
    case 0x4b8: case 0x4d6: case 0x4d3: case 0x4f8:
    case 0x461: case 0x350: case 0x620:
    case 0x640: case 0x7a0:
    case 0x482: case 0x4d2: case 0x485: case 0x4d5: case 0x730:
    case 0x731: case 0x740: case 0x741: case 0x742: case 0x743:
        return value == 0;
    case 0x200: return value == 0 || value == 15;
    default: return false;
    }
}


unsigned graphics_surface_row(uint32_t direction, unsigned height, unsigned y)
{
    return direction & 0x80000000 ? y : height - 1 - y;
}


bool graphics_image_position(const Z9ImageInput *in, unsigned x, unsigned y,
                                    double *sx, double *sy)
{
    const double *m = in->matrix;
    double tx = x + 0.5 - m[2], ty = y + 0.5 - m[5];
    *sx = (m[4] * tx - m[1] * ty) / in->determinant;
    *sy = (m[0] * ty - m[3] * tx) / in->determinant;
    return *sx >= 0 && *sx < in->width && *sy >= 0 && *sy < in->height;
}


void graphics_image_blend(const uint8_t *a, uint8_t *b, bool over)
{
    if (!over) {
        memcpy(b, a, 4);
    } else {
        unsigned alpha = a[3] * 255 + b[3] * (255 - a[3]);
        for (unsigned c = 0; c < 3; c++) {
            unsigned v = a[c] * a[3] * 255 + b[c] * b[3] * (255 - a[3]);
            b[c] = alpha ? (v + alpha / 2) / alpha : 0;
        }
        b[3] = (alpha + 127) / 255;
    }
}


int graphics_yuv_round(int value, unsigned shift)
{
    return (value >> shift) + ((value >> (shift - 1)) & 1);
}


void graphics_yuv_decode(Z9Graphics *g, const uint8_t *packed,
                                const uint8_t *alpha, uint8_t rgba[2][4])
{
    for (unsigned p = 0; p < 2; p++) {
        int channels[3] = {packed[p], packed[2] - 128, packed[3] - 128};
        for (unsigned row = 0; row < 3; row++) {
            int v = 0;
            for (unsigned c = 0; c < 3; c++) {
                v += (sextract32(g->config48[0x911 + row * 3 + c], 0, 11) * channels[c]) >> 6;
            }
            rgba[p][row] = CLAMP(graphics_yuv_round(v, 2), 0, 255);
        }
        rgba[p][3] = alpha[p];
    }
}


bool graphics_spans_overlap(uint64_t a, uint64_t n, uint64_t b, uint64_t m)
{
    return a < b + m && b < a + n;
}


bool graphics_render_yuva(NikonZ9State *s, const Z9ImageInput *in, bool over,
                                 uint64_t src, uint64_t src_bytes, unsigned surface_height,
                                 uint64_t *destination, uint64_t *pixels)
{
    Z9Graphics *g = &s->graphics;
    /* API 4000000d -> software31 -> hardware71: native 40250a50 and
     * 4024eea4 use Y and interleaved UV, equal one-byte-per-pixel pitch,
     * no alpha. 72 keeps packed YYUV plus separate alpha. */
    bool planar = (g->config48[0x21] & 0xffff) == 0x71;
    unsigned color_bpp = planar ? 1 : 2;
    unsigned pitch = g->config48[0x21] >> 16, stride = pitch * color_bpp;
    unsigned x0 = g->config47[0xe0] >> 16, y0 = g->config47[0xe0] & 0xffff;
    unsigned x1 = g->config47[0xe1] >> 16, y1 = g->config47[0xe1] & 0xffff;
    uint64_t color, alpha, color_end = planar ? 2 : 4, alpha_end = 2;
    uint64_t color_begin = UINT64_MAX, alpha_begin = UINT64_MAX;
    if ((pitch & 1) || !g->yuv_forward_valid || (over && !g->yuv_inverse_valid) ||
        g->config48[0x900] != 0x4e4e0002 ||
        g->config48[0x2a] != g->config48[0x2b] ||
        (over && (g->config48[0x912] || g->config48[0x919] ||
         g->config48[0x911] != g->config48[0x914] || g->config48[0x911] != g->config48[0x917]))) {
        return false;
    }
    g_autofree Z9ImageSpan *spans = g_try_new0(Z9ImageSpan, y1 - y0 + 1);
    if (!spans) {
        return false;
    }
    /* Derive actual coverage BEFORE any guest write. The native 1024x688
     * descriptor covers only 682 physical rows; its unused nominal tail
     * overlaps the alpha plane. Never bulk-write that nominal extent. */
    for (unsigned y = y0; y <= y1; y++) {
        Z9ImageSpan *span = &spans[y - y0];
        span->row = graphics_surface_row(g->image_control[0], surface_height, y);
        span->begin = x1 + 1;
        for (unsigned x = x0; x <= x1; x++) {
            double sx, sy;
            if (graphics_image_position(in, x, y, &sx, &sy)) {
                span->begin = MIN(span->begin, x);
                span->end = x + 1;
            }
        }
        if (span->end) {
            unsigned first = span->begin & ~1U, last = (span->end + 1) & ~1U;
            color_begin = MIN(color_begin, (uint64_t)span->row * stride + first * color_bpp);
            color_end = MAX(color_end, (uint64_t)span->row * stride + last * color_bpp);
            alpha_begin = MIN(alpha_begin, (uint64_t)span->row * pitch + first);
            alpha_end = MAX(alpha_end, (uint64_t)span->row * pitch + last);
        }
    }
    if (color_end > 64 * MiB || alpha_end > 32 * MiB ||
        !graphics_dma_address(s, g->config48[0x20], color_end, &color) ||
        !graphics_dma_address(s, g->config48[0x2a], alpha_end, &alpha)) {
        return false;
    }
    if (color_begin != UINT64_MAX &&
        (graphics_spans_overlap(src, src_bytes, color + color_begin, color_end - color_begin) ||
         graphics_spans_overlap(src, src_bytes, alpha + alpha_begin, alpha_end - alpha_begin) ||
         graphics_spans_overlap(color + color_begin, color_end - color_begin,
                                alpha + alpha_begin, alpha_end - alpha_begin))) {
        return false;
    }
    g_autofree uint8_t *colors = g_try_malloc(color_end);
    g_autofree uint8_t *alphas = g_try_malloc(alpha_end);
    if (!colors || !alphas) {
        return false;
    }
    cpu_physical_memory_read(color, colors, color_end);
    cpu_physical_memory_read(alpha, alphas, alpha_end);
    for (unsigned y = y0; y <= y1; y++) {
        Z9ImageSpan *span = &spans[y - y0];
        for (unsigned x = span->begin & ~1U; x < span->end; x += 2) {
            uint8_t *pair = colors + span->row * stride + x * color_bpp;
            /* In format71 this buffer is UV, not alpha. */
            uint8_t *aa = alphas + span->row * pitch + x;
            uint8_t rgba[2][4] = {{0}}, packed[4];
            if (over) {
                if (planar) {
                    uint8_t yyuv[4] = {pair[0], pair[1], aa[0], aa[1]};
                    const uint8_t opaque[2] = {255, 255};
                    graphics_yuv_decode(g, yyuv, opaque, rgba);
                } else {
                    graphics_yuv_decode(g, pair, aa, rgba);
                }
            }
            for (unsigned p = 0; p < 2; p++) {
                if (x + p < span->begin || x + p >= span->end) {
                    continue;
                }
                double sx, sy;
                uint8_t sample[4];
                if (!graphics_image_position(in, x + p, y, &sx, &sy)) {
                    return false; /* affine coverage must form one row interval */
                }
                graphics_image_sample(g, in, sx, sy, sample);
                graphics_image_blend(sample, rgba[p], over);
                if (!planar) {
                    aa[p] = rgba[p][3];
                }
                (*pixels)++;
            }
            graphics_yuv_encode(g, rgba, packed);
            /* Odd clips preserve untouched luma/alpha. Chroma is shared:
             * only the even (first) pixel owns U/V for this control word. */
            if (x >= span->begin) {
                pair[0] = packed[0];
                if (planar) {
                    aa[0] = packed[2]; aa[1] = packed[3];
                } else {
                    pair[2] = packed[2]; pair[3] = packed[3];
                }
            }
            if (x + 1 < span->end) {
                pair[1] = packed[1];
            }
        }
    }
    for (unsigned y = y0; y <= y1; y++) {
        Z9ImageSpan *span = &spans[y - y0];
        if (span->end) {
            unsigned first = span->begin & ~1U, last = (span->end + 1) & ~1U;
            uint64_t off = (uint64_t)span->row * stride + first * color_bpp;
            cpu_physical_memory_write(color + off, colors + off, (last - first) * color_bpp);
            off = (uint64_t)span->row * pitch + (planar ? first : span->begin);
            cpu_physical_memory_write(alpha + off, alphas + off,
                                      planar ? last - first : span->end - span->begin);
        }
    }
    *destination = color;
    return true;
}


bool graphics_path_line(Z9PathEdge *edges, unsigned *count,
                               double x0, double y0, double x1, double y1)
{
    /* Zero-length segments add no direction for joins. Endpoint-only paths
     * are currently empty; no zero-length cap hardware behavior is claimed. */
    return (x0 == x1 && y0 == y1) ||
           graphics_path_edge(edges, count, graphics_identity, x0, y0, x1, y1);
}


bool graphics_path_polygon(Z9PathEdge *edges, unsigned *count,
                                  const double *m, const double v[][2], unsigned n)
{
    /* All stroke pieces have the same user-space orientation. Nonzero fill
     * then forms their union, including overlap at joins and rounded caps. */
    double area = 0;
    for (unsigned i = 0; i < n; i++) {
        unsigned j = (i + 1) % n;
        area += v[i][0] * v[j][1] - v[j][0] * v[i][1];
    }
    for (unsigned i = 0; i < n; i++) {
        unsigned a = area >= 0 ? i : n - 1 - i;
        unsigned b = area >= 0 ? (i + 1) % n : (2 * n - 2 - i) % n;
        if (!graphics_path_edge(edges, count, m, v[a][0], v[a][1], v[b][0], v[b][1])) {
            return false;
        }
    }
    return true;
}


unsigned graphics_arc_steps(double radius, double angle, double tolerance)
{
    double step = 2 * acos(CLAMP(1 - tolerance / MAX(radius, tolerance), -1, 1));
    double n = ceil(fabs(angle) / MAX(step, 1e-9));
    return n > 8192 ? 0 : MAX(1, (unsigned)n);
}


bool graphics_path_disc(Z9PathEdge *edges, unsigned *count,
                               const double *m, double x, double y, double r, double tol)
{
    unsigned n = graphics_arc_steps(r, 2 * M_PI, tol);
    if (!n) {
        return false;
    }
    n = MAX(n, 8);
    double px = x + r, py = y;
    for (unsigned i = 1; i <= n; i++) {
        double a = i * (2 * M_PI / n);
        double nx = i == n ? x + r : x + r * cos(a);
        double ny = i == n ? y : y + r * sin(a);
        if (!graphics_path_edge(edges, count, m, px, py, nx, ny)) {
            return false;
        }
        px = nx; py = ny;
    }
    return true;
}


double graphics_point_distance(double x, double y, const double a[2], const double b[2])
{
    double dx = b[0] - a[0], dy = b[1] - a[1], d = dx * dx + dy * dy;
    double t = d ? CLAMP(((x - a[0]) * dx + (y - a[1]) * dy) / d, 0, 1) : 0;
    return hypot(x - a[0] - t * dx, y - a[1] - t * dy);
}


bool graphics_path_bezier(Z9PathEdge *edges, unsigned *count, double tol,
                                 const double p[4][2], unsigned depth)
{
    if (MAX(graphics_point_distance(p[1][0], p[1][1], p[0], p[3]),
            graphics_point_distance(p[2][0], p[2][1], p[0], p[3])) <= tol) {
        return graphics_path_line(edges, count, p[0][0], p[0][1], p[3][0], p[3][1]);
    }
    if (depth == 16) {
        return false;
    }
    double l[4][2], r[4][2];
    for (unsigned i = 0; i < 2; i++) {
        l[0][i] = p[0][i]; r[3][i] = p[3][i];
        l[1][i] = (p[0][i] + p[1][i]) / 2;
        r[2][i] = (p[2][i] + p[3][i]) / 2;
        double mid = (p[1][i] + p[2][i]) / 2;
        l[2][i] = (l[1][i] + mid) / 2;
        r[1][i] = (r[2][i] + mid) / 2;
        l[3][i] = r[0][i] = (l[2][i] + r[1][i]) / 2;
    }
    return graphics_path_bezier(edges, count, tol, l, depth + 1) &&
           graphics_path_bezier(edges, count, tol, r, depth + 1);
}


bool graphics_path_stroke(Z9Graphics *g, Z9PathEdge *edges, unsigned *count,
                                 const double *m, double tol, const Z9PathEdge *center,
                                 const Z9PathContour *contours, unsigned ncontours)
{
    /* Z9 original 4020f0ec/402406c4 select cap/join programs; 40225968
     * uploads radius and (full_width * max(miter_limit,1))^2. Confirmed by
     * stroke-parameters-001. Do NOT use Z7's register numbers or encoding. */
    double r = graphics_float(g->vectors[0x120]);
    double miter_squared = graphics_float(g->vectors[0x121]) / 4;
    if (!g->stroke_cap_valid || !g->stroke_join_valid ||
        !isfinite(r) || r <= 0 || r > 4096 || !isfinite(miter_squared) || miter_squared < r * r ||
        g->vectors[0x100] != 0x3f800000 || g->vectors[0x101] != 0x3f800000 ||
        g->vectors[0xec] || g->vectors[0xed] || g->vectors[0xee] || g->vectors[0xe0]) {
        return false; /* non-dashed strokes only; unknown dash state stays strict */
    }
    for (unsigned c = 0; c < ncontours; c++) {
        unsigned first = contours[c].first, end = contours[c].end;
        bool closed = contours[c].closed;
        for (unsigned i = first; i < end; i++) {
            const Z9PathEdge *e = &center[i];
            double length = hypot(e->x1 - e->x0, e->y1 - e->y0);
            double dx = (e->x1 - e->x0) / length, dy = (e->y1 - e->y0) / length;
            double nx = -dy * r, ny = dx * r;
            double begin = !closed && i == first && g->stroke_cap == 2 ? r : 0;
            double finish = !closed && i + 1 == end && g->stroke_cap == 2 ? r : 0;
            double x0 = e->x0 - dx * begin, y0 = e->y0 - dy * begin;
            double x1 = e->x1 + dx * finish, y1 = e->y1 + dy * finish;
            double quad[4][2] = {{x0+nx, y0+ny}, {x0-nx, y0-ny}, {x1-nx, y1-ny}, {x1+nx, y1+ny}};
            if (!graphics_path_polygon(edges, count, m, quad, 4)) {
                return false;
            }
            if (!closed && g->stroke_cap == 1) {
                if ((i == first && !graphics_path_disc(edges, count, m, e->x0, e->y0, r, tol)) ||
                    (i + 1 == end && !graphics_path_disc(edges, count, m, e->x1, e->y1, r, tol))) {
                    return false;
                }
            }
            if (i + 1 == end && !closed) {
                continue;
            }
            const Z9PathEdge *next = &center[i + 1 == end ? first : i + 1];
            double elen = hypot(next->x1 - next->x0, next->y1 - next->y0);
            double ex = (next->x1 - next->x0) / elen, ey = (next->y1 - next->y0) / elen;
            double turn = dx * ey - dy * ex;
            if (g->stroke_join == 1) {
                if (!graphics_path_disc(edges, count, m, e->x1, e->y1, r, tol)) {
                    return false;
                }
            } else if (fabs(turn) > 1e-12) {
                double side = turn > 0 ? -1 : 1;
                double qx = e->x1 + side * nx, qy = e->y1 + side * ny;
                double rx = e->x1 - side * ey * r, ry = e->y1 + side * ex * r;
                double t = ((rx-qx) * ey - (ry-qy) * ex) / turn;
                double mx = qx + t * dx, my = qy + t * dy;
                if (!g->stroke_join && (mx-e->x1) * (mx-e->x1) + (my-e->y1) * (my-e->y1) <= miter_squared + 1e-10) {
                    double poly[4][2] = {{e->x1,e->y1}, {qx,qy}, {mx,my}, {rx,ry}};
                    if (!graphics_path_polygon(edges, count, m, poly, 4)) {
                        return false;
                    }
                } else {
                    double tri[3][2] = {{e->x1,e->y1}, {qx,qy}, {rx,ry}};
                    if (!graphics_path_polygon(edges, count, m, tri, 3)) {
                        return false;
                    }
                }
            }
        }
    }
    return true;
}


bool graphics_path_queue(NikonZ9State *s, uint64_t command)
{
    /* Native 40227b50 publishes C0000000 plus a B3 list address. B3's
     * counted bytes and binary32 coordinates match the original OpenVG
     * path arrays in path-producer-002 and z9-stroke-producer-001;
     * not a GV380T microcode interpreter or a measured tessellator. */
    Z9Graphics *g = &s->graphics;
    /* 40226358/378 and 402373b0/bc flush exactly 16 bytes; the
     * following word belongs to adjacent storage, not a terminator. */
    uint8_t header[16];
    cpu_physical_memory_read(command, header, sizeof(header));
    uint32_t first = ldl_le_p(header), n = first & 0xffffff;
    uint32_t bytes = ldl_le_p(header + 12);
    uint64_t seg_phys, coords_phys;
    double m[9];
    if (g->path_pending || g->image_pending || !g->path_program ||
        !g->path_controls[0] || !((g->path_glyph ? g->path_paint_mask : g->path_paint_valid) & g->path_kind) ||
        first >> 24 != 0xb3 || !n || n > 1024 || !bytes ||
        bytes > 16384 || (bytes & 3) ||
        !graphics_dma_address(s, ldl_le_p(header + 4), n, &seg_phys) ||
        !graphics_dma_address(s, ldl_le_p(header + 8), bytes, &coords_phys)) {
        return false;
    }
    for (unsigned i = 0; i < 9; i++) {
        m[i] = graphics_float(g->path_matrix[i]);
        if (!isfinite(m[i]) || fabs(m[i]) > 8192) {
            return false;
        }
    }
    if (m[6] != 0 || m[7] != 0 || m[8] != 1) {
        return false;
    }
    if (g->path_glyph) {
        /* 40234900..490c subtracts the glyph record origin from the
         * current text origin. The measured 826 payload applies that
         * translation in glyph space, before the c4/c8/cc matrix. */
        double x = graphics_float(g->glyph_translation[0]);
        double y = graphics_float(g->glyph_translation[1]);
        m[2] += m[0] * x + m[1] * y;
        m[5] += m[3] * x + m[4] * y;
    }
    g_autofree uint8_t *segments = g_malloc(n);
    g_autofree uint8_t *coords = g_malloc(bytes);
    g_autofree Z9PathEdge *edges = g_new(Z9PathEdge, Z9_PATH_MAX_EDGES);
    g_autofree Z9PathEdge *center = g_new(Z9PathEdge, Z9_PATH_MAX_EDGES);
    g_autofree Z9PathContour *contours = g_new0(Z9PathContour, n);
    cpu_physical_memory_read(seg_phys, segments, n);
    cpu_physical_memory_read(coords_phys, coords, bytes);
    unsigned at = 0, count = 0, nc = 0, cn = 0, previous = 0;
    double x = 0, y = 0, start_x = 0, start_y = 0;
    double control_x = 0, control_y = 0;
    double scale = sqrt(m[0]*m[0] + m[1]*m[1] + m[3]*m[3] + m[4]*m[4]);
    double tol = 1.0 / (256 * MAX(1, scale));
    bool open = false;
    for (unsigned i = 0; i < n; i++) {
        unsigned op = segments[i] & ~1U;
        bool relative = segments[i] & 1;
        unsigned need = (op == 2 || op == 4 || op == 14) ? 2 : (op == 6 || op == 8) ? 1 :
                        (op == 10 || op == 16) ? 4 : op == 12 ? 6 : (op >= 18 && op <= 24) ? 5 : 0;
        if ((op != 0 && !need) || need > (bytes - at) / 4) {
            return false;
        }
        double v[6] = {0};
        for (unsigned j = 0; j < need; j++) {
            v[j] = graphics_float(ldl_le_p(coords + at + j * 4));
            if (!isfinite(v[j]) || fabs(v[j]) > 32768) {
                return false;
            }
        }
        at += need * 4;
        if (op == 0) {
            if (!open || !graphics_path_line(center, &cn, x, y, start_x, start_y)) {
                return false;
            }
            x = start_x;
            y = start_y;
            open = false;
            contours[nc - 1].closed = true;
            contours[nc - 1].end = cn;
            previous = op;
            continue;
        }
        if (op == 2) {
            if (nc) {
                contours[nc - 1].end = cn;
            }
            x = v[0] + (relative ? x : 0);
            y = v[1] + (relative ? y : 0);
            start_x = x; start_y = y;
            contours[nc++].first = cn;
            open = true;
            previous = op;
            continue;
        }
        if (!open) {
            return false;
        }
        double next_x, next_y;
        if (op <= 8) {
            next_x = op == 8 ? x : v[0] + (relative ? x : 0);
            next_y = op == 6 ? y : (op == 8 ? v[0] : v[1]) + (relative ? y : 0);
            if (!graphics_path_line(center, &cn, x, y, next_x, next_y)) {
                return false;
            }
        } else if (op >= 18) {
            v[3] += relative ? x : 0;
            v[4] += relative ? y : 0;
            if (!graphics_path_arc(center, &cn, tol, op, x, y, v)) {
                return false;
            }
            next_x = v[3]; next_y = v[4];
        } else {
            for (unsigned j = 0; j < need; j += 2) {
                v[j] += relative ? x : 0;
                v[j+1] += relative ? y : 0;
            }
            next_x = v[need-2]; next_y = v[need-1];
            double p[4][2] = {{x,y}, {0,0}, {0,0}, {next_x,next_y}};
            if (op == 10 || op == 14) {
                double qx = op == 10 ? v[0] : (previous == 10 || previous == 14) ? 2*x-control_x : x;
                double qy = op == 10 ? v[1] : (previous == 10 || previous == 14) ? 2*y-control_y : y;
                p[1][0] = (x + 2*qx)/3; p[1][1] = (y + 2*qy)/3;
                p[2][0] = (next_x + 2*qx)/3; p[2][1] = (next_y + 2*qy)/3;
                control_x = qx; control_y = qy;
            } else {
                p[1][0] = op == 12 ? v[0] : (previous == 12 || previous == 16) ? 2*x-control_x : x;
                p[1][1] = op == 12 ? v[1] : (previous == 12 || previous == 16) ? 2*y-control_y : y;
                p[2][0] = v[need-4]; p[2][1] = v[need-3];
                control_x = p[2][0]; control_y = p[2][1];
            }
            if (!graphics_path_bezier(center, &cn, tol, p, 0)) {
                return false;
            }
        }
        x = next_x;
        y = next_y;
        previous = op;
    }
    if (at != bytes || !nc) {
        return false;
    }
    contours[nc - 1].end = cn;
    if (g->path_kind == 2) {
        if (!graphics_path_stroke(g, edges, &count, m, tol, center, contours, nc)) {
            return false;
        }
    } else {
        for (unsigned c = 0; c < nc; c++) {
            unsigned begin = contours[c].first, end = contours[c].end;
            for (unsigned i = begin; i < end; i++) {
                Z9PathEdge *e = &center[i];
                if (!graphics_path_edge(edges, &count, m, e->x0, e->y0, e->x1, e->y1)) {
                    return false;
                }
            }
            if (end > begin && !contours[c].closed &&
                !graphics_path_edge(edges, &count, m, center[end-1].x1, center[end-1].y1,
                                    center[begin].x0, center[begin].y0)) {
                return false;
            }
        }
    }
    memcpy(g->path_edges, edges, count * sizeof(*edges));
    g->path_edge_count = count;
    g->path_pending = true;
    g->path_descriptors++;
    return true;
}


int graphics_edge_start_compare(const void *a, const void *b)
{
    const Z9PathActiveEdge *x = a, *y = b;
    if (x->min_y != y->min_y) {
        return (x->min_y > y->min_y) - (x->min_y < y->min_y);
    }
    return (x->index > y->index) - (x->index < y->index);
}


int graphics_crossing_compare(const void *a, const void *b)
{
    double x = ((const Z9PathCrossing *)a)->x;
    double y = ((const Z9PathCrossing *)b)->x;
    return (x > y) - (x < y);
}


bool graphics_zero_path_yuva(NikonZ9State *s, const uint8_t *mask,
                                    unsigned pitch, unsigned height,
                                    unsigned samples, bool over,
                                    uint64_t *target)
{
    Z9Graphics *g = &s->graphics;
    uint64_t cb = UINT64_MAX, ce = 0, ab = UINT64_MAX, ae = 0, color, alpha;
    bool planar = (g->config48[0x21] & 0xffff) == 0x71;
    unsigned color_bpp = planar ? 1 : 2;
    if ((pitch & 1) || !g->yuv_forward_valid || g->config48[0x900] != 0x4e4e0002 ||
        g->config48[0x2a] != g->config48[0x2b]) {
        return false;
    }
    for (unsigned y = 0; y < height; y++) {
        for (unsigned x = 0; x < pitch; x += 2) {
            uint64_t at = (uint64_t)y * pitch + x;
            if (mask[at] || mask[at + 1]) {
                cb = MIN(cb, at * color_bpp); ce = MAX(ce, at * color_bpp + 2 * color_bpp);
                ab = MIN(ab, at); ae = MAX(ae, at + 2);
            }
        }
    }
    if (ce > 64 * MiB || ae > 32 * MiB ||
        !graphics_dma_address(s, g->config48[0x20], MAX(ce, 2 * color_bpp), &color) ||
        !graphics_dma_address(s, g->config48[0x2a], MAX(ae, 2), &alpha) ||
        (ce && graphics_spans_overlap(color + cb, ce - cb, alpha + ab, ae - ab))) {
        return false;
    }
    *target = color;
    if (!ce || over) {
        return true; /* transparent SRC_OVER preserves every destination byte */
    }
    g_autofree uint8_t *colors = g_try_malloc(ce);
    g_autofree uint8_t *alphas = g_try_malloc(ae);
    if (!colors || !alphas) {
        return false;
    }
    cpu_physical_memory_read(color, colors, ce);
    cpu_physical_memory_read(alpha, alphas, ae);
    /* Transparent SRC attenuates alpha by the uncovered fraction. Preserve
     * straight color for partial coverage; fully cleared pixels retain the
     * measured zero-paint convention (even pixel owns shared chroma). */
    for (unsigned y = 0; y < height; y++) {
        unsigned first = pitch, last = 0;
        for (unsigned x = 0; x < pitch; x += 2) {
            uint64_t at = (uint64_t)y * pitch + x;
            if (!mask[at] && !mask[at + 1]) {
                continue;
            }
            first = MIN(first, x); last = x + 2;
            if (mask[at]) {
                if (!planar) {
                    alphas[at] = (alphas[at] * (samples - mask[at]) + samples / 2) / samples;
                }
                if (mask[at] == samples) {
                    if (planar) {
                        colors[at] = 0;
                        alphas[at] = alphas[at + 1] = 128; /* UV, no alpha */
                    } else {
                        colors[at * 2] = 0; colors[at * 2 + 2] = 128;
                        colors[at * 2 + 3] = 128;
                    }
                }
            }
            if (mask[at + 1]) {
                if (!planar) {
                    alphas[at + 1] = (alphas[at + 1] * (samples - mask[at + 1]) + samples / 2) / samples;
                }
                if (mask[at + 1] == samples) {
                    colors[at * color_bpp + 1] = 0;
                }
            }
        }
        if (last) {
            uint64_t off = (uint64_t)y * pitch + first;
            cpu_physical_memory_write(color + off * color_bpp, colors + off * color_bpp,
                                      (last - first) * color_bpp);
            cpu_physical_memory_write(alpha + off, alphas + off, last - first);
        }
    }
    return true;
}


bool graphics_render_path(NikonZ9State *s)
{
    /* Native 4020dc50 maps context quality 1200/1201/1202 to axis factors
     * 1/2/4 and 46/60 bits 0/4/8. 4020f300 adds bit1 for even-odd fills.
     * Use regular subpixel coverage; precise silicon sample locations and
     * linear-light blending remain unmeasured. Same functional RGBA8888 target
     * convention as image rendering. Native 4022318c packs premultiplied
     * R:G:B:A bytes MSB first in 47/c1; reconstruct straight color for the
     * existing color/blend pipeline (quantization is already in the word). */
    Z9Graphics *g = &s->graphics;
    static const uint32_t src_coeff[8] = {0, 0x10000, 0, 0x10000, 0, 0x10000, 0, 0};
    static const uint32_t over_coeff[8] = {0, 0x81100, 0, 0x81100, 0, 0x81100, 1, 0x80100};
    bool over = !memcmp(&g->config48[0x780], over_coeff, sizeof(over_coeff));
    unsigned x0 = g->config47[0xe0] >> 16, y0 = g->config47[0xe0] & 0xffff;
    unsigned x1 = g->config47[0xe1] >> 16, y1 = g->config47[0xe1] & 0xffff;
    unsigned pitch = g->config48[0x21] >> 16;
    bool zero_mode = g->config47[0xc0] == 0 && !(g->config47[0xc1] & 0xffffff00U);
    /* ZR MENU emits constant-paint c0=10000 with transparent c1=0
     * on Y+UV (71). Reuse the image renderer's measured plane layout.
     * Use the existing zero-paint coverage/conversion only;
     * the validated paint-mode and converted-zero checks still apply.
     * Black-alpha paint also uses the retained forward/inverse YUV
     * converters; general colored YYUV paths remain unsupported. */
    bool zero_yuva = !(g->config47[0xc1] & 0xffffff00U) &&
                     ((g->config48[0x21] & 0xffff) == 0x72 ||
                      (g->config48[0x21] & 0xffff) == 0x71);
    unsigned pixel_bpp = zero_yuva ? ((g->config48[0x21] & 0xffff) == 0x71 ? 1 : 2) : 4;
    unsigned stride = pitch * pixel_bpp;
    unsigned surface_height;
    unsigned quality = g->config46[0x60];
    unsigned axis = 1U << ((quality >> 2) & 3);
    unsigned samples = axis * axis;
    if (!graphics_surface_height(g, g->path_direction, y0, y1, &surface_height)) {
        return false;
    }
    unsigned last_row = MAX(graphics_surface_row(g->path_direction, surface_height, y0),
                            graphics_surface_row(g->path_direction, surface_height, y1));
    uint64_t bytes = (uint64_t)last_row * stride + (x1 + 1) * pixel_bpp, target;
    uint32_t color = g->config47[0xc1];
    uint8_t rgba[4] = {0, 0, 0, color & 255}, converted[4];
    /* Native ordinary stroke after the glyph batch also retains the 3c
     * value left by a completed path. It does not re-upload 70=1. Geometry,
     * paint, target and shader still need their normal validations below. */
    if (!g->path_pending || (g->config46[0x70] != 1 &&
        !(g->config46[0x70] == 0x3c && g->path_jobs)) ||
        (quality & ~0xeU) || (quality & 0xcU) == 0xcU ||
        (g->config47[0xc0] != 0x10000 && !zero_mode) || g->config48[0x610] != 8 ||
        g->config48[0x611] != 3 || g->config48[0x4b1] != 0 ||
        !graphics_color_ready(g) || g->config47[0xdf] != 1 ||
        ((g->config48[0x21] & 0xffff) != 3 && !zero_yuva) || g->config48[0x23] != g->config48[0x21] ||
        g->config48[0x20] != g->config48[0x22] || x0 > x1 || y0 > y1 ||
        pitch < x1 + 1 || bytes > 64 * MiB ||
        (!over && memcmp(&g->config48[0x780], src_coeff, sizeof(src_coeff))) ||
        (!zero_yuva && !graphics_dma_address(s, g->config48[0x20], bytes, &target))) {
        return false;
    }
    for (unsigned c = 0; c < 3; c++) {
        unsigned v = extract32(color, 24 - c * 8, 8);
        if (v > rgba[3]) {
            return false;
        }
        rgba[c] = rgba[3] ? (v * 255 + rgba[3] / 2) / rgba[3] : 0;
    }
    graphics_color_pixel(g, rgba, converted);
    if (zero_yuva && (converted[0] || converted[1] || converted[2] ||
                     (uint64_t)pitch * surface_height > 32 * MiB)) {
        return false;
    }
    /* Most menu glyphs occupy only a few rows of a full-screen target. */
    double min_y = y1 + 1, max_y = y0;
    for (unsigned i = 0; i < g->path_edge_count; i++) {
        min_y = MIN(min_y, MIN(g->path_edges[i].y0, g->path_edges[i].y1));
        max_y = MAX(max_y, MAX(g->path_edges[i].y0, g->path_edges[i].y1));
    }
    unsigned first_y = (unsigned)MAX((double)y0, MIN((double)y1 + 1, floor(min_y)));
    unsigned end_y = (unsigned)MAX((double)y0, MIN((double)y1 + 1, ceil(max_y)));
    uint64_t window_offset = 0, window_bytes = 0;
    if (!zero_yuva && first_y < end_y) {
        unsigned a = graphics_surface_row(g->path_direction, surface_height, first_y);
        unsigned b = graphics_surface_row(g->path_direction, surface_height, end_y - 1);
        window_offset = (uint64_t)MIN(a, b) * stride;
        window_bytes = (uint64_t)(MAX(a, b) - MIN(a, b)) * stride + (x1 + 1) * 4;
    }
    g_autofree uint8_t *buffer = g_try_malloc0(zero_yuva ? (uint64_t)pitch * surface_height :
                                             MAX(window_bytes, 1));
    g_autofree uint8_t *coverage = g_try_malloc0(pitch);
    g_autofree Z9PathCrossing *crossings = g_new(Z9PathCrossing, g->path_edge_count);
    g_autofree Z9PathActiveEdge *starts = g_new(Z9PathActiveEdge, g->path_edge_count);
    g_autofree Z9PathActiveEdge *active = g_new(Z9PathActiveEdge, g->path_edge_count);
    if (!buffer || !coverage) {
        return false;
    }
    if (window_bytes) {
        cpu_physical_memory_read(target + window_offset, buffer, window_bytes);
    }
    unsigned start_count = 0, next_start = 0, active_count = 0;
    for (unsigned i = 0; i < g->path_edge_count; i++) {
        const Z9PathEdge *e = &g->path_edges[i];
        double lo = MIN(e->y0, e->y1), hi = MAX(e->y0, e->y1);
        if (lo < hi && lo < end_y && hi > first_y) {
            starts[start_count++] = (Z9PathActiveEdge) {lo, hi, i};
        }
    }
    qsort(starts, start_count, sizeof(*starts), graphics_edge_start_compare);
    uint64_t pixels = 0, covered_samples = 0, partial_pixels = 0;
    for (unsigned y = first_y; y < end_y; y++) {
        memset(coverage + x0, 0, x1 - x0 + 1);
        for (unsigned sy = 0; sy < axis; sy++) {
            unsigned count = 0;
            double cy = y + (sy + 0.5) / axis;
            unsigned kept = 0;
            for (unsigned i = 0; i < active_count; i++) {
                if (cy < active[i].max_y) {
                    active[kept++] = active[i];
                }
            }
            active_count = kept;
            while (next_start < start_count && starts[next_start].min_y <= cy) {
                Z9PathActiveEdge edge = starts[next_start++];
                if (cy >= edge.max_y) {
                    continue;
                }
                /* Preserve descriptor order before crossing sort, including
                 * coincident edges. Samples and intersection math are unchanged. */
                unsigned lo = 0, hi = active_count;
                while (lo < hi) {
                    unsigned mid = lo + (hi - lo) / 2;
                    if (active[mid].index < edge.index) {
                        lo = mid + 1;
                    } else {
                        hi = mid;
                    }
                }
                memmove(active + lo + 1, active + lo, (active_count - lo) * sizeof(*active));
                active[lo] = edge;
                active_count++;
            }
            for (unsigned i = 0; i < active_count; i++) {
                const Z9PathEdge *e = &g->path_edges[active[i].index];
                crossings[count++] = (Z9PathCrossing) {
                    e->x0 + (cy - e->y0) * (e->x1 - e->x0) / (e->y1 - e->y0),
                    e->y1 > e->y0 ? 1 : -1,
                };
            }
            qsort(crossings, count, sizeof(*crossings), graphics_crossing_compare);
            int winding = 0;
            for (unsigned i = 0; i + 1 < count; i++) {
                winding += crossings[i].winding;
                if (g->path_kind != 2 && (quality & 2) ? !(winding & 1) : !winding) {
                    continue;
                }
                /* Clamp before integer conversion, including off-screen geometry. */
                unsigned begin = (unsigned)MAX((double)x0 * axis,
                    MIN((double)(x1 + 1) * axis, ceil(crossings[i].x * axis - 0.5)));
                unsigned end = (unsigned)MAX((double)x0 * axis,
                    MIN((double)(x1 + 1) * axis, ceil(crossings[i + 1].x * axis - 0.5)));
                for (unsigned sx = begin; sx < end; sx++) {
                    coverage[sx / axis]++;
                }
            }
        }
        unsigned row = graphics_surface_row(g->path_direction, surface_height, y);
        for (unsigned x = x0; x <= x1; x++) {
            unsigned k = coverage[x];
            if (!k) {
                continue;
            }
            pixels++;
            covered_samples += k;
            partial_pixels += k < samples;
            if (zero_yuva) {
                buffer[(uint64_t)row * pitch + x] = k;
                continue;
            }
            uint8_t *b = buffer + (uint64_t)row * stride + x * 4 - window_offset;
            /* Apply coverage to the blended premultiplied result, including
             * uncovered destination for SRC. Store straight RGBA as before. */
            unsigned denom = samples * (over ? 255 : 1);
            unsigned source_weight = k * (over ? 255 : 1);
            unsigned keep = over ? denom - converted[3] * k : samples - k;
            unsigned alpha = converted[3] * source_weight + b[3] * keep;
            for (unsigned c = 0; c < 3; c++) {
                uint64_t v = (uint64_t)converted[c] * converted[3] * source_weight +
                             (uint64_t)b[c] * b[3] * keep;
                b[c] = alpha ? (v + alpha / 2) / alpha : 0;
            }
            b[3] = (alpha + denom / 2) / denom;
        }
    }
    if (zero_yuva) {
        if (!graphics_black_path_yuva(s, buffer, pitch, surface_height, samples, over, converted[3], &target)) {
            return false;
        }
    } else if (window_bytes) {
        cpu_physical_memory_write(target + window_offset, buffer, window_bytes);
    }
    g->path_pending = false;
    g->path_jobs++;
    g->path_pixels += pixels;
    g->path_covered_samples += covered_samples;
    g->path_partial_pixels += partial_pixels;
    g->path_samples_per_axis = axis;
    g->path_target = target;
    fprintf(stderr, "Z9_GRAPHICS_PATH job=%" PRIu64 " target=%" PRIx64
            " edges=%u pixels=%" PRIu64 " color=%08x mode=%s samples_per_axis=%u partial_pixels=%" PRIu64
            "; functional path rasterization\n", g->path_jobs, target, g->path_edge_count,
            pixels, color, g->path_kind == 2 ? "stroke" : "fill", axis, partial_pixels);
    return true;
}


bool graphics_init48(unsigned reg, uint32_t value)
{
    /* Scalar context setup emitted by 40220bbc..402210bc. Only observed
     * setup values are modeled here; draw/start 640 and readback remain
     * separate operations, never generic register storage. */
    switch (reg) {
    case 0x710: return value == 0x40000301 || value == 0x40000001;
    case 0x410: return value == 3;
    case 0x7ff: case 0x71a: case 0x6c0: case 0x7e0:
    case 0x4a0: case 0x4f0: case 0x310: case 0x352:
    case 0x701: case 0x702: case 0xb08: case 0x481: case 0x4d1:
        return value == 0;
    default: return false;
    }
}


bool graphics_init46(unsigned reg, uint32_t value)
{
    /* Original context work-buffer configuration, native 4020d324 onward.
     * These stores do not execute the engines using the buffers. */
    switch (reg) {
    case 0x40: case 0x4a: return value <= 1;
    case 0x42: case 0x43: case 0x44: case 0x45: return value <= 0x1fff;
    case 0x6f: return value == 0x110a || value == 0x120a110a;
    case 0x47: return value == 0xf;
    /* Native 4020dc50(mode, flags): mode 0 emits 70=1, 60=8;
     * mode 1 emits 70=0, 60=48 for the observed quality value 8.
     * Retain the mode only. Unsupported geometry remains rejected, and
     * the image renderer explicitly requires its measured mode. */
    case 0x60: return value == 8 || value == 0x48;
    case 0x70: return value <= 1;
    case 0x61: case 0x71: return value == 0;
    case 0x66: return value == 0x8fff;
    case 0x67: return value == 0x200;
    case 0x68: case 0x69: case 0x6a: case 0x6c: case 0x6d: case 0x6e:
    case 0x74: case 0x75: case 0x76:
        return value >= 0x40000000 && !(value & 0x1f);
    default: return false;
    }
}


bool graphics_commit(NikonZ9State *s)
{
    Z9Graphics *g = &s->graphics;
    unsigned op = g->header >> 24;
    unsigned packet_reg = (g->header >> 12) & 0xfff;
    bool clear_packet = op == 0x48 && (packet_reg == 0xb10 || packet_reg == 0xb07 ||
                        packet_reg == 0xb00 || packet_reg == 0xb09 || packet_reg == 0x80a || packet_reg == 0x80b);
    if (g->clear_phase && !clear_packet) {
        return false; /* incomplete native clear sequence cannot report idle */
    }
    if (g->inline_path_phase &&
        !(g->header == (0xa0000000 | (g->inline_path_end << 7)) ||
          (g->header == 0xa8000000 && g->image_selector == g->inline_path_end))) {
        return false; /* nonempty inline geometry is not implemented */
    }
    if (s->graphics_image_model && (g->header & 0xf7c0007f) == 0xa0000000) {
        unsigned selector = (g->header >> 7) & 0x7fff;
        if (g->image_pending || g->path_pending) {
            return false;
        }
        if (g->header == 0xa8000000 && g->image_selector == 0x123b) {
            /* Functional setup transaction observed at 4023ff60. It
             * prepares an empty image geometry queue, not pixel output. */
            g->image_initialized = true;
            g->image_control[0] = g->image_control[1] = UINT32_MAX;
            g->path_controls[0] = g->path_controls[1] = false;
            g->path_paint_mask = 0;
            g->path_paint_valid = 0;
            g->path_glyph = false;
            g->path_direction = 0;
        } else if (g->header == 0xa8000000 && s->graphics_path_model &&
                   g->image_initialized && (g->image_selector == 0x5e5 ||
                    (g->image_selector == 0xe73 &&
                     object_dynamic_cast(OBJECT(s), MACHINE_TYPE_NAME("nikon-zr-lab"))))) {
            /* Original 40226acc with segment/coordinate counts zero emits
             * exactly 5e5,A8,5ec,A8. Clear prior edges now, but do not queue
             * or finish a draw before its matching end and 46/4a commit.
             * ZR 4022b214 branches directly from segment count <1 at
             * 4022b31c to 4022c1d4, emitting e73,A8,e85,A8 instead.
             * Nonempty inline streams remain unsupported. */
            /* Native390 also emits the exact empty5e5/A8/5ec/A8
             * pair after a stroked glyph, with resident stroke program2.
             * Its own paint must be present. Clear stale edges now; the
             * matching end and draw still own zero-pixel completion. */
            if (g->inline_path_phase || !g->path_controls[0] ||
                (g->path_kind != 1 && g->path_kind != 2) ||
                /* Native400 constructs an empty fill path immediately
                 * after a stroked glyph. Both paints are resident while
                 * the selected mask is fill1 and the previous shader is
                 * stroke2. No vertex consumes the previous shader's paint;
                 * require a valid selected paint, not the stale shader bit.
                 * Nonempty queue validation and end/draw ownership stay strict. */
                !(g->path_paint_valid & g->path_paint_mask & 3) || !g->path_program) {
                return false;
            }
            g->path_edge_count = 0;
            g->inline_path_phase = 1;
            g->inline_path_end = g->image_selector == 0xe73 ? 0xe85 : 0x5ec;
        } else if (g->header == 0xa8000000 && s->graphics_path_model &&
                   g->image_initialized && (g->image_selector == 0x5ec ||
                    (g->image_selector == 0xe85 &&
                     object_dynamic_cast(OBJECT(s), MACHINE_TYPE_NAME("nikon-zr-lab"))))) {
            if (g->inline_path_phase != 1 || g->image_selector != g->inline_path_end) {
                return false;
            }
            g->inline_path_phase = 0;
            g->inline_path_end = 0;
            g->path_pending = true; /* valid empty work, pixel count is zero */
            g->path_descriptors++;
        } else if (g->header == 0xa8000000 && s->graphics_path_model && g->image_initialized) {
            /* Original Z9 4020f0ec/402406c4 style selectors, independently
             * varied in stroke-parameters-001. A8 commits configuration,
             * never a draw or completion. Retain across matrix uploads. */
            switch (g->image_selector) {
            case 0x7cd: g->stroke_cap = 0; g->stroke_cap_valid = true; break;
            case 0x7d0: g->stroke_cap = 1; g->stroke_cap_valid = true; break;
            case 0x7ca: g->stroke_cap = 2; g->stroke_cap_valid = true; break;
            case 0x935: g->stroke_join = 0; g->stroke_join_valid = true; break;
            case 0x937: g->stroke_join = 1; g->stroke_join_valid = true; break;
            case 0x939: g->stroke_join = 2; g->stroke_join_valid = true; break;
            default: return false;
            }
        } else if (!(g->header & 0x08000000) &&
                   (selector == 0x123b || (g->image_initialized &&
                    (selector == 0x8d9 || selector == 0x8ca || selector == 0x281 ||
                     (s->graphics_path_model && (selector == 0x97f || selector == 0x93b ||
                      selector == 0x826 || selector == 0x7df ||
                      selector == 0x5e5 || selector == 0x5ec ||
                      ((selector == 0xe73 || selector == 0xe85) &&
                       object_dynamic_cast(OBJECT(s), MACHINE_TYPE_NAME("nikon-zr-lab"))) ||
                      selector == 0x7cd || selector == 0x7d0 || selector == 0x7ca ||
                      selector == 0x935 || selector == 0x937 || selector == 0x939)))))) {
            g->image_selector = selector;
        } else {
            return false;
        }
    } else if (s->graphics_image_model && op == 0x80) {
        if (!g->image_initialized || g->image_pending || g->path_pending) {
            return false;
        }
        if (g->image_selector == 0x8d9 && g->wanted == 1 &&
            (g->payload[0] == 1 || g->payload[0] == 0x80000001)) {
            g->image_control[0] = g->payload[0];
        } else if (g->image_selector == 0x8ca && g->wanted == 1 && g->payload[0] == 0) {
            g->image_control[1] = g->payload[0];
        } else if (s->graphics_path_model && g->image_selector == 0x826 && g->wanted == 5) {
            /* Native glyph batch 40233c04, captured with separate current
             * origin, glyph origin and matrix variations. Other flags and
             * glyph image/paint variants remain unsupported. This uploads
             * geometry state; no pixels or completion are produced here. */
            uint32_t matrix[9];
            if (g->payload[2] || g->payload[3] ||
                (g->payload[4] != 1 && g->payload[4] != 0x80000001)) {
                return false;
            }
            for (unsigned i = 0; i < 2; i++) {
                float value = graphics_float(g->payload[i]);
                if (!isfinite(value) || fabsf(value) > 32768) {
                    return false;
                }
            }
            for (unsigned row = 0; row < 3; row++) {
                memcpy(&matrix[row * 3], &g->vectors[0xc4 + row * 4], 12);
            }
            for (unsigned i = 0; i < 9; i++) {
                float value = graphics_float(matrix[i]);
                if (!isfinite(value) || fabsf(value) > 8192) {
                    return false;
                }
            }
            if (graphics_float(matrix[6]) != 0 || graphics_float(matrix[7]) != 0 ||
                graphics_float(matrix[8]) != 1) {
                return false;
            }
            /* A following glyph may reuse the preceding paint upload.
             * Do not inherit ordinary-path paint on the first glyph. */
            if (!g->path_glyph) {
                g->path_paint_mask = 0;
                g->path_controls[1] = false;
            }
            memcpy(g->path_matrix, matrix, sizeof(matrix));
            memcpy(g->glyph_translation, g->payload, sizeof(g->glyph_translation));
            g->path_glyph = true;
            g->path_direction = g->payload[4];
            g->path_controls[0] = true;
        } else if (s->graphics_path_model && g->wanted == 1 &&
                   ((g->image_selector == 0x97f &&
                     (g->payload[0] == 1 || g->payload[0] == 0x80000001)) ||
                    ((g->image_selector == 0x93b ||
                      (g->image_selector == 0x7df && g->path_glyph)) &&
                     g->payload[0] && !(g->payload[0] & ~3U)))) {
            /* Measured native control uploads. Retain their parameter
             * matrices; these controls do not execute or complete work. */
            bool paint = g->image_selector == 0x93b || g->image_selector == 0x7df;
            if (paint) {
                /* Native241 switches a fill-only glyph back to an ordinary
                 * stroke without re-uploading d8/dc. Glyph draw selection
                 * does not invalidate the other resident paint matrix. */
                g->path_paint_valid |= g->payload[0];
                /* 40223a14 uploads fill d0/d4; 40223de4 uploads stroke
                 * d8/dc. 4022449c commits bits 1/2 or their union. */
                for (unsigned mode = 0; mode < 2; mode++) {
                    if (g->payload[0] & (1U << mode)) {
                        for (unsigned row = 0; row < 2; row++) {
                            memcpy(&g->path_paint_matrix[mode][row * 3],
                                   &g->vectors[0xd0 + mode * 8 + row * 4], 12);
                        }
                    }
                }
                if (g->image_selector == 0x7df) {
                    /* Original API fill-only/stroke-only/combined produce
                     * 1/2/3 here, followed by the corresponding E/C work. */
                    g->path_paint_mask = g->payload[0];
                } else {
                    g->path_paint_mask |= g->payload[0];
                }
            } else {
                g->path_glyph = false;
                g->path_direction = g->payload[0];
                for (unsigned row = 0; row < 3; row++) {
                    memcpy(&g->path_matrix[row * 3], &g->vectors[0xac + row * 4], 12);
                }
            }
            g->path_controls[paint] = true;
        } else if (g->image_selector == 0x281 && g->wanted == 5 && g->payload[4] == 7) {
            for (unsigned i = 0; i < 2; i++) {
                float n = graphics_float(g->payload[i]);
                float inv = graphics_float(g->payload[i + 2]);
                if (!isfinite(n) || n < 1 || n > 8192 || n != floorf(n) || inv != 1.0f / n) {
                    return false;
                }
            }
            memcpy(g->image_geometry, g->payload, sizeof(g->image_geometry));
            for (unsigned row = 0; row < 3; row++) {
                memcpy(&g->image_matrix[row * 3], &g->vectors[0xb8 + row * 4], 12);
            }
            g->image_pending = true;
        } else {
            return false;
        }
    } else if (op == 0x42) {
        /* Original 402692d0 emits consecutive parameter writes; keep the
         * data bank. Rendering/dispatch opcodes are separately unsupported. */
        unsigned start = (g->header >> 12) & 0xfff;
        if (g->wanted > ARRAY_SIZE(g->parameters) - start) {
            return false;
        }
        memcpy(&g->parameters[start], g->payload, g->wanted * 4);
    } else if (op == 0x43) {
        /* 4026d198/d224 address four-component parameter slots with
         * (slot << 14), then stream raw words. 4026d2cc encodes readback
         * as (slot << 2) plus a component. Preserve bits, including floats;
         * these parameters do not execute a primitive on their own. */
        unsigned start = (g->header >> 12) & 0xfff;
        memcpy(&g->vectors[start], g->payload, g->wanted * 4);
    } else if (op == 0x45) {
        unsigned reg = (g->header >> 12) & 0xfff;
        /* 40220b18..40220b8c: context setup. The 45/1c execution
         * request used by 40269944 is deliberately not accepted. */
        if (!((s->graphics_image_model && g->payload[0] == 0 &&
               ((reg == 0x1c && g->image_selector) || (reg == 0xf8 && g->image_initialized))) ||
              (reg >= 0x308 && reg <= 0x30c) ||
              (reg == 0x3c && g->payload[0] == 1) ||
              (reg == 0xc && g->payload[0] == 0))) {
            return false;
        }
        g->config45[reg] = g->payload[0];
    } else if (op == 0x46) {
        unsigned reg = (g->header >> 12) & 0xfff;
        if (reg == 0x41 && g->payload[0] == 0) {
            /* Native 4023b880 appends this before 48/0=1, then waits for
             * bit24. The image producer also inserts it while geometry is
             * queued. Record that ordering; do not signal completion or
             * render before the rest of the image parameters arrive. */
            if (g->image_pending) {
                g->image_syncs++;
            } else if (!g->path_pending) {
                g->empty_engine_syncs++;
            }
        } else {
            for (unsigned i = 0; i < g->wanted; i++) {
                unsigned r = reg + i;
                uint32_t v = g->payload[i];
                if (!graphics_init46(r, v) &&
                    !(s->graphics_path_model && ((r == 0x60 && !(v & ~0xeU) && (v & 0xcU) != 0xcU) ||
                      (r == 0x70 && v == 0x3c && g->path_jobs &&
                       !g->path_pending && !g->image_pending)))) {
                    return false;
                }
            }
        }
        if (reg == 0x4a && g->payload[0] == 1) {
            if ((g->image_pending && g->path_pending) ||
                (g->image_pending && !graphics_render_image(s)) ||
                (g->path_pending && !graphics_render_path(s))) {
                return false;
            }
        }
        memcpy(&g->config46[reg], g->payload, g->wanted * 4);
    } else if (op == 0x47) {
        unsigned reg = (g->header >> 12) & 0xfff;
        /* 4020e848..e938 emits clip origin, inclusive extent (w-1,h-1)
         * and enable. Coordinates use a bounded 13-bit lab subset here;
         * no rectangle is rendered by these state packets. */
        if (!((s->graphics_image_model &&
               (((reg == 0x72 || reg == 0x73) && g->payload[0] > 0 && g->payload[0] <= 8192) ||
                (reg == 0x75 && g->payload[0] == 0) || reg == 0xc1 ||
                (reg == 0xc0 && g->payload[0] == 0x10004))) ||
              (s->graphics_path_model && (reg == 0xc1 ||
               (reg == 0xc0 && (g->payload[0] == 0x10000 || g->payload[0] == 0)))) ||
              (reg == 0xdf && g->payload[0] <= 1) ||
              ((reg == 0xe0 || reg == 0xe1) &&
               !(g->payload[0] & ~UINT32_C(0x1fff1fff))))) {
            return false;
        }
        g->config47[reg] = g->payload[0];
    } else if (op == 0x48) {
        /* Original 40220750/774 and 4026b538; parameters, not start. */
        unsigned reg = (g->header >> 12) & 0xfff;
        unsigned bank, index;
        if (s->graphics_clear_model && clear_packet) {
            if (!graphics_clear_packet(s, reg)) {
                return false;
            }
        } else if (s->graphics_image_model && g->wanted > 1) {
            if (reg == 0x201 && g->wanted == 9) {
                for (unsigned i = 0; i < 9; i++) {
                    if (g->payload[i] > 0xfff) {
                        return false;
                    }
                }
                g->color_matrix_valid = true;
            } else if (reg == 0x20a && g->wanted == 3) {
                if (g->payload[0] || g->payload[1] || g->payload[2]) {
                    return false;
                }
                g->color_offset_valid = true;
            } else if (reg == 0x780 && g->wanted == 8) {
                static const uint32_t coeff[][8] = {
                    {0, 0x10000, 0, 0x10000, 0, 0x10000, 0, 0},
                    {0, 0x81100, 0, 0x81100, 0, 0x81100, 1, 0x80100},
                };
                if (memcmp(g->payload, coeff[0], 32) && memcmp(g->payload, coeff[1], 32)) {
                    return false;
                }
            } else if ((reg == 0x901 || reg == 0x911) && g->wanted == 9) {
                for (unsigned i = 0; i < 9; i++) {
                    if (g->payload[i] > 0x7ff) {
                        return false;
                    }
                }
                if (reg == 0x901) {
                    g->yuv_forward_valid = true;
                } else {
                    g->yuv_inverse_valid = true;
                }
            } else if (reg == 0x740 && g->wanted == 4) {
                for (unsigned i = 0; i < 4; i++) {
                    if (g->payload[i]) {
                        return false;
                    }
                }
            } else {
                return false;
            }
            memcpy(&g->config48[reg], g->payload, g->wanted * 4);
        } else if (reg == 0x10 && g->payload[0] == 0) {
            g->param10 = g->payload[0];
        } else if (reg == 0x11 && !(g->payload[0] & ~UINT32_C(0x30001))) {
            g->param11 = g->payload[0];
        } else if (reg == 0x30 &&
                   (graphics_table_range(g->payload[0], 1, &bank, &index) ||
                    (s->graphics_image_model && graphics_color_range(g->payload[0], 1, &bank, &index)))) {
            g->table_address = g->payload[0];
        } else if (reg == 0 && g->payload[0] == 1) {
            /* 4026b498(0,1,2) waits for bit24 after this command.
             * Earlier accepted packets are synchronously committed.
             * An unsupported draw faults the stream before this point. */
            if (g->image_pending || g->path_pending) {
                return false; /* queued geometry cannot manufacture finish */
            }
            g->barriers++;
            g->pending |= 0x01000000;
        } else if (graphics_init48(reg, g->payload[0]) ||
                   (s->graphics_image_model &&
                    object_dynamic_cast(OBJECT(s), MACHINE_TYPE_NAME("nikon-zr-lab")) &&
                    (((reg == 0x351 || reg == 0x7f0 || reg == 0x790 || reg == 0x4c2) &&
                      g->payload[0] == 0) || (reg == 0x710 && g->payload[0] == 0x40000201) ||
                     (reg == 0x71a && g->payload[0] == 1))) ||
                   (s->graphics_clear_model &&
                    /* Original 402144b8 descriptor+8 auxiliary addresses,
                     * and format/pitch setup for a two-plane clear. Image
                     * draw support is separately validated at its commit. */
                    (((reg == 0x2a || reg == 0x2b) &&
                      g->payload[0] >= 0x40000000 && !(g->payload[0] & 3)) ||
                     ((reg == 0x21 || reg == 0x23) &&
                      (g->payload[0] & 0xffff) == 0x72 &&
                      (g->payload[0] >> 16) > 0 && (g->payload[0] >> 16) <= 8192))) ||
                   (s->graphics_path_model &&
                    ((reg == 0x4b1 && g->payload[0] == 0) ||
                     (reg == 0x610 && g->payload[0] == 8) ||
                     (reg == 0x611 && g->payload[0] == 3))) ||
                   (s->graphics_image_model &&
                    ((reg == 0 && g->payload[0] == 0) || graphics_image48(reg, g->payload[0])))) {
            g->config48[reg] = g->payload[0];
        } else {
            return false;
        }
    } else if (op == 0x49) {
        unsigned bank, index;
        if (graphics_table_range(g->table_address, g->wanted, &bank, &index)) {
            memcpy(&g->tables[bank][index], g->payload, g->wanted * 4);
        } else if (s->graphics_image_model &&
                   graphics_color_range(g->table_address, g->wanted, &bank, &index)) {
            for (unsigned i = 0; i < g->wanted; i++) {
                uint32_t value = g->payload[i];
                int end = (value & 0xfff) + sextract32(value, 12, 12);
                if ((bank < 3 && value > 0xfff) ||
                    (bank >= 3 && (value > 0xffffff || end < 0 || end > 4096))) {
                    return false;
                }
            }
            memcpy(&g->color_tables[bank][index], g->payload, g->wanted * 4);
            memset(&g->color_written[bank][index], true, g->wanted * sizeof(bool));
        } else {
            return false;
        }
        g->table_words += g->wanted;
        g->table_address += g->wanted;
    } else {
        return false;
    }
    g->packets++;
    if (!s->raw_pipeline_model || g->packets <= 64 || !(g->packets & 4095)) {
    fprintf(stderr, "Z9_GRAPHICS_PACKET op=%x words=%u table_address=%x packets=%" PRIu64
            "; packet committed, no direct GIC\n", op, g->wanted, g->table_address, g->packets);
    }
    g->header = g->wanted = g->received = 0;
    g->trailer = false;
    return true;
}


bool graphics_consume(NikonZ9State *s, uint32_t word)
{
    Z9Graphics *g = &s->graphics;
    if (!g->header) {
        unsigned count = word & 0xfff;
        if (s->graphics_image_model && (word & 0xf7c0007f) == 0xa0000000) {
            g->header = word;
            g->wanted = g->received = 0;
            g->trailer = !!(s->graphics_config18 & 1);
            return g->trailer || graphics_commit(s);
        }
        /* 4026b3d4: 48 opcode, 12-bit register index, 12-bit length.
         * 4026b538: 49 opcode, length; 491000/readback stays unknown. */
        if (!(((word >> 24) == 0x42 && count &&
               count <= 4096 - ((word >> 12) & 0xfff)) ||
              ((word >> 24) == 0x43 && count && !(word & 0x3000) &&
               count <= 4096 - ((word >> 12) & 0xfff)) ||
              ((word >> 24) == 0x45 && count == 1) ||
              ((word >> 24) == 0x46 && count == 1 &&
               (((word >> 12) & 0xfff) < 0x80)) ||
              word == 0x46042004 ||
              ((word >> 24) == 0x47 && count == 1) ||
              ((word >> 24) == 0x48 && count == 1) ||
              (s->graphics_clear_model && (word == 0x48b10005 || word == 0x48b07002)) ||
              (s->graphics_image_model && (word == 0x48780008 || word == 0x48740004 ||
               word == 0x48201009 || word == 0x4820a003 ||
               word == 0x48901009 || word == 0x48911009 ||
               word == 0x80000001 || word == 0x80000005)) ||
              ((word & 0xfffff000) == 0x49000000 && count))) {
            return false;
        }
        g->header = word;
        g->wanted = count;
        g->received = 0;
        g->trailer = !!(s->graphics_config18 & 1);
        return true;
    }
    if (g->received < g->wanted) {
        g->payload[g->received++] = word;
        if (g->received < g->wanted || g->trailer) {
            return true;
        }
    } else if (!g->trailer || word != 0xdecaface) {
        return false;
    }
    return graphics_commit(s);
}


bool graphics_secondary_commit(NikonZ9State *s)
{
    Z9Graphics *g = &s->graphics;
    if (g->header2 == 0x2000) {
        if (!zr_secondary_resample(s)) {
            fprintf(stderr, "ZR_SECONDARY_REJECT geometry=");
            for (unsigned i = 0; i < 10; i++) {
                fprintf(stderr, "%s%08x", i ? "," : "", g->geometry2[i]);
            }
            fprintf(stderr, " source=%08x layout=%08x crop=%08x,%08x target=%08x"
                    " color_mode=%x pending=%x ring=%u primary=%x\n",
                    g->config48[0x4b2], g->config48[0x4b3], g->config48[0x4c3],
                    g->config48[0x4c4], g->config48[0x20], g->config48[0x200],
                    g->pending, g->ring_pending, g->header);
            return false;
        }
    } else if (g->header2 == 0xd000) {
        /* 4026cbd8: acknowledge bit28, issue d000, poll that pending bit.
         * All earlier supported parameter packets have actually committed. */
        g->pending |= 0x10000000;
        g->fences2++;
    } else {
        g->regs2[g->header2 >> 16] = g->payload2;
    }
    g->packets2++;
    fprintf(stderr, "Z9_GRAPHICS_SECONDARY header=%08x data=%08x packets=%" PRIu64
            " pending=%x; packet committed\n", g->header2, g->payload2, g->packets2, g->pending);
    g->phase2 = 0;
    g->header2 = g->payload2 = 0;
    return true;
}


bool graphics_secondary_consume(NikonZ9State *s, uint32_t word)
{
    Z9Graphics *g = &s->graphics;
    if (!g->phase2) {
        if (word != 0xd000 && !(word == 0x2000 && s->zr_secondary_resample_model) &&
            !((word & 0xffff) == 0xb000 && (word >> 16) < 8)) {
            return false;
        }
        g->header2 = word;
        g->geometry2_received = 0;
        g->trailer2 = !!(s->graphics_config18 & 2);
        g->phase2 = word == 0xd000 ? 2 : 1;
        if (word != 0xd000 || g->trailer2) {
            return true;
        }
    } else if (g->phase2 == 1) {
        if (g->header2 == 0x2000) {
            g->geometry2[g->geometry2_received++] = word;
            if (g->geometry2_received < 10) {
                return true;
            }
        } else {
            g->payload2 = word;
        }
        g->phase2 = 2;
        if (g->trailer2) {
            return true;
        }
    } else if (!g->trailer2 || word != 0xdecaface) {
        return false;
    }
    return graphics_secondary_commit(s);
}


bool graphics_dma_address(NikonZ9State *s, uint32_t local,
                                 uint64_t bytes, uint64_t *physical)
{
    /* 402e51d0 uses read ports b4..b9, original table 43de697c maps
     * those to group15 slots 0,2,..10 in its sole (lower) bank. */
    if (!s->bus_window_fixture || !bytes) {
        return false;
    }
    for (unsigned entry = 0; entry < 12; entry += 2) {
        uint64_t *w = s->bus_windows[15][1][entry];
        uint32_t start = w[0] & 0xffffffc0;
        uint32_t span = -(uint32_t)(w[1] & 0xffffffc0);
        if (local >= start && (uint64_t)local - start < span &&
            bytes <= span - ((uint64_t)local - start)) {
            *physical = ((UINT64_C(0x800000000) +
                          (w[2] & UINT64_C(0xfffffffc0))) &
                         UINT64_C(0xfffffffc0)) + local - start;
            return dma_ram_range(s, *physical, bytes);
        }
    }
    /* ZR's original menu clear at 5ffd6000 spans the 60000000 slot
     * boundary. The captured native mappings are physically contiguous.
     * Renderers use one RAM range, so accept a multi-slot request only
     * after checking every covered segment and its physical continuity.
     * Preserve the existing single-slot lookup above, including failures.
     * Gaps, discontinuities, local wrap and non-RAM remain unsupported. */
    if (bytes > (UINT64_C(1) << 32) - local) {
        return false;
    }
    uint64_t cursor = local, remaining = bytes, first = 0;
    for (unsigned segment = 0; remaining && segment < 6; segment++) {
        bool found = false;
        for (unsigned entry = 0; entry < 12; entry += 2) {
            uint64_t *w = s->bus_windows[15][1][entry];
            uint32_t start = w[0] & 0xffffffc0;
            uint32_t span = -(uint32_t)(w[1] & 0xffffffc0);
            if (cursor < start || cursor - start >= span) {
                continue;
            }
            uint64_t address = ((UINT64_C(0x800000000) +
                (w[2] & UINT64_C(0xfffffffc0))) & UINT64_C(0xfffffffc0)) + cursor - start;
            uint64_t chunk = MIN(remaining, span - (cursor - start));
            if (!segment) {
                first = address;
            } else if (address != first + cursor - local) {
                return false;
            }
            if (!dma_ram_range(s, address, chunk)) {
                return false;
            }
            remaining -= chunk;
            cursor += chunk;
            found = true;
            break;
        }
        if (!found) {
            return false;
        }
    }
    if (!remaining && dma_ram_range(s, first, bytes)) {
        *physical = first;
        return true;
    }
    return false;
}


bool graphics_submit(NikonZ9State *s, uint32_t count)
{
    Z9Graphics *g = &s->graphics;
    uint64_t ring, command;
    uint8_t descriptor[8];
    /* Original 40222ffc publishes one 8-byte descriptor, then writes +78=1.
     * +74=31 selects 32 slots. Unsupported modes/counts remain strict. */
    if (count != 1 || g->config74 != 31 || g->ring_fault || g->fault ||
        g->ring_pending || (g->buffer70 & 7) ||
        !graphics_dma_address(s, g->buffer70, 32 * 8, &ring)) {
        goto reject;
    }
    g->last_ring_phys = ring + g->ring_head * 8;
    if (address_space_read(&address_space_memory, g->last_ring_phys,
                           MEMTXATTRS_UNSPECIFIED, descriptor, 8) != MEMTX_OK) {
        goto reject;
    }
    g->last_descriptor[0] = ldl_le_p(descriptor);
    g->last_descriptor[1] = ldl_le_p(descriptor + 4);
    g->descriptor_reads++;
    g->descriptor_words = 0;
    if (s->graphics_path_model && s->graphics_image_model &&
        (g->last_descriptor[0] == 0xe0000000 || g->last_descriptor[0] == 0xc0000000)) {
        bool program = g->last_descriptor[0] == 0xe0000000;
        unsigned bytes = program ? 96 : 16;
        if (g->header || g->queued || g->path_pending || g->image_pending || g->clear_phase ||
            g->inline_path_phase ||
            (g->last_descriptor[1] >> 30) != 1 ||
            !graphics_dma_address(s, g->last_descriptor[1] << 2, bytes, &command)) {
            goto reject;
        }
        g->last_command_phys = command;
        if (program) {
            /* Functional binding for two captured E descriptor prefixes.
             * Common header followed by native fill/stroke dispatch table.
             * 96 is the validated prefix, NOT a claimed program extent or
             * decoded ISA. Other program bindings remain strict. */
            uint8_t raw[96];
            /* Fingerprints identify local programs without embedding their bytes. */
            static const char *const fingerprints[2] = {
                "c7a2d85834969d4ed236b979c78d07f4478814ea15614a1f965bd71962b9d394",
                "f7b11e4c7f46b46b927a8ee15476061eb325c12b69ee03c31a2e28da5ee1b9d8",
            };
            cpu_physical_memory_read(command, raw, sizeof(raw));
            g_autofree char *fingerprint = g_compute_checksum_for_data(
                G_CHECKSUM_SHA256, raw, sizeof(raw));
            unsigned mode;
            for (mode = 0; mode < ARRAY_SIZE(fingerprints); mode++) {
                if (!strcmp(fingerprint, fingerprints[mode])) {
                    break;
                }
            }
            if (mode == ARRAY_SIZE(fingerprints)) {
                goto reject;
            }
            g->path_kind = 1U << mode;
            g->path_program = command;
        } else if (!graphics_path_queue(s, command)) {
            goto reject;
        }
        g->descriptor_words = bytes / 4; /* validated root, not program extent */
        goto complete;
    }
    /* Provisioned command-buffer limit 4096 words; the observed native
     * buffers contain 1024 words. Never allocate/consume an unbounded count. */
    if (g->last_descriptor[0] >= 4096 ||
        (g->last_descriptor[1] >> 30) != 1 ||
        !graphics_dma_address(s, g->last_descriptor[1] << 2,
                              ((uint64_t)g->last_descriptor[0] + 1) * 4, &command)) {
        goto reject;
    }
    g->last_command_phys = command;
    g->ring_pending = 1;
    for (unsigned i = 0; i <= g->last_descriptor[0]; i++) {
        uint8_t word[4];
        if (address_space_read(&address_space_memory, command + i * 4,
                               MEMTXATTRS_UNSPECIFIED, word, 4) != MEMTX_OK ||
            !graphics_fifo_write(s, ldl_le_p(word))) {
            goto reject;
        }
        g->descriptor_words++;
    }
complete:
    g->ring_pending = 0;
    g->ring_head = (g->ring_head + 1) & 31;
    g->descriptors++;
    g->pending |= 0x800; /* original ring-space wait mask at 40223040 */
    fprintf(stderr, "Z9_GRAPHICS_DMA ring=%" PRIx64 " command=%" PRIx64
            " words=%u descriptors=%" PRIu64 "; command bytes consumed\n",
            g->last_ring_phys, command, g->descriptor_words, g->descriptors);
    return true;
reject:
    g->ring_fault = true;
    fprintf(stderr, "Z9_GRAPHICS_DMA_REJECT ring=%" PRIx64 " command=%" PRIx64
            " descriptor=%08x/%08x consumed=%u; no descriptor completion\n",
            g->last_ring_phys, g->last_command_phys, g->last_descriptor[0],
            g->last_descriptor[1], g->descriptor_words);
    return false;
}
