/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_Z63_JPEGDEC_PUBLIC_H
#define HW_ARM_NIKON_Z63_JPEGDEC_PUBLIC_H

/*
 * Nikon Z 6III -- a JPEG stream decoded with libjpeg, for the JPEG cores'
 * decode mode (z63-jpeg-decode in z63-tools/z9lab_attach.c.in).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Two calls, no device state: the frame header (size and the chroma
 * sampling, in the cores' format numbering -- 1 = 4:2:2, the NV16 that
 * engine 0x15e2 encodes from (mode 0x31), 2 = 4:2:0), and the whole image
 * as interleaved full-resolution YCbCr, scaled down by 2^hs across and
 * 2^vs down: libjpeg's DCT scaling for the smaller of the two, nearest
 * pixel for what remains. A stream libjpeg rejects is a failure, never a
 * partial image. Uses the libjpeg API the capture models already link
 * (nikon-z9-jpeg.h).
 */

#ifndef HW_ARM_NIKON_Z63_JPEGDEC_H
#define HW_ARM_NIKON_Z63_JPEGDEC_H

#include <setjmp.h>
#include <jpeglib.h>

typedef struct Z63JpegDecError {
    struct jpeg_error_mgr api;
    jmp_buf jump;
} Z63JpegDecError;

void z63_jpegdec_error(j_common_ptr codec);

void z63_jpegdec_quiet(j_common_ptr codec, int level);

/* The frame header: width, height and the sampling of a three-component
 * stream, 1 for 2x1 luma (4:2:2) and 2 for 2x2 (4:2:0). Anything else --
 * greyscale, 4:4:4, progressive -- is refused: nothing here says what the
 * cores report for it. */
bool z63_jpegdec_info(const uint8_t *in, size_t len, unsigned *width,
                             unsigned *height, unsigned *format);

/* The image as width * height * 3 bytes of Y, Cb, Cr, scaled; the caller
 * frees it with g_free. NULL when libjpeg refuses the stream. */
uint8_t *z63_jpegdec_ycc(const uint8_t *in, size_t len, unsigned hs,
                                unsigned vs, unsigned *width,
                                unsigned *height);

#endif /* HW_ARM_NIKON_Z63_JPEGDEC_H */

#endif /* HW_ARM_NIKON_Z63_JPEGDEC_PUBLIC_H */
