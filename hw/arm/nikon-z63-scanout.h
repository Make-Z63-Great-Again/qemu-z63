/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_Z63_SCANOUT_PUBLIC_H
#define HW_ARM_NIKON_Z63_SCANOUT_PUBLIC_H

/*
 * Nikon Z 6III -- scanout for the main LCD controller at 0x15480000.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * nikon-z63-display.h models this block's registers: the whole 0x4000 window
 * per unit is storage, so every offset named below already reads back what
 * the firmware wrote. What was missing was a consumer -- nothing read the
 * configured framebuffer, so a correctly programmed controller would still
 * show nothing. This file is that consumer.
 *
 * Where the register meanings come from
 * ------------------------------------
 * ../n-research/z8-qemu reversed this controller from the Z 8 3.11 image and
 * wrote it up in docs/native-lcd-controller.md and
 * docs/native-lcd-minimum-tuple.md, with a reproducible extractor and
 * per-register function provenance. It is the same block: that work names
 * resource 0x1c7 with register base 0x15480000, auxiliary reset 0x15490800
 * and LUT RAM 0x15c80000, and resource 0x1c8 with 0x15484000 / 0x15490900 /
 * 0x15c84000 -- and the Z 6III image's own descriptor table says exactly the
 * same thing, independently: `.data` 0xa02808438 holds
 * {0x1c7, 0x15480000, 0x15490800, 0x15c80000} and 0xa02808470 holds
 * {0x1c8, 0x15484000, ...}. Two images, two reversing passes, one layout.
 *
 * The offsets this file reads, all relative to a unit base:
 *
 *   0x1200 & 3    output command/status; 3 is running (nikon-z63-display.h,
 *                 z63_disp_command)
 *   0x15cc        output mode bit; selects which timing pair is live
 *   0x132c/0x1328 mode 0 output width / height (1024 x 682 on the Z 8)
 *   0x13ac/0x13a8 mode 1 output width / height (1280 x 960)
 *   0x1530        output LUT enable; nonzero means a stage this does not model
 *   0x2200 & 7    pixel format
 *   0x2204        composite canvas extent: width low 16, height bits 16..29
 *   0x2208        global destination origin: x low 16, y bits 16..29
 *   0x2640        ROI enable, bits 0..9
 *   0x2400+4*s    ROI source extent: width low 16, height bits 16..29
 *   0x2440/0x2444 slot 0 primary DMA address, low and high
 *   0x2480/0x2484 + 8*(s-1)   slots 1..9 primary DMA address
 *   0x2580+4*s    primary byte stride, low 16 bits
 *   0x2600+4*s    ROI placement relative to the destination origin
 *   0x2500/0x2504 + 8*s   format 6: the slot's alpha-plane address
 *   0x25c0+4*s    format 6: the alpha plane's byte stride
 *   0x2864/0x2868/0x286c  format 6: the YUV -> RGB matrix, one row a word
 *
 * Format 6 is the one this body's GUI uses (and the Z 9's): a 4:2:2
 * surface, bytes Y0 Y1 U V for each pixel pair, with a separate one-byte
 * alpha plane. ../z9-qemu (engine1548_scanout_fetch, WonderLantern,
 * GPL-2.0-or-later) decodes it so and is the reference for what follows;
 * re-checked against this image's own frame: the GUI clears the colour
 * plane with 0x80800000 four-byte elements (Y 0, U and V 0x80 -- black)
 * and the alpha plane with zero, the alpha plane sits exactly 1024 * 682 *
 * 2 bytes after the colour plane, and the strides are 2048 and 1024. The
 * matrix rows are signed bytes in Q6 applied to (Y, U - 128, V - 128); the
 * firmware loads 0x005a0040, 0x00d2ea40, 0x00007140 -- R = Y + 1.406 V,
 * G = Y - 0.344 U - 0.719 V, B = Y + 1.766 U, BT.601 to within a code.
 * The alpha blends the plane over black: there is no video under it yet
 * (the direct input at +0x100 is idle), which is z9's behaviour with no
 * video source too. Plane addresses at 0xc00000000 and above are bus
 * addresses, 0x400000000 above DRAM, as z9 has them; that is what puts
 * these two at 0xa1e8fe400 / 0xa1ea53400.
 *
 * What it refuses to do
 * --------------------
 * Events: while the shown unit is running, every period sets bit 0 of
 * its pending word (+0x1214) and a fetched frame sets bit 16 and clears
 * the layer request at +0x2684 -- the firmware's 0x402b39c4 writes 1 there
 * to ask for the plane's new addresses and waits for it to go -- which is
 * ../z9-qemu's engine1548_scanout_tick / _fetch. The period is this file's
 * 30 Hz, not a panel timing.
 *
 * Frame boundaries. The GUI rotates its plane among several buffers: it
 * writes the next buffer's addresses into the slot registers and then asks
 * for the switch with the layer request (+0x2684; 0x402b39c4). The slot
 * registers (+0x2400..+0x26ff) are therefore latched only at a frame
 * boundary with a request pending -- and once at the first frame -- and a
 * frame is composed from the latched copy, never from registers the
 * firmware is halfway through rewriting. Reading them live showed buffers
 * the engine was still clearing and drawing: the window flickered. The
 * frame is also composed in a private buffer and copied to the console
 * whole, and the console's own refresh does not recompose; the timer below
 * is the only producer of frames.
 *
 * It does not invent a picture. A frame is produced only when the firmware
 * has programmed a configuration this code can read honestly: a nonzero
 * output size, at least one enabled ROI slot with a nonzero DMA address and
 * stride, and a format it understands. Anything else leaves
 * the console blank and is reported once, naming the register that stopped
 * it. A blank screen that says why is worth more than a plausible image
 * assembled from defaults.
 *
 * Scaling, the overlay LUT and matrix, alpha blending between slots, indexed
 * colour and the external serializer at 0x1548d000 are all unmodelled. Slots
 * are drawn in index order with no blending, which is correct only while one
 * slot is enabled; with several, the result is "what the planes contain", not
 * "what the panel would show", and the one-shot report says so.
 */

