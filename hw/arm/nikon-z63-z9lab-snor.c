// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


void graphics_color_pixel(Z9Graphics *g, const uint8_t *in, uint8_t *out)
{
    /* Functional color chain: byte-indexed 12-bit input LUT, signed Q10
     * matrix, piecewise output LUT. The knots come from the ROM identity
     * table at 41ed9584. Stage ordering, interpolation/rounding and flag8's
     * association with this grid remain model assumptions, not GPU traces.
     * Only the observed all-stages mode (15) with zero offsets is supported.
     * The separate ROM sRGB and pure-power tables preclude adding an implicit
     * sRGB affine correction to every output table. Alpha is preserved. */
    static const unsigned knots[33] = {
        0, 1, 2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64, 96, 128, 192,
        256, 384, 512, 768, 1024, 1280, 1536, 1792, 2048, 2304,
        2560, 2816, 3072, 3328, 3584, 3840, 4096,
    };
    memcpy(out, in, 4);
    if (!g->config48[0x200]) {
        return;
    }
    for (unsigned c = 0; c < 3; c++) {
        double v = 0;
        for (unsigned k = 0; k < 3; k++) {
            v += sextract32(g->config48[0x201 + c * 3 + k], 0, 12) *
                 (double)g->color_tables[k][in[k]] / 1024.0;
        }
        v = MIN(4096.0, MAX(0.0, v));
        unsigned segment = 0;
        while (segment < 31 && v >= knots[segment + 1]) {
            segment++;
        }
        uint32_t entry = g->color_tables[c + 3][segment];
        double value = (entry & 0xfff) + sextract32(entry, 12, 12) *
                       (v - knots[segment]) / (knots[segment + 1] - knots[segment]);
        out[c] = MIN(255, MAX(0, (int)floor(value / 16.0 + 0.5)));
    }
}


bool graphics_surface_height(Z9Graphics *g, uint32_t direction,
                                    unsigned y0, unsigned y1, unsigned *height)
{
    /* Original CPU setup 4023f254 uses cfb0=1 for negative row pitch.
     * Native image 8d9, path 97f and solid glyph 826 put !cfb0 in bit31.
     * 4020dc50 uploads target height to 43/12c. Use that same convention
     * for this functional GPU model; this is not decoded shader execution.
     * Reject missing/nonintegral height, never infer height from a clip. */
    float h = graphics_float(g->vectors[0x12c]);
    if ((direction != 1 && direction != 0x80000001) || !isfinite(h) ||
        h < 1 || h > 8192 || h != floorf(h) || y0 > y1 || y1 >= h) {
        return false;
    }
    *height = h;
    return true;
}


void graphics_yuv_encode(Z9Graphics *g, const uint8_t rgba[2][4], uint8_t *out)
{
    /* CPU 40250718's integer specialization for control=4e4e0002:
     * Y0,Y1,U,V with the first pixel's chroma. Applying CPU arithmetic
     * to the GPU output is a functional contract, not silicon precision. */
    for (unsigned p = 0; p < 2; p++) {
        for (unsigned row = 0; row < (p ? 1 : 3); row++) {
            int v = 0;
            for (unsigned c = 0; c < 3; c++) {
                v += (sextract32(g->config48[0x901 + row * 3 + c], 0, 11) * rgba[p][c]) >> 6;
            }
            out[row ? row + 1 : p] = CLAMP(graphics_yuv_round(v, 4) + (row ? 128 : 0), 0, 255);
        }
    }
}


