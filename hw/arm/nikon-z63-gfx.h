/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_Z63_GFX_PUBLIC_H
#define HW_ARM_NIKON_Z63_GFX_PUBLIC_H

/*
 * Nikon Z 6III -- the graphics engine at 0x15540000: its two command FIFOs
 * and its DRAM command ring.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * What it is
 * ----------
 * The 2D engine the RTOS draws with. ../z9-qemu (WonderLantern,
 * GPL-2.0-or-later) models the same block on the Z 9 -- same base, same
 * register file, same 0xDECAFACE trailer -- and calls it "graphics". Its
 * reading was checked against this image rather than taken on trust: every
 * behaviour below cites the Z 6III code that demands it.
 *
 * The driver reaches it through one accessor pair whose base sub_4026B46C
 * hard-codes as 0x15540000: sub_4026B364(off) reads and sub_4026B30C(off,
 * val) writes. The register file:
 *
 *   +0x00  W: push a word into FIFO A (sub_4026B384). R: free entries --
 *          sub_4026AFC0 reads it until enough are free, then counts down
 *   +0x08  R: capability; bit 4 selects a 512- or 256-word FIFO
 *          (sub_4026683C)
 *   +0x0c  event enable; +0x10 event acknowledge, write one to clear
 *          (sub_4026B24C / sub_4026B288); +0x14 events pending, which
 *          sub_4026B214 spins on until pending & enabled is non-zero
 *   +0x18  stream mode: bit 0 ends every FIFO A packet with 0xDECAFACE,
 *          bit 1 every FIFO B packet (sub_40266774 reads it into
 *          0xa0280dcec / 0xa0280dcf0, and the write accessor mirrors them)
 *   +0x1c  read-back data, returned after a read packet (sub_40268510)
 *   +0x20  busy bits; callers spin while (read & mask) != 0, e.g. the
 *          `& 0x2a4` after every ring submission (sub_4020CBE0)
 *   +0x34  capability, read once by sub_4021FB3C (>> 2)
 *   +0x60  W: push a word into FIFO B (sub_4026B428). R: free entries
 *          (sub_4026B06C)
 *   +0x70  ring base, a bus address; +0x74 ring size - 1 (31); +0x78 W:
 *          doorbell, R: descriptors outstanding; +0x80 ring enable (1)
 *   +0x58, +0x5c, +0x7c, +0x84, +0xe4, +0x164  written 0 by the init table
 *          at 0x4184f42c and by nothing else
 *
 * FIFO A
 * ------
 * A packet is `op << 24 | reg << 12 | n`, n payload words, and 0xDECAFACE
 * when +0x18 bit 0 is set. The builders are all in 0x40265d8c-0x4026ae44:
 *
 *   0x42 sub_40265E94  n words (sub_402696D8, sub_40269818 ...)
 *   0x43 sub_402698D8  n words, reg in bits 23:14   0x44 sub_40269A4C
 *   0x45 sub_40269568  exactly one word             0x46 sub_4026AE44
 *   0x47 sub_40266600  n words of zero              0x48 sub_40267BAC
 *   0x49 sub_40267D0C, 0x4a sub_40267DA0  data streamed to a table
 *   0x51-0x55, 0x58    read-back (sub_40269AEC ... sub_40267B4C)
 *
 * Writes are kept per opcode, one 4096-register bank each. Streams are
 * counted and not kept: nothing here reads a table back.
 *
 * ../z9-qemu treats every 0x42 packet as the geometry of a clear. Here
 * 0x42 is plainly a register bank: sub_40265E94 is the same builder as
 * 0x48's, and the first one the firmware sends is reg 4, one word, from
 * sub_402696D8 -- the selector every init sequence starts with. The clear
 * itself starts at 0x48 reg 0xb00, which still stops.
 *
 * Instructions. A word `0xa0000000 | selector << 7` (bit 27 clear) selects
 * a program in the engine's microcode, an opcode-0x80 packet hands it
 * parameters, and 0xa8000000 runs it. The selectors are the same as the
 * Z 9's -- the first this firmware sends is 0x123b, which ../z9-qemu
 * observed as the setup transaction -- so its reading of them is used, and
 * only the ones it established as configuration are accepted: 0x123b
 * (setup: an empty geometry queue), 0x8d9 / 0x8ca (image controls, one
 * word each), the stroke caps 0x7cd / 0x7d0 / 0x7ca and joins 0x935 /
 * 0x937 / 0x939. The ones that draw -- 0x281 image, 0x826 glyphs, 0x5e5 /
 * 0x5ec paths and the rest -- stop, naming the selector.
 *
 * Three writes are fences. The firmware enables an event bit, issues the
 * write, and spins on that bit:
 *
 *   0x48 reg 0 = 1    bit 24   sub_40267C70(0, 1, 2)
 *   0x45 reg 28 = 1   bit 25   sub_4026645C
 *   0x46 reg 113 = 1  bit 3    sub_40266528
 *
 * FIFO B
 * ------
 * `reg << 16 | op << 12 | (n - 1)`, little-endian halves:
 *
 *   0xb  up to four (register, value) pairs; after the first pair each
 *        register comes alone in the high half (sub_40269370)
 *   0xc  read-back (sub_402694A8)
 *   0xd  fence: bit 28 (sub_402692B8 -- `0xD000` after the write)
 *
 * The ring
 * --------
 * The firmware records FIFO A packets into a DRAM buffer instead of the
 * FIFO (mode 2: sub_40266090), ends it with the bit-24 fence, writes one
 * descriptor {words - 1, buffer >> 2 | 0x40000000} into the 32-slot ring at
 * +0x70, writes 1 to +0x78, and waits for bit 24 (sub_4020CBE0). When the
 * ring is full it waits for bit 11 instead, so that is what a finished
 * descriptor raises.
 *
 * Ring and buffer addresses are bus addresses, translated by the NoC
 * window group the firmware programs for this engine: group 15, read ports
 * on the even slots (window ids 180-185 -> slots 0, 2 ... 10, registered by
 * sub_402EEF20). nikon-z63-noc.h has the formula and the provisioning.
 *
 * What this does NOT do: draw
 * ---------------------------
 * A fence says that everything before it has been done. Configuration is
 * done the moment it is stored, so a fence after configuration is honest.
 * A fence after a drawing command would claim pixels that were never
 * written, so drawing stops the machine instead, naming the command:
 * 0x48 reg 0xb00 (clear start) and reg 0x640
 * (draw start), the 0xa0..0xaf instruction family, the 0x80000001 /
 * 0x80000005 words, path-program descriptors, and every read-back. Those
 * are the operations ../z9-qemu found it had to execute for a menu, and
 * each will be modelled here when the firmware reaches it -- not before.
 *
 * DECLARED CHOICES: +0x08 and +0x34 read 0 (no capabilities: a 256-word
 * FIFO A), FIFO B reports 128 free words, +0x18 resets to 0, every
 * packet is executed synchronously so +0x20 always reads idle, and there
 * is no interrupt line -- the driver only ever polls.
 */

