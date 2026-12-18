// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"

void z63_live_begin(Z63LiveHeader *l)
{
    qatomic_set(&l->seq, l->seq + 1);
    smp_wmb();
}

void z63_live_end(Z63LiveHeader *l)
{
    l->host_ns = g_get_real_time() * 1000;
    smp_wmb();
    qatomic_set(&l->seq, l->seq + 1);
}

void z63_scanout_live(Z63Scanout *s, const uint32_t *px,
                             unsigned w, unsigned h)
{
    Z63LiveHeader *l = s->live;
    uint32_t *dst;
    size_t bytes = (size_t)w * h * 4;

    if (!l) {
        return;
    }
    qatomic_set(&l->frames, s->frames_fetched);
    if (bytes > Z63_LIVE_CAPACITY) {
        if (!s->live_too_big_reported) {
            s->live_too_big_reported = true;
            error_report("Z63_SCANOUT: a %ux%u frame does not fit scanout-live's "
                         "%u bytes; the file keeps the last one that did",
                         w, h, Z63_LIVE_CAPACITY);
        }
        return;
    }
    dst = (uint32_t *)((uint8_t *)l + Z63_LIVE_HEADER);
    if (l->width == w && l->height == h && !l->note[0] &&
        !memcmp(dst, px, bytes)) {
        return;
    }
    z63_live_begin(l);
    l->width = w;
    l->height = h;
    l->note[0] = 0;
    memcpy(dst, px, bytes);
    z63_live_end(l);
}

Z63LiveHeader *z63_live_open(const char *path, uint32_t capacity,
                                    const char *option)
{
    size_t size = Z63_LIVE_HEADER + capacity;
    Z63LiveHeader *l;
#ifdef _WIN32
    /* The file is the contract with the reader outside QEMU, so the mapping
     * has to be of the file, not of the pagefile. No munmap: the process owns
     * the view for its whole life, as it does on POSIX. */
    HANDLE fh = CreateFileA(path, GENERIC_READ | GENERIC_WRITE,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    HANDLE sec;

    if (fh == INVALID_HANDLE_VALUE) {
        error_report("%s: cannot make '%s': win32 error %lu", option, path,
                     GetLastError());
        exit(1);
    }
    sec = CreateFileMappingA(fh, NULL, PAGE_READWRITE,
                             (DWORD)((uint64_t)size >> 32), (DWORD)size, NULL);
    if (!sec) {
        error_report("%s: cannot map '%s': win32 error %lu", option, path,
                     GetLastError());
        exit(1);
    }
    l = MapViewOfFile(sec, FILE_MAP_WRITE, 0, 0, size);
    CloseHandle(sec);
    CloseHandle(fh);
    if (!l) {
        error_report("%s: cannot view '%s': win32 error %lu", option, path,
                     GetLastError());
        exit(1);
    }
    memset(l, 0, size);
#else
    int fd;

    fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0644);
    if (fd < 0 || ftruncate(fd, size) < 0) {
        error_report("%s: cannot make '%s': %s", option, path,
                     strerror(errno));
        exit(1);
    }
    l = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (l == MAP_FAILED) {
        error_report("%s: cannot map '%s': %s", option, path,
                     strerror(errno));
        exit(1);
    }
#endif
    l->header_bytes = Z63_LIVE_HEADER;
    l->capacity = capacity;
    smp_wmb();
    memcpy(l->magic, "Z63LIVE1", 8);
    return l;
}

void z63_scanout_refuse(Z63Scanout *s, const char *fmt, ...)
{
    va_list ap;
    char *msg;

    va_start(ap, fmt);
    msg = g_strdup_vprintf(fmt, ap);
    va_end(ap);

    /* Report each distinct reason once: the firmware programs this block in
     * stages and every stage would otherwise print on every frame. */
    if (!s->refused || strcmp(s->refused, msg)) {
        g_free(s->refused);
        s->refused = msg;
        error_report("Z63_SCANOUT: no frame -- %s", msg);
        if (s->live) {
            z63_live_begin(s->live);
            pstrcpy(s->live->note, sizeof(s->live->note), msg);
            z63_live_end(s->live);
        }
    } else {
        g_free(msg);
    }
}

bool z63_scanout_latch(Z63Scanout *s)
{
    uint32_t *r = s->disp->unit_regs[s->unit];

    /* Until a slot is enabled there is no frame to keep, so follow the
     * registers; after that, only a request moves the latch. */
    if (s->latched && !r[0x2684 / 4] &&
        (s->layer[(Z63_DISP_R_ROIEN - 0x2400) / 4] & 0x3ff)) {
        return false;
    }
    memcpy(s->layer, &r[0x2400 / 4], sizeof(s->layer));
    s->latched = true;
    return true;
}