#ifndef HW_ARM_NIKON_Z63_SCANOUT_H
#define HW_ARM_NIKON_Z63_SCANOUT_H

#ifndef _WIN32
#include <sys/mman.h>
#else
#include <windows.h>
#include <io.h>
#include <sys/stat.h>
#endif

#define Z63_DISP_R_OUTMODE   0x15cc
#define Z63_DISP_R_W0        0x132c
#define Z63_DISP_R_H0        0x1328
#define Z63_DISP_R_W1        0x13ac
#define Z63_DISP_R_H1        0x13a8
#define Z63_DISP_R_OUTLUT    0x1530
#define Z63_DISP_R_CONTROL   0x1200
#define Z63_DISP_R_LAYERREQ  0x2684
#define Z63_DISP_R_FORMAT    0x2200
#define Z63_DISP_R_CANVAS    0x2204
#define Z63_DISP_R_ORIGIN    0x2208
#define Z63_DISP_R_ROIEN     0x2640
#define Z63_DISP_R_ROIEXT    0x2400
#define Z63_DISP_R_ADDR0_LO  0x2440
#define Z63_DISP_R_ADDR0_HI  0x2444
#define Z63_DISP_R_ADDRN_LO  0x2480
#define Z63_DISP_R_STRIDE    0x2580
#define Z63_DISP_R_PLACE     0x2600
#define Z63_DISP_R_ALPHA_LO  0x2500
#define Z63_DISP_R_ASTRIDE   0x25c0
#define Z63_DISP_R_MATRIX    0x2864
#define Z63_DISP_SLOTS       10

/*
 * Which unit: 0x15480000 is resource 0x1c7 and 0x15484000 is 0x1c8. The
 * Z 8 work calls 0x1c7 the main LCD; on this body the MCU-driven start
 * programs 0x1c8 (unit 1) with 1024 x 682 at +0x1328/+0x132c and leaves
 * unit 0 alone -- 1024 x 682 x 3 is this body's 2.1M-dot rear monitor. So
 * the scanout follows whichever unit has an output size, preferring one
 * with an enabled plane, and says when it switches.
 */