#ifndef HW_ARM_NIKON_Z63_GFX_H
#define HW_ARM_NIKON_Z63_GFX_H

#include <math.h>
#include "qemu/bitops.h"

#define Z63_GFX_BASE         0x15540000ULL
#define Z63_GFX_SIZE         0x10000
#define Z63_GFX_TRAILER      0xdecafaceu
#define Z63_GFX_FIFO_A       256
#define Z63_GFX_FIFO_B       128
#define Z63_GFX_RING_SLOTS   32
#define Z63_GFX_MAX_LIST     4096     /* words in one ring descriptor */

#define Z63_GFX_EV_RING      (1u << 11)
#define Z63_GFX_EV_A48       (1u << 24)
#define Z63_GFX_EV_A45       (1u << 25)
#define Z63_GFX_EV_A46       (1u << 3)
#define Z63_GFX_EV_B         (1u << 28)

#define Z63_GFX_NOC_GROUP    15
#define Z63_GFX_PATH_EDGES   32768u

typedef struct Z63GfxEdge {
    double x0, y0, x1, y1;
} Z63GfxEdge;

typedef struct Z63Gfx {
    MemoryRegion mr;
    Z63Noc *noc;
    uint32_t enable, pending, mode, ring_base, ring_size, ring_on;
    uint32_t idle_regs[6];             /* the init table's zero writes */
    /* FIFO A */
    uint32_t header, need, got;
    bool trailer;
    uint32_t payload[4096];
    uint32_t bank[7][4096];            /* opcodes 0x42..0x48 */
    bool written48[4096];              /* which 0x48 registers were set */
    uint32_t selector;                 /* the program an 0xa0 word chose */
    bool set_up;                       /* selector 0x123b has run */
    uint32_t image_control[2];
    uint32_t stroke_cap, stroke_join;
    /* tables streamed by 0x49 through the address in 0x48 reg 0x30 */
    uint32_t table_address;
    uint32_t tables[2][192];
    uint32_t color_tables[6][256];
    bool color_written[6][256];
    /* the image program, 0x281 */
    uint32_t image_geometry[5], image_matrix[9];
    bool image_pending;
    uint64_t image_jobs, image_pixels;
    uint64_t packets, stream_words;
    /* paths: see "Drawing: paths" below */
    uint32_t path_direction, path_matrix[9], path_paint_matrix[2][6];
    uint32_t path_paint_mask, path_paint_valid, glyph_translation[2];
    bool path_controls[2], path_glyph, path_pending;
    bool stroke_cap_valid, stroke_join_valid;
    unsigned inline_path_phase, inline_path_end;
    unsigned path_kind;                /* 1 fill, 2 stroke: the E0 program */
    uint64_t path_program;             /* where that program is */
    Z63GfxEdge *path_edges;
    unsigned path_edge_count;
    uint64_t path_jobs, path_pixels;
    /* the clear program, 0x48 0xb10 .. 0x80b */
    unsigned clear_phase;
    uint32_t clear_geometry[5], clear_color;
    uint64_t clear_jobs;
    /* FIFO B */
    uint32_t b_header, b_reg, b_pairs, b_phase;
    bool b_trailer;
    uint32_t b_regs[4096];
    /* the ring */
    uint32_t ring_head;
    uint64_t descriptors;
    uint32_t reported;                 /* first use of each kind */
    /* -machine gfx-skip-unmodelled=on: a draw this model refuses at its
     * commit is dropped instead of stopping the machine -- no pixels are
     * written, the fences still complete -- and each distinct reason is
     * named once. A DECLARED CHOICE for runs that need to get past the GUI
     * to something else; the picture is then knowingly incomplete. */
    bool skip_unmodelled;
    GHashTable *skipped;               /* reason -> count */
    /* FIFO B op 2 (0x2000): the layer commit. The header says ten payload
     * words follow; they are collected here and replayed at the tenth. */
    uint32_t op2[10];
    unsigned op2_got;
    bool op2_pending;
    uint64_t op2_jobs;
} Z63Gfx;