void z63_scanout_pick(Z63Scanout *s)
{
    int best = -1, sized = -1;

    for (unsigned u = 0; u < Z63_SCANOUT_UNITS; u++) {
        uint32_t *r = s->disp->unit_regs[u];
        unsigned mode = r[Z63_DISP_R_OUTMODE / 4] & 1;
        uint32_t w = r[(mode ? Z63_DISP_R_W1 : Z63_DISP_R_W0) / 4];
        uint32_t h = r[(mode ? Z63_DISP_R_H1 : Z63_DISP_R_H0) / 4];

        if (!w || !h) {
            continue;
        }
        if (sized < 0) {
            sized = u;
        }
        if (best < 0 && (r[Z63_DISP_R_ROIEN / 4] & 0x3ff)) {
            best = u;
        }
    }
    if (best < 0) {
        best = sized;
    }
    if (best >= 0 && (unsigned)best != s->unit) {
        s->unit = best;
        s->latched = false;
        error_report("Z63_SCANOUT: following display unit %u (resource "
                     "0x%x, 0x%x)", s->unit, 0x1c7 + s->unit,
                     0x15480000 + s->unit * 0x4000);
    }
}

void z63_scanout_dump(Z63Scanout *s, const uint32_t *px,
                             unsigned w, unsigned h)
{
    g_autofree char *tmp = NULL;
    g_autofree uint8_t *rgb = NULL;
    FILE *f;

    if (!s->dump || (s->frames++ % 30)) {
        return;
    }
    tmp = g_strdup_printf("%s.tmp", s->dump);
    rgb = g_malloc((size_t)w * h * 3);
    for (size_t i = 0; i < (size_t)w * h; i++) {
        rgb[i * 3] = px[i] >> 16;
        rgb[i * 3 + 1] = px[i] >> 8;
        rgb[i * 3 + 2] = px[i];
    }
    f = fopen(tmp, "wb");
    if (!f) {
        return;
    }
    fprintf(f, "P6\n%u %u\n255\n", w, h);
    fwrite(rgb, 3, (size_t)w * h, f);
    fclose(f);
    rename(tmp, s->dump);
}

hwaddr z63_scanout_phys(uint64_t bus, uint64_t len)
{
    if (bus >> 34 == 3) {
        bus -= 0x400000000ULL;
    }
    if (bus < Z63_DRAM_BASE || bus + len > Z63_DRAM_BASE + Z63_DRAM_SIZE) {
        return 0;
    }
    return bus;
}

bool z63_scanout_yuva(Z63Scanout *s, unsigned slot, uint64_t base,
                             unsigned sw, unsigned sh, unsigned stride,
                             unsigned dx0, unsigned dy0, unsigned w,
                             unsigned h, uint32_t *dst)
{
    unsigned o = Z63_DISP_R_ALPHA_LO + 8 * slot;
    uint64_t abus = z63_disp_reg(s, o) |
                    ((uint64_t)(z63_disp_reg(s, o + 4) & 0xf) << 32);
    unsigned astride = z63_disp_reg(s, Z63_DISP_R_ASTRIDE + 4 * slot) & 0xffff;
    hwaddr color = z63_scanout_phys(base, (uint64_t)stride * sh);
    hwaddr alpha = z63_scanout_phys(abus, (uint64_t)astride * sh);
    g_autofree uint8_t *crow = NULL, *arow = NULL;
    int m[9];

    if (!color || !alpha || stride < sw * 2 || astride < sw || (sw & 1)) {
        z63_scanout_refuse(s, "slot %u, format 6: colour %#" PRIx64 " stride "
                           "%u, alpha %#" PRIx64 " stride %u, width %u -- not "
                           "a pair of planes in DRAM", slot, base, stride,
                           abus, astride, sw);
        return false;
    }
    for (unsigned r = 0; r < 3; r++) {
        uint32_t word = z63_disp_reg(s, Z63_DISP_R_MATRIX + 4 * r);

        for (unsigned c = 0; c < 3; c++) {
            m[r * 3 + c] = (int8_t)(word >> (c * 8));
        }
    }
    crow = g_malloc(stride);
    arow = g_malloc(astride);
    for (unsigned y = 0; y < sh && dy0 + y < h; y++) {
        cpu_physical_memory_read(color + (uint64_t)y * stride, crow, stride);
        cpu_physical_memory_read(alpha + (uint64_t)y * astride, arow, astride);
        for (unsigned x = 0; x < sw && dx0 + x < w; x++) {
            const uint8_t *pair = crow + (x & ~1u) * 2;
            int in[3] = { pair[x & 1], pair[2] - 128, pair[3] - 128 };
            unsigned a = arow[x];
            uint32_t *out = &dst[(dy0 + y) * w + dx0 + x];
            uint32_t below = *out, px = 0;

            for (unsigned r = 0; r < 3; r++) {
                int v = CLAMP((m[r * 3] * in[0] + m[r * 3 + 1] * in[1] +
                               m[r * 3 + 2] * in[2] + 32) >> 6, 0, 255);
                unsigned b = (below >> (16 - 8 * r)) & 0xff;

                px |= (uint32_t)((v * a + b * (255 - a) + 127) / 255)
                      << (16 - 8 * r);
            }
            *out = px;
        }
    }
    return true;
}