bool graphics_clear_packet(NikonZ9State *s, unsigned reg)
{
    /* Native 40217190, captured at 4021779c: B10 geometry, B07 packed
     * color/mask, B00 start, then the measured B09/80a/80b sequence.
     * Functional 32-bit / 16-bit / 8-bit raw fill, not a general blitter or cache
     * model. ROM 41608988 maps one byte to e2, two to e1, three to e3;
     * the default four-byte path uses e0. A raw element uses the low
     * bpp bytes of the packed color. Z9 menu-return streams also use e1
     * for zero luma and 8080 chroma clears. Physical GPU semantics beyond
     * this functional fill remain unverified. */
    Z9Graphics *g = &s->graphics;
    if (reg == 0xb10 && g->wanted == 5) {
        unsigned width = (g->payload[3] & 0xffff) + 1;
        unsigned height = (g->payload[3] >> 16) + 1;
        unsigned stride = width + (g->payload[4] >> 16);
        unsigned bpp = g->payload[0] == 0x010000e2 ? 1 :
                       g->payload[0] == 0x010000e1 ? 2 : 4;
        uint64_t address, bytes = ((uint64_t)(height - 1) * stride + width) * bpp;
        if (g->clear_phase || g->path_pending || g->image_pending ||
            (g->payload[0] != 0x010000e0 && g->payload[0] != 0x010000e1 &&
             g->payload[0] != 0x010000e2) || g->payload[1] ||
            (g->payload[2] & (bpp - 1)) || (g->payload[4] & 0xffff) ||
            width > 8192 || height > 8192 || stride > 8192 || bytes > 64 * MiB ||
            !graphics_dma_address(s, g->payload[2], bytes, &address)) {
            return false;
        }
        memcpy(g->clear_geometry, g->payload, sizeof(g->clear_geometry));
        g->clear_phase = 1;
    } else if (reg == 0xb07 && g->wanted == 2) {
        if (g->clear_phase != 1 || g->payload[1] ||
            (g->clear_geometry[0] == 0x010000e2 && g->payload[0] > 0xff)) {
            return false; /* channel/write-mask semantics not measured */
        }
        g->clear_color = g->payload[0];
        g->clear_phase = 2;
    } else if (reg == 0xb00 && g->wanted == 1 && g->payload[0] == 1) {
        if (g->clear_phase != 2) {
            return false;
        }
        unsigned width = (g->clear_geometry[3] & 0xffff) + 1;
        unsigned height = (g->clear_geometry[3] >> 16) + 1;
        unsigned bpp = g->clear_geometry[0] == 0x010000e2 ? 1 :
                       g->clear_geometry[0] == 0x010000e1 ? 2 : 4;
        unsigned stride = (width + (g->clear_geometry[4] >> 16)) * bpp;
        uint64_t target, bytes = (uint64_t)(height - 1) * stride + width * bpp;
        if (!graphics_dma_address(s, g->clear_geometry[2], bytes, &target)) {
            return false;
        }
        g_autofree uint8_t *row = g_try_malloc(width * bpp);
        if (!row) {
            return false;
        }
        for (unsigned x = 0; x < width; x++) {
            if (bpp == 4) {
                stl_le_p(row + x * 4, g->clear_color);
            } else if (bpp == 2) {
                stw_le_p(row + x * 2, g->clear_color);
            } else {
                row[x] = g->clear_color;
            }
        }
        for (unsigned y = 0; y < height; y++) {
            cpu_physical_memory_write(target + (uint64_t)y * stride, row, width * bpp);
        }
        g->clear_target = target;
        g->clear_jobs++;
        g->clear_pixels += (uint64_t)width * height;
        g->clear_phase = 3;
        fprintf(stderr, "Z9_GRAPHICS_CLEAR job=%" PRIu64 " target=%" PRIx64
                " size=%ux%u stride=%u bpp=%u color=%08x; functional raw fill\n",
                g->clear_jobs, target, width, height, stride, bpp, g->clear_color);
    } else if (reg == 0xb09 && g->wanted == 1) {
        static const uint32_t sequence[3] = {0x01030200, 0x01010000, 0x01010100};
        if (g->clear_phase < 3 || g->clear_phase > 5 ||
            g->payload[0] != sequence[g->clear_phase - 3]) {
            return false;
        }
        g->clear_phase++;
    } else if (reg == 0x80a && g->wanted == 1 && g->payload[0] == 0x80000000 &&
               g->clear_phase == 6) {
        g->clear_phase = 7;
    } else if (reg == 0x80b && g->wanted == 1 && g->payload[0] == 0 &&
               g->clear_phase == 7) {
        g->clear_phase = 0;
    } else {
        return false;
    }
    memcpy(&g->config48[reg], g->payload, g->wanted * 4);
    return true;
}