void z63_gfx_first(Z63Gfx *g, unsigned bit, const char *fmt, ...)
    G_GNUC_PRINTF(3, 4);

/* Refuse: name what was asked for, then stop with the PC. */
void z63_gfx_refuse(hwaddr off, uint32_t word, const char *why);

/* A bus address the engine reads, through its NoC window group. */
bool z63_gfx_bus(Z63Gfx *g, uint32_t bus, uint64_t len, hwaddr *pa);

/*
 * Drawing: the image program (0x281)
 * ----------------------------------
 * Ported from ../z9-qemu's qemu/nikon-z9-lab.c (WonderLantern,
 * GPL-2.0-or-later: graphics_color_pixel, graphics_image_sample/_blend,
 * graphics_yuv_*, graphics_surface_*, graphics_render_yuva/_image), and
 * checked against this image's producer sub_4020E87C (also sub_4020B8F0,
 * sub_4022FDF0, sub_4023167C), which emits
 *
 *   0x46006001 0, 0x46022001 0, [0xa0014080 -- select 0x281],
 *   0x45020001 0, 0x80000005 {w, h, 1/w, 1/h, 1}
 *
 * and the draw is committed by 0x46 reg 0x4a = 1. One difference from the
 * Z 9: the fifth parameter word is 1 here where z9 measured 7; both are
 * accepted, and which one a draw carried is logged, because nothing yet
 * says what it selects.
 *
 * As in z9 this is a functional model, not the engine's instruction set:
 * an affine-mapped source image (RGBA8888 or A8, optionally filtered,
 * through the optional color chain) is written SRC or SRC_OVER into an
 * RGBA8888 surface, or into the packed YYUV + alpha / Y + UV surfaces the
 * menu uses. Every register the draw depends on is checked first, and a
 * value outside what z9 established stops the machine naming the check --
 * a different value means a different operation, not the same one drawn
 * slightly wrong.
 */
float z63_gfx_float(uint32_t w);

bool z63_gfx_table_range(uint32_t a, unsigned n, unsigned *bank,
                                unsigned *idx);