bool z63_scanout_video(Z63Scanout *s, unsigned w, unsigned h,
                              uint32_t *dst)
{
    uint32_t fmt = z63_disp_reg(s, 0x200) & 31;
    uint32_t size = z63_disp_reg(s, 0x208);
    unsigned vw = size & 0xffff, vh = (size >> 16) & 0x3fff;
    unsigned ys = z63_disp_reg(s, 0x250) & 0xffff;
    unsigned cs = z63_disp_reg(s, 0x254) & 0xffff;
    uint64_t ybus = z63_disp_reg(s, 0x210) |
                    ((uint64_t)(z63_disp_reg(s, 0x214) & 0xf) << 32);
    uint64_t cbus = z63_disp_reg(s, 0x230) |
                    ((uint64_t)(z63_disp_reg(s, 0x234) & 0xf) << 32);
    hwaddr yp, cp;
    g_autofree uint8_t *yrow = NULL, *crow = NULL;
    g_autofree char *why = NULL;

    if ((z63_disp_reg(s, 0x100) & 3) != 3) {
        return false;                           /* not enabled: black */
    }
    yp = z63_scanout_phys(ybus, (uint64_t)ys * vh);
    cp = z63_scanout_phys(cbus, (uint64_t)cs * ((vh + 1) / 2));
    if (fmt != 4) {
        why = g_strdup_printf("format %u (+0x200), not 4", fmt);
    } else if (!vw || !vh || (vw & 1) || ys < vw || cs < vw || !yp || !cp) {
        why = g_strdup_printf("%ux%u, strides %u/%u, Y %#" PRIx64 " C %#"
                              PRIx64 " -- not a pair of planes in DRAM",
                              vw, vh, ys, cs, ybus, cbus);
    }
    if (why) {
        if (!s->video_refused || strcmp(s->video_refused, why)) {
            error_report("Z63_SCANOUT: direct input enabled but not drawn: "
                         "%s", why);
            g_free(s->video_refused);
            s->video_refused = g_steal_pointer(&why);
        }
        return false;
    }
    yrow = g_malloc(ys);
    crow = g_malloc(cs);
    for (unsigned y = 0; y < vh && y < h; y++) {
        cpu_physical_memory_read(yp + (uint64_t)y * ys, yrow, ys);
        if (!(y & 1)) {
            cpu_physical_memory_read(cp + (uint64_t)(y / 2) * cs, crow, cs);
        }
        for (unsigned x = 0; x < vw && x < w; x++) {
            int vy = yrow[x];
            int vu = crow[x & ~1u] - 128, vv = crow[(x & ~1u) + 1] - 128;
            int r = CLAMP(vy + ((359 * vv + 128) >> 8), 0, 255);
            int g = CLAMP(vy - ((88 * vu + 183 * vv + 128) >> 8), 0, 255);
            int b = CLAMP(vy + ((454 * vu + 128) >> 8), 0, 255);

            dst[y * w + x] = (uint32_t)r << 16 | (uint32_t)g << 8 | b;
        }
    }
    if (!s->video_reported) {
        s->video_reported = true;
        error_report("Z63_SCANOUT: direct input (live view) under the slots "
                     "-- %ux%u NV12, Y %#" PRIx64 " C %#" PRIx64 ", strides "
                     "%u/%u", vw, vh, ybus, cbus, ys, cs);
    }
    s->frames_video++;
    return true;
}