#define Z63_SCANOUT_UNITS    2

/*
 * The scanout runs off its own timer rather than off the host display's
 * refresh. A real controller scans out continuously once it is enabled, so
 * this is the more faithful arrangement, and it also means the model behaves
 * the same with -display none as with a window -- which matters because the
 * refusal messages below are the only way to see what the firmware has and
 * has not programmed yet.
 *
 * Nothing the guest can observe depends on the period: no interrupt is
 * raised and no register changes. It is a host-side refresh rate and
 * nothing more.
 */
#define Z63_SCANOUT_PERIOD_NS   (NANOSECONDS_PER_SECOND / 30)

/*
 * -machine scanout-live=<file>: the last composed frame, kept in a file the
 * host maps, for a viewer outside QEMU (the z63ui repository). Host-side only,
 * like scanout-dump, but every frame rather than once a second, and without
 * a window or VNC in this build. The layout is fixed so another process can
 * read it:
 *
 *   0     magic "Z63LIVE1", written last at open
 *   8     u32 header bytes (4096), u32 pixel capacity in bytes
 *   16    u64 sequence: odd while a write is under way, bumped by two for
 *         each change of picture, size or note (a seqlock)
 *   24    u32 width, u32 height
 *   32    u64 frames composed so far (liveness; outside the seqlock)
 *   40    i64 host wall-clock ns of the last change
 *   48    note: why there is no frame, NUL-terminated; empty with a frame
 *   4096  width x height little-endian u32 0x00RRGGBB, rows packed
 *
 * A frame identical to the last one does not move the sequence, so a reader
 * only wakes for a new picture. Little-endian host only, which is every
 * host this board is run on.
 */
#define Z63_LIVE_HEADER      4096u
#define Z63_LIVE_CAPACITY    (2048u * 2048u * 4u)

typedef struct Z63LiveHeader {
    char magic[8];
    uint32_t header_bytes;
    uint32_t capacity;
    uint64_t seq;
    uint32_t width;
    uint32_t height;
    uint64_t frames;
    int64_t host_ns;
    char note[200];
} Z63LiveHeader;

QEMU_BUILD_BUG_ON(offsetof(Z63LiveHeader, seq) != 16);
QEMU_BUILD_BUG_ON(offsetof(Z63LiveHeader, note) != 48);
QEMU_BUILD_BUG_ON(sizeof(Z63LiveHeader) > Z63_LIVE_HEADER);

typedef struct Z63Scanout {
    QemuConsole *con;
    QEMUTimer *timer;
    Z63Display *disp;
    unsigned width, height;
    char *refused;              /* the last reason a frame was refused */
    bool multi_slot_reported;
    bool lut_reported;
    bool first_frame_reported;
    bool video_reported;        /* the direct input's first frame named */
    char *video_refused;        /* why it is not drawn, named once */
    uint64_t frames_video;      /* frames composed over the direct input */
    unsigned unit;              /* the unit being shown */
    char *dump;                 /* -machine scanout-dump: a PPM, host-side */
    Z63LiveHeader *live;        /* -machine scanout-live: the mapped file */
    bool live_too_big_reported;
    uint64_t frames;
    uint64_t frames_fetched;    /* frames composed from guest planes */
    /* The slot registers as latched at the last frame boundary. */
    uint32_t layer[(0x2700 - 0x2400) / 4];
    bool latched;
    uint32_t *back;             /* the frame being composed */
    size_t back_size;
} Z63Scanout;

/* The live file's seqlock, as qemu/seqlock.h writes one. */
void z63_live_begin(Z63LiveHeader *l);

void z63_live_end(Z63LiveHeader *l);

/* A composed frame: published only if it differs from the last one. */
void z63_scanout_live(Z63Scanout *s, const uint32_t *px,
                             unsigned w, unsigned h);