bool z63_gfx_color_range(uint32_t a, unsigned n, unsigned *bank,
                                unsigned *idx);

bool z63_gfx_written(Z63Gfx *g, unsigned reg, unsigned n);

/* The color chain is off (0x48 reg 0x200 = 0) or fully loaded (15). */
bool z63_gfx_color_ready(Z63Gfx *g);

void z63_gfx_color_pixel(Z63Gfx *g, const uint8_t *in, uint8_t *out);

/* Target height from 0x43 slot 0x12c; image control bit 31 = rows down. */
bool z63_gfx_surface_height(Z63Gfx *g, uint32_t dir, unsigned y0,
                                   unsigned y1, unsigned *height);

unsigned z63_gfx_surface_row(uint32_t dir, unsigned height, unsigned y);

typedef struct Z63GfxImage {
    const uint8_t *bytes;
    unsigned width, height, stride;
    bool a8, stencil, filter;
    uint8_t paint[4];
    double m[9], det;
} Z63GfxImage;

bool z63_gfx_image_pos(const Z63GfxImage *in, unsigned x, unsigned y,
                              double *sx, double *sy);

void z63_gfx_image_sample(Z63Gfx *g, const Z63GfxImage *in,
                                 double sx, double sy, uint8_t *out);

void z63_gfx_blend(const uint8_t *a, uint8_t *b, bool over);

int z63_gfx_yuv_round(int v, unsigned shift);

/* z9: the CPU's integer form for control 0x4e4e0002 -- Y0, Y1, U, V. */
void z63_gfx_yuv_encode(Z63Gfx *g, const uint8_t rgba[2][4],
                               uint8_t *out);

void z63_gfx_yuv_decode(Z63Gfx *g, const uint8_t *packed,
                               const uint8_t *alpha, uint8_t rgba[2][4]);

bool z63_gfx_overlap(uint64_t a, uint64_t n, uint64_t b, uint64_t m);

bool z63_gfx_yuv_valid(Z63Gfx *g, unsigned reg);

typedef struct Z63GfxSpan {
    unsigned row, begin, end;
} Z63GfxSpan;

/* Into packed YYUV + alpha (0x72) or Y + interleaved UV (0x71). */
const char *z63_gfx_render_yuva(Z63Gfx *g, const Z63GfxImage *in,
                                       bool over, hwaddr src,
                                       uint64_t src_bytes, unsigned height,
                                       uint64_t *pixels);

/*
 * 0x48 reg 0x640 = 1 with eight words at 0x641..0x648: an image state the
 * Z 9 never used (it only ever wrote 0x640 = 0). The GUI's image-state
 * builder sub_40243FF0 sends it, through sub_402226B0, when its flag
 * 0xA02E5CD84 or 0xA02E5CD8C is set: eight float32 words of its state at
 * +0x4ac..+0x4c8, each >> 13 -- float32 cut to 19 bits, 1.0 becoming
 * 0x1fc00 -- then 0x640 = 1. The first ones the GUI sends are four pairs
 * of (1.0, 0.0), which reads as a per-channel scale and offset: a colour
 * transform, and that one the identity. The identity changes no pixel, so
 * it is drawn as if 0x640 were 0; any other set of words still stops the
 * draw, naming them (z63_gfx_quad_report). That the pairs are scale/offset
 * is a reading of the values, not established; only the identity case
 * depends on it.
 */
bool z63_gfx_identity_transform(const uint32_t *c48);

void z63_gfx_quad_report(Z63Gfx *g);

/* Draw the pending image. NULL on success, else the check that failed. */
const char *z63_gfx_render_image(Z63Gfx *g);