void z63_scanout_update(void *opaque)
{
    Z63Scanout *s = opaque;
    DisplaySurface *surf;
    unsigned mode, w, h, fmt, enable, slot, drawn = 0;
    unsigned ox, oy;
    uint32_t *dst;

    z63_scanout_pick(s);
    mode = z63_disp_reg(s, Z63_DISP_R_OUTMODE) & 1;
    w = z63_disp_reg(s, mode ? Z63_DISP_R_W1 : Z63_DISP_R_W0);
    h = z63_disp_reg(s, mode ? Z63_DISP_R_H1 : Z63_DISP_R_H0);

    if (!w || !h || w > 4096 || h > 4096) {
        z63_scanout_refuse(s, "output size is %ux%u (mode %u, from +%#x/+%#x)",
                           w, h, mode,
                           mode ? Z63_DISP_R_W1 : Z63_DISP_R_W0,
                           mode ? Z63_DISP_R_H1 : Z63_DISP_R_H0);
        return;
    }
    if ((z63_disp_reg(s, Z63_DISP_R_CONTROL) & 3) != 3) {
        z63_scanout_refuse(s, "the output is not running (+%#x is %#x)",
                           Z63_DISP_R_CONTROL,
                           z63_disp_reg(s, Z63_DISP_R_CONTROL));
        return;
    }
    enable = z63_disp_reg(s, Z63_DISP_R_ROIEN) & 0x3ff;
    if (!enable) {
        z63_scanout_refuse(s, "no ROI slot is enabled (+%#x is 0)",
                           Z63_DISP_R_ROIEN);
        return;
    }
    fmt = z63_disp_reg(s, Z63_DISP_R_FORMAT) & 7;
    if (fmt != 0 && fmt != 2 && fmt != 6) {
        z63_scanout_refuse(s, "pixel format %u (+%#x) is not one of the "
                           "three established (0, 2, 6)", fmt,
                           Z63_DISP_R_FORMAT);
        return;
    }
    /*
     * The output LUT stage (+0x1530 bits 0 and 8; the three RGB tables and
     * two common tables in LUT RAM, nikon-z63-display.h) is not applied.
     * DECLARED CHOICE: this used to refuse the frame. ../z9-qemu's scanout
     * does not apply it either; ../n-research/z8-qemu has an opt-in model
     * of it that its own notes call a hypothesis. A frame without it shows
     * what the planes hold, before the panel's gamma; say so once.
     */
    if (z63_disp_reg(s, Z63_DISP_R_OUTLUT) && !s->lut_reported) {
        s->lut_reported = true;
        error_report("Z63_SCANOUT: output LUT enable at +%#x is %#x; that "
                     "stage is not applied (see nikon-z63-scanout.h)",
                     Z63_DISP_R_OUTLUT, z63_disp_reg(s, Z63_DISP_R_OUTLUT));
    }

    if (s->width != w || s->height != h) {
        qemu_console_resize(s->con, w, h);
        s->width = w;
        s->height = h;
    }
    surf = qemu_console_surface(s->con);
    if (!surf || surface_format(surf) != PIXMAN_x8r8g8b8) {
        return;
    }
    if (s->back_size != (size_t)w * h) {
        s->back_size = (size_t)w * h;
        s->back = g_renew(uint32_t, s->back, s->back_size);
    }
    dst = s->back;
    memset(dst, 0, (size_t)w * h * 4);
    z63_scanout_video(s, w, h, dst);

    z63_disp_pair(z63_disp_reg(s, Z63_DISP_R_ORIGIN), &ox, &oy);

    for (slot = 0; slot < Z63_DISP_SLOTS; slot++) {
        unsigned sw, sh, px, py, stride, y;
        uint64_t base;
        g_autofree uint8_t *row = NULL;

        if (!(enable & (1u << slot))) {
            continue;
        }
        z63_disp_pair(z63_disp_reg(s, Z63_DISP_R_ROIEXT + 4 * slot), &sw, &sh);
        z63_disp_pair(z63_disp_reg(s, Z63_DISP_R_PLACE + 4 * slot), &px, &py);
        stride = z63_disp_reg(s, Z63_DISP_R_STRIDE + 4 * slot) & 0xffff;
        if (slot == 0) {
            base = z63_disp_reg(s, Z63_DISP_R_ADDR0_LO) |
                   ((uint64_t)z63_disp_reg(s, Z63_DISP_R_ADDR0_HI) << 32);
        } else {
            unsigned o = Z63_DISP_R_ADDRN_LO + 8 * (slot - 1);

            base = z63_disp_reg(s, o) | ((uint64_t)z63_disp_reg(s, o + 4) << 32);
        }
        if (!sw || !sh || !stride || !base) {
            z63_scanout_refuse(s, "slot %u is enabled but incomplete: "
                               "%ux%u, stride %u, address %#" PRIx64,
                               slot, sw, sh, stride, base);
            continue;
        }

        if (fmt == 6) {
            if (z63_scanout_yuva(s, slot, base, sw, sh, stride, ox + px,
                                 oy + py, w, h, dst)) {
                drawn++;
            }
            continue;
        }
        row = g_malloc(stride);
        for (y = 0; y < sh; y++) {
            unsigned dy = oy + py + y, x;

            if (dy >= h) {
                break;
            }
            cpu_physical_memory_read(base + (uint64_t)y * stride, row, stride);
            for (x = 0; x < sw; x++) {
                unsigned dx = ox + px + x;
                uint32_t p;

                if (dx >= w) {
                    break;
                }
                if (fmt == 0) {
                    /* bytes R, G, B, A -- the selectors at +0x2210 are
                     * 03020100 for this format in the Z 8 work. */
                    if ((x + 1) * 4 > stride) {
                        break;
                    }
                    p = ((uint32_t)row[x * 4 + 0] << 16) |
                        ((uint32_t)row[x * 4 + 1] << 8) |
                        row[x * 4 + 2];
                } else {
                    /* little-endian u16 0xABGR, four bits per channel */
                    uint16_t v;

                    if ((x + 1) * 2 > stride) {
                        break;
                    }
                    v = row[x * 2] | ((uint16_t)row[x * 2 + 1] << 8);
                    p = (((uint32_t)(v & 0xf) * 0x11) << 16) |
                        (((uint32_t)((v >> 4) & 0xf) * 0x11) << 8) |
                        ((uint32_t)((v >> 8) & 0xf) * 0x11);
                }
                dst[dy * w + dx] = p;
            }
        }
        drawn++;
    }

    if (drawn > 1 && !s->multi_slot_reported) {
        s->multi_slot_reported = true;
        error_report("Z63_SCANOUT: %u ROI slots are enabled at once. They are "
                     "drawn in index order with no blending and no scaling, "
                     "so this shows what the planes contain, not what the "
                     "panel would show.", drawn);
    }
    if (drawn) {
        if (!s->first_frame_reported) {
            s->first_frame_reported = true;
            error_report("Z63_SCANOUT: first frame -- %ux%u mode %u format %u,"
                         " %u slot(s), slot 0 at %#" PRIx64 " stride %u",
                         w, h, mode, fmt, drawn,
                         z63_disp_reg(s, Z63_DISP_R_ADDR0_LO) |
                         ((uint64_t)z63_disp_reg(s, Z63_DISP_R_ADDR0_HI) << 32),
                         z63_disp_reg(s, Z63_DISP_R_STRIDE) & 0xffff);
        }
        g_free(s->refused);
        s->refused = NULL;
        s->frames_fetched++;
        memcpy(surface_data(surf), dst, (size_t)w * h * 4);
        z63_scanout_dump(s, dst, w, h);
        z63_scanout_live(s, dst, w, h);
        dpy_gfx_update_full(s->con);
    }
}