/* Make and map a live file with room for `capacity` bytes of pixels. The
 * top LCD (nikon-z63-toplcd.h) publishes in the same format. */
Z63LiveHeader *z63_live_open(const char *path, uint32_t capacity,
                                    const char *option);

void z63_scanout_refuse(Z63Scanout *s, const char *fmt, ...);

static inline uint32_t z63_disp_reg(Z63Scanout *s, unsigned off)
{
    if (s->latched && off >= 0x2400 && off < 0x2700) {
        return s->layer[(off - 0x2400) / 4];
    }
    return s->disp->unit_regs[s->unit][off / 4];
}

/* A frame boundary: take the slot registers if a switch was requested. */
bool z63_scanout_latch(Z63Scanout *s);

/* The unit with an output size, an enabled plane first. */
void z63_scanout_pick(Z63Scanout *s);

/* Host-side only: the composed frame as a binary PPM, about once a second
 * while frames are being produced. Nothing the guest sees changes. */
void z63_scanout_dump(Z63Scanout *s, const uint32_t *px,
                             unsigned w, unsigned h);

/* The controller packs a width/height or x/y pair into one word: the first
 * in the low 16 bits, the second in bits 16..29. */
static inline void z63_disp_pair(uint32_t v, unsigned *a, unsigned *b)
{
    *a = v & 0xffff;
    *b = (v >> 16) & 0x3fff;
}

/* A plane address as the controller holds it, to a guest physical one;
 * see "Format 6" above. 0 when it does not land in DRAM. */
hwaddr z63_scanout_phys(uint64_t bus, uint64_t len);

/* Format 6, one slot: 4:2:2 Y0 Y1 U V plus an A8 plane, through the
 * matrix, over what is already in dst -- the direct input's picture, or
 * black. Returns false (after saying why) if it cannot. */
bool z63_scanout_yuva(Z63Scanout *s, unsigned slot, uint64_t base,
                             unsigned sw, unsigned sh, unsigned stride,
                             unsigned dx0, unsigned dy0, unsigned w,
                             unsigned h, uint32_t *dst);

/*
 * The direct input: the picture under the slots -- live view. The display
 * driver's direct-source record, sub_402B172C (this image; ../z9-qemu's
 * 402ab478 for the Z 9, same layout), writes +0x200 format (low 5 bits),
 * +0x204, +0x208 size (width low 16, height bits 16..29), +0x250/+0x254
 * the Y and C strides, +0x800/+0x804, +0x268/+0x270/+0x274; sub_402B14F8
 * and sub_402B1588 the Y (+0x210/+0x214) and C (+0x230/+0x234) addresses;
 * +0x100 bits 0 and 1 enable it. The live-view display path programs it
 * from the frame it posts (sub_40CD94B4 -> sub_40CD9A68 -> sub_402BCCB8):
 * format 4, 1024 x 682, strides 1024, Y and C in the RSZ output ring.
 *
 * Format 4 is read as NV12 -- a Y plane and an interleaved U, V plane at
 * half height -- converted with ../z9-qemu's BT.601 integers
 * (engine1548_scanout_fetch), placed at the top left and clipped, without
 * scaling. Other formats are named once and not drawn. The slots are then
 * blended over it.
 */
bool z63_scanout_video(Z63Scanout *s, unsigned w, unsigned h,
                              uint32_t *dst);

void z63_scanout_update(void *opaque);

void z63_scanout_tick(void *opaque);

/* The console's refresh: the timer has already put the last frame in the
 * surface, so there is nothing to compose here. */
void z63_scanout_refresh(void *opaque);

static const GraphicHwOps z63_scanout_ops = {
    .gfx_update = z63_scanout_refresh,
};

void z63_scanout_init(Z63Display *disp, Z63Scanout *s,
                             const char *dump, const char *live);

#endif /* HW_ARM_NIKON_Z63_SCANOUT_H */

#endif /* HW_ARM_NIKON_Z63_SCANOUT_PUBLIC_H */