/*
 * Drawing: paths, glyphs and clears
 * ---------------------------------
 * Ported from ../z9-qemu's qemu/nikon-z9-lab.c (WonderLantern,
 * GPL-2.0-or-later: graphics_path_edge/_line/_polygon/_disc/_arc/_bezier/
 * _stroke, graphics_path_queue, graphics_render_path,
 * graphics_zero_path_yuva, graphics_clear_packet and the selector/parameter
 * glue in graphics_commit). As with the image program it is z9's
 * functional reading of the engine, not its instruction set:
 *
 *   0x97f   path control: [0] = surface direction (1 / 0x80000001), the
 *           geometry matrix from 0x43 slots 0xac/0xb0/0xb4
 *   0x93b   paint: [0] bits 0/1 = fill/stroke, their 2x3 paint matrices
 *           from slots 0xd0/0xd4 and 0xd8/0xdc
 *   0x826   a glyph: five words {x, y, 0, 0, direction}, the glyph matrix
 *           from slots 0xc4/0xc8/0xcc; 0x7df then picks its paint
 *   0x5e5 / 0x5ec  run back to back: an empty inline path. This image
 *           never emits that pair; it uses 0xe73 / 0xe85, the pair z9 found
 *           on the ZR (its 4022b214). Here it is sub_4022A4F0: 0xa0073980
 *           and A8 at 0x4022a588, then the segment count [x26 + 0x14] < 1
 *           branches to 0x4022b4a0, which emits 0xa0074280 (0xe85) and A8.
 *           Both pairs are accepted; a non-empty one is still refused.
 *   ring E0000000  binds the fill or the stroke program; identified, as z9
 *           does, by the SHA-256 of its first 96 bytes -- never by content
 *   ring C0000000  a B3 list: OpenVG path segments and binary32
 *           coordinates, turned into edges through the matrix (arcs and
 *           Beziers flattened to 1/256 pixel, strokes from the radius and
 *           miter in slots 0x120/0x121 with the cap/join programs)
 *   0x46 reg 0x4a = 1  commits: regular sub-sample coverage (1, 2 or 4 per
 *           axis from 0x46 reg 0x60), nonzero or even-odd, into RGBA8888,
 *           or zero paint into the YUV planes
 *   0x48 0xb10, 0xb07, 0xb00 = 1, 0xb09 x3, 0x80a, 0x80b  a raw fill
 *
 * Every value z9 did not establish is still refused, naming the check.
 * What this image's producers send is re-checked as the firmware reaches
 * each piece; the selectors and register slots above are the ones this
 * firmware's own run used, or it would have stopped here.
 */
bool z63_gfx_edge(Z63GfxEdge *edges, unsigned *count, const double *m,
                         double x0, double y0, double x1, double y1);

static const double z63_gfx_identity[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };

typedef struct Z63GfxContour {
    unsigned first, end;
    bool closed;
} Z63GfxContour;

/* Zero-length segments add nothing (no zero-length cap is claimed). */
bool z63_gfx_line(Z63GfxEdge *edges, unsigned *count,
                         double x0, double y0, double x1, double y1);

/* Stroke pieces all wound the same way, so a nonzero fill unions them. */
bool z63_gfx_polygon(Z63GfxEdge *edges, unsigned *count,
                            const double *m, const double v[][2], unsigned n);

unsigned z63_gfx_arc_steps(double radius, double angle, double tol);

bool z63_gfx_disc(Z63GfxEdge *edges, unsigned *count, const double *m,
                         double x, double y, double r, double tol);

/* OpenVG endpoint arcs, centre conversion as in SVG's implementation
 * notes (radius correction, rotation). Not the engine's tessellator. */
bool z63_gfx_arc(Z63GfxEdge *edges, unsigned *count, double tol,
                        unsigned op, double x, double y, const double *v);

double z63_gfx_point_distance(double x, double y, const double a[2],
                                     const double b[2]);

bool z63_gfx_bezier(Z63GfxEdge *edges, unsigned *count, double tol,
                           const double p[4][2], unsigned depth);

/* Non-dashed strokes: radius in 0x43 slot 0x120, (width * miter)^2 in
 * 0x121 (z9's stroke-parameters capture). Dash state must be clear. */
bool z63_gfx_stroke(Z63Gfx *g, Z63GfxEdge *edges, unsigned *count,
                           const double *m, double tol, const Z63GfxEdge *center,
                           const Z63GfxContour *contours, unsigned ncontours);

/* A C0000000 ring descriptor: queue the path its B3 list names. */
const char *z63_gfx_path_queue(Z63Gfx *g, hwaddr command);

typedef struct Z63GfxCrossing {
    double x;
    int winding;
} Z63GfxCrossing;

typedef struct Z63GfxActive {
    double min_y, max_y;
    unsigned index;
} Z63GfxActive;

int z63_gfx_start_cmp(const void *a, const void *b);

int z63_gfx_crossing_cmp(const void *a, const void *b);

/* Zero paint into the YUV planes: SRC attenuates alpha by coverage and
 * clears fully covered pixels to the measured zero (luma 0, chroma 128);
 * SRC_OVER of nothing leaves every byte alone. */