uint32_t *usb_soc_word(NikonZ9State *s, hwaddr addr, unsigned size,
                              uint32_t *mask)
{
    /* Native 402b5618/564c index table a02808508: IDs 24/25/2b/2c.
     * Configuration RMW by 40c71c48/1cac/1b34 only. PHY status, DWC3
     * command processing and USB attachment are not inferred from this. */
    if (!s->bootstrap_fixtures || size != 4) {
        return NULL;
    }
    switch (addr) {
    case 0x17a00500: *mask = 0xf; return &s->usb_soc_config[0];
    case 0x17a00504: *mask = 0x120033; return &s->usb_soc_config[1];
    case 0x17a00600: *mask = 7; return &s->usb_soc_config[2];
    case 0x17a00604: *mask = 0x3120033; return &s->usb_soc_config[3];
    default: return NULL;
    }
}


uint32_t primary_empty_end_causes(uint32_t engines)
{
    /* 40caf270 subscriptions: logical 2 -> group0 bit15, 4 -> bit20.
     * These are separate from the forced-reset group2 stop causes. */
    return ((engines & 2) << 14) | ((engines & 4) << 18);
}


uint32_t *engine_150c_upper_word(NikonZ9State *s, hwaddr addr, unsigned size,
                                       uint32_t *mask)
{
    /* Native 40c1ebe0 and 40c1ec80 take the MMIO base from object+8.
     * Checkpoint126/trial001 executed 40c1ec4c at 150cc324, establishing
     * a second instance at 150cb000 (base+1324). Same setter offsets and
     * masks, separate storage. Physical bank identity is still unknown.
     * Packed configuration and six two-bank addresses only. No start,
     * status, data transfer, completion or IRQ inferred from retention. */
    if (!s->bootstrap_fixtures || size != 4 || (addr & 3)) {
        return NULL;
    }
    bool second = addr >= 0x150cb000 && addr < 0x150cd600;
    if (second) {
        addr -= 0x3000;
    }
    if (addr == 0x150c9704) {
        /* 40c1ee98 changes bit zero; 40c1d7c8 preserves old bits 3..31
         * and ORs three unmasked byte inputs into bits 0..9. Retain
         * only bits established by these writers, with no start semantics. */
        *mask = 0x3ff;
        return second ? &s->engine_150c_second_control : &s->engine_150c_upper_control;
    }
    if (addr >= 0x150c8000 && addr < 0x150c9d40) {
        unsigned off = addr - 0x150c8000;
        *mask = engine150c_primary_mask(off);
        if (*mask) {
            return second ? &s->engine_150c_second_primary[off / 4] :
                            &s->engine_150c_primary[off / 4];
        }
    }
    if (addr >= 0x150c9324 && addr <= 0x150c9344) {
        static const uint32_t masks[9] = {
            0x30103, 0x3fff, 0x3ff03ff, 0xff00ff, 0xff00ff,
            0xff00ff, 0xff, 0x300ff, 0xff01ff,
        };
        unsigned i = (addr - 0x150c9324) / 4;
        *mask = masks[i];
        return second ? &s->engine_150c_second_fields[i] : &s->engine_150c_upper_fields[i];
    }
    if (addr >= 0x150c9348 && addr <= 0x150c9434) {
        /* Native 40c1df40: two arrays of 48 halfwords and two 6-bit
         * parameters. 40c1dfa8/dffc pack the following bounded fields.
         * Retention only; these are not image buffers or completion. */
        static const uint32_t tail_masks[12] = {
            0x3f003f, UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX,
            0x1fff, 0x1fff3fff, 3, 1, 1, 0x3f, 0x1fff,
        };
        unsigned i = (addr - 0x150c9348) / 4;
        *mask = i < 48 ? UINT32_MAX : tail_masks[i - 48];
        return second ? &s->engine_150c_second_table[i] : &s->engine_150c_upper_table[i];
    }
    if (addr >= 0x150c9e00 && addr <= 0x150c9f0c) {
        /* 40c1e540 deinterleaves four channels into 17-word banks.
         * The final word in each bank contains only one halfword. */
        unsigned index = (addr - 0x150c9e00) / 4;
        *mask = index % 17 == 16 ? 0xffff : UINT32_MAX;
        return second ? &s->engine_150c_second_lut[index / 17][index % 17] :
                        &s->engine_150c_upper_lut[index / 17][index % 17];
    }
    if (addr >= 0x150ca000 && addr < 0x150ca600) {
        unsigned channel = (addr - 0x150ca000) / 0x100;
        unsigned off = addr & 0xff;
        if (off == 0) {
            /* 40cad3d0/3f8 use the same per-channel argument for the
             * address-bank setter and this one-bit selection (40c1ee28).
             * Retain selection only; selected-address readback +18/+1c
             * and actual engine execution remain unsupported. */
            *mask = 1;
            return second ? &s->engine_150c_second_bank[channel] : &s->engine_150c_upper_bank[channel];
        }
        if (off >= 8 && off <= 0x14) {
            *mask = off & 4 ? 0xf : UINT32_MAX;
            return second ? &s->engine_150c_second_addresses[channel][(off - 8) / 4] :
                            &s->engine_150c_upper_addresses[channel][(off - 8) / 4];
        }
    }
    if ((addr >= 0x150ce000 && addr < 0x150ce110) ||
        (addr >= 0x150ce400 && addr < 0x150ce510)) {
        unsigned unit = (addr - 0x150ce000) / 0x400;
        unsigned off = (addr - 0x150ce000) % 0x400;
        *mask = engine150ce_parameter_mask(off);
        if (*mask) {
            return &s->engine150ce_parameters[unit][off / 4];
        }
    }
    bool second_e = addr >= 0x150ce600 && addr <= 0x150ce654;
    if (second_e) {
        /* Checkpoint126/trial002: original 40c1b98c, object base
         * 150ce400, uses the same +200 byte-control setter. */
        addr -= 0x400;
    }
    if (addr >= 0x150ce200 && addr <= 0x150ce254) {
        /* Native 40c1b970/b9ac/ba88: byte controls, two banks of four
         * translated addresses and bank choice. +258 onward readback
         * is not configuration and remains unsupported. */
        unsigned off = addr - 0x150ce200;
        *mask = off == 0 || off == 8 ? 0xff : off == 4 ? 1 :
                off <= 0x14 ? 3 : off & 4 ? 0xf : UINT32_MAX;
        return second_e ? &s->engine_150ce_second_config[off / 4] :
                          &s->engine_150ce_config[off / 4];
    }
    if (addr >= 0x150d5000 && addr < 0x150d50a0) {
        /* Native 40c1c16c/1a4/1b8/1e4/2f8. 33 sparse packed words;
         * +0c is a separate result read and remains unsupported. */
        unsigned off = addr - 0x150d5000;
        *mask = 0;
        if (off <= 4) {
            *mask = 0x3fff3fff;
        } else if (off >= 0x10 && off <= 0x4c) {
            *mask = 0x1f1f1f1f;
        } else {
            switch (off) {
            case 0x50: *mask = 3; break;
            case 0x60: case 0x64: *mask = 0x1ff; break;
            case 0x68: *mask = 0x3fff; break;
            case 0x74: case 0x78: *mask = 0xfff0fff; break;
            case 0x7c: *mask = 0xff00ff; break;
            case 0x80: case 0x84: case 0x88: case 0x9c: *mask = 0x1f001f; break;
            case 0x8c: *mask = 0x1f1f1f1f; break;
            case 0x90: *mask = 0x3030001; break;
            case 0x94: *mask = 0x3ff; break;
            case 0x98: *mask = 1; break;
            }
        }
        if (*mask) {
            return &s->engine150d5_config[off / 4];
        }
    }
    if (addr >= 0x150d5100 && addr < 0x150d51c4) {
        /* Object197 in original initialized data at a0280d618. Masks
         * follow 40c1d1dc..40c1d4c0, including the two 17-halfword LUTs.
         * RMW word0 admits both unmasked input bytes (bits0..7/16..23);
         * preserved reserved bits cannot arise from the zeroed model.
         * +c4/+c8 results and stop/completion semantics remain strict. */
        static const uint32_t masks[] = {
            0xff00ff, 0x1fff3fff, 0x3fff00ff, 0x1f0003, 0x1fff, 0x1f, 0x3ff, 0x3ff,
            0x3070307, 0, 0, 0, 0x7fff, 0x7fff, 0x7fff, 0x1fff,
            0x1fff, 0x1fff, 0x3ff03ff, 0x3ff, 0xff, 0x70307, 0x3fff7fff, 0x7ff07ff,
            0x3ff000f, 7, 0xfff0fff, 0x3ff03ff, 0x7ff07ff, 0x7ff07ff, 0x7ff07ff, 0x7ff07ff,
            0x7ff07ff, 0x7ff07ff, 0x7ff07ff, 0x7ff07ff, 0x7ff, 0x7ff07ff, 0x7ff07ff, 0x7ff07ff,
            0x7ff07ff, 0x7ff07ff, 0x7ff07ff, 0x7ff07ff, 0x7ff07ff, 0x7ff, 0, 0,
            0x10001,
        };
        unsigned i = (addr - 0x150d5100) / 4;
        *mask = masks[i];
        if (*mask) {
            return &s->engine150d51_config[i];
        }
    }
    if (addr >= 0x150d5200 && addr < 0x150d52a4) {
        /* Object198 at a0280d628, original 40c1d50c..40c1d6d0.
         * Parameter retention only; +a4/+a8 are separate result reads. */
        static const uint32_t masks[] = {
            0x3fff, 0x1fff, 1, 0x3fff, 0x3fff, 0x3fff, 0x3fff, 0x1fff,
            0x1fff, 0x1fff, 0x1fff, 0xfff, 0xfff, 0xfff, 0xfff, 0xffff,
            0xffff, 0x7ff, 0x7ff, 0x7ff, 0xffff, 0x3fff, 0x1fff, 0,
            0, 0x1ff, 0x1ff, 0xff, 0xf, 0xf, 0xf, 0xf,
            0x3f, 1, 0, 0, 0x1f, 0x1f, 0, 0,
            1,
        };
        unsigned i = (addr - 0x150d5200) / 4;
        *mask = masks[i];
        if (*mask) {
            return &s->engine150d52_config[i];
        }
    }
    if (addr >= 0x150ce800 && addr < 0x150cea00) {
        unsigned off = addr - 0x150ce800;
        *mask = engine150cea_mask(off);
        if (*mask) {
            return &s->engine150cea_config[off / 4];
        }
    }
    if (addr >= 0x150d6000 && addr < 0x150d7604) {
        unsigned off = addr - 0x150d6000;
        *mask = engine150d6_mask(off);
        if (*mask) {
            return &s->engine150d6_config[off / 4];
        }
    }
    if (addr >= 0x150d8000 && addr < 0x150d9504) {
        unsigned off = addr - 0x150d8000;
        *mask = engine150d8_mask(off);
        if (*mask) {
            return &s->engine150d8_config[off / 4];
        }
    }
    if (s->config150d_model && addr >= 0x150d9a00 && addr < 0x150d9b60) {
        /* ZR C1.11 object19f, native305. Original40e20b3c..40e20cfc
         * define packed geometry, byte controls and two four-address banks.
         * +24 and +160..174 are results and remain unsupported. */
        unsigned off = addr - 0x150d9a00;
        *mask = 0;
        switch (off) {
        case 0: *mask = 3; break;
        case 4: case 0x10: *mask = 0x3fff3fff; break;
        case 8: *mask = 0x3fff; break;
        case 0xc: *mask = 0x3fffffff; break;
        case 0x14: *mask = 0x1ff; break;
        case 0x100: *mask = 0xffff; break;
        case 0x104: case 0x110: *mask = 0xff; break;
        case 0x108: case 0x10c: *mask = 1; break;
        case 0x114: case 0x118: case 0x11c: *mask = 3; break;
        default:
            if (off >= 0x120 && off <= 0x15c) {
                *mask = off & 4 ? 0xf : UINT32_MAX;
            }
        }
        if (*mask) { return &s->engine150d9a_config[off / 4]; }
    }
    if (addr == 0x150cea00 || addr == 0x150cea04) {
        /* 40c1d198 stores a byte, 40c1d1a8 stores input word&1;
         * checkpoint126/trial004 has object base150ce800. */
        *mask = addr & 4 ? 1 : 0xff;
        return &s->engine_150cea_flags[(addr & 4) / 4];
    }
    return NULL;
}