void z63_scanout_tick(void *opaque)
{
    Z63Scanout *s = opaque;
    Z63DispWin *u = &s->disp->unit[s->unit];
    uint64_t before = s->frames_fetched;
    bool latched;

    z63_scanout_pick(s);
    u = &s->disp->unit[s->unit];
    latched = z63_scanout_latch(s);
    z63_scanout_update(s);
    if ((z63_disp_reg(s, Z63_DISP_R_CONTROL) & 3) == 3) {
        u->words[Z63_DISP_R_PEND0 / 4] |= 1;
        if (s->frames_fetched != before) {
            u->words[Z63_DISP_R_PEND0 / 4] |= 0x10000;
            if (latched) {
                u->words[Z63_DISP_R_LAYERREQ / 4] = 0;
            }
        }
        z63_disp_irq_update(u);
    }
    timer_mod(s->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                        Z63_SCANOUT_PERIOD_NS);
}

void z63_scanout_refresh(void *opaque)
{
}

void z63_scanout_init(Z63Display *disp, Z63Scanout *s,
                             const char *dump, const char *live)
{
    s->disp = disp;
    s->dump = g_strdup(dump);
    if (live && *live) {
        s->live = z63_live_open(live, Z63_LIVE_CAPACITY, "scanout-live");
    }
    /* No DeviceState: this board builds its blocks as plain memory regions
     * rather than as qdev devices, and the console does not need one. */
    s->con = graphic_console_init(NULL, 0, &z63_scanout_ops, s);
    /* Until the firmware programs a size, the console is the Z 8's mode-0
     * geometry so there is a window to look at; the first update replaces it
     * with whatever the registers actually say. */
    qemu_console_resize(s->con, 1024, 682);
    s->width = 1024;
    s->height = 682;

    s->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, z63_scanout_tick, s);
    timer_mod(s->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                        Z63_SCANOUT_PERIOD_NS);
}