const char *z63_gfx_zero_path_yuva(Z63Gfx *g, const uint8_t *mask,
                                          unsigned pitch, unsigned height,
                                          unsigned samples, bool over);

/* Draw the pending path. NULL on success, else the check that failed. */
const char *z63_gfx_render_path(Z63Gfx *g);

/* One packet of the raw-fill sequence. NULL if accepted. */
const char *z63_gfx_clear_packet(Z63Gfx *g, unsigned reg);

/* One finished FIFO A packet. False refuses it. */
bool z63_gfx_commit(Z63Gfx *g, hwaddr off);

bool z63_gfx_push_a(Z63Gfx *g, uint32_t word, hwaddr off);

/*
 * FIFO B op 2 (header 0x2000): the layer commit -- a bilinear resample of a
 * 720x480 RGBA layer into the 1024x682 packed-YUVA scanout surface.
 *
 * Packet: eleven words, the header plus ten payloads (field table from the
 * runtime capture, work/20261025-GFX-0x2000逆向/notes/0x2000_字段表.md):
 *
 *   p1 = (h-1)<<16 | (w-1)     target extent, 1024x682
 *   p3 = (h-1)<<16 | (w-1)     source extent, 720x480 (see DECLARED below)
 *   p4 = vertical step Q11     |p4|/2048 = src_h/target_h
 *   p6 = vertical start Q11
 *   p9 = horizontal step Q11   p9/2048 = src_w/target_w
 *
 * DECLARED -- what this model chooses rather than measures:
 *
 *  - Surfaces come from the registers the image program already uses:
 *    target address 0x48 0x20, target pitch/format 0x48 0x21, target alpha
 *    plane 0x48 0x2a; source address 0x48 0x4b2, source format 0x48 0x4b4
 *    (3 = RGBA8888, the same code the image path reads).
 *  - `0x48 0x4b3` for THIS op is stride<<16 | height = 720<<16 | 480, the
 *    opposite packing from the image path (which reads its low half as the
 *    stride). Measured, not assumed: the source layer dumped as 720x480 with
 *    a 720-pixel stride is the upright Chinese error dialog
 *    (work/20261026-README验收矩阵/src_at_op2_as720x480.png); a 480-pixel
 *    stride shears it. The extent in p3 agrees: 720 wide, 480 tall.
 *  - Sampling is a plain bilinear upscale of that layer. The packet's steps
 *    carry the same scale but a negative p4, i.e. the hardware may walk the
 *    source rows upwards; nothing readable here settles it, so this model
 *    uses the un-flipped mapping that produced the upright dialog and says
 *    so. A layer that comes out upside down means this line is wrong.
 *  - Only target format 0x72, source format 3, and the step signs above are
 *    modelled. Anything else is refused with the value named, never guessed.
 */
const char *z63_gfx_op2_run(Z63Gfx *g);

bool z63_gfx_push_b(Z63Gfx *g, uint32_t word, hwaddr off);

/*
 * E0000000 / C0000000 descriptors: a path program, or a path. The program
 * is identified, as ../z9-qemu identifies the Z 9's two, by the SHA-256 of
 * its first 96 bytes -- which says which program it is without this file
 * holding or interpreting a byte of it. An unknown program is refused and
 * its fingerprint logged, so it can be identified from the code that
 * publishes it.
 */
const char *z63_gfx_path_descriptor(Z63Gfx *g, const uint32_t desc[2]);

/* Doorbell: run the next descriptor's command list through FIFO A. */
bool z63_gfx_ring(Z63Gfx *g, uint32_t count, hwaddr off);

uint64_t z63_gfx_read(void *opaque, hwaddr off, unsigned size);

void z63_gfx_write(void *opaque, hwaddr off, uint64_t value,
                          unsigned size);

/* LDR/STR W only; `valid` admits wider so a different width stops with
 * its PC instead of becoming a bus error (see nikon-z63-xdmac.h). */
static const MemoryRegionOps z63_gfx_ops = {
    .read = z63_gfx_read,
    .write = z63_gfx_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 8 },
};

void z63_gfx_init(Object *owner, MemoryRegion *sysmem, Z63Gfx *g,
                         Z63Noc *noc);

#endif /* HW_ARM_NIKON_Z63_GFX_H */

#endif /* HW_ARM_NIKON_Z63_GFX_PUBLIC_H */
