/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_RAW_PIXELS_PUBLIC_H
#define HW_ARM_NIKON_RAW_PIXELS_PUBLIC_H

/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Functional RGGB cell demosaic and resampling, shared by lab ISP models.
 * Based on the project's Z7 pixel path, with explicit input dimensions/range.
 * No guest-memory, camera-specific register, interrupt or display access. */
#include <math.h>

/* Bounded 16-bit containers cover both Z9 and ZR full still frames.
 * These bounds describe host input storage, not a sensor wire format. */
#define NIKON_RAW_MAX_DIMENSION 16384U
#define NIKON_RAW_MAX_SAMPLES (UINT64_C(64) * MiB)

typedef struct NikonRawPixels {
    unsigned width, height, white;
    uint16_t *samples;
    uint8_t *tone;
} NikonRawPixels;

NikonRawPixels *nikon_raw_pixels_new(const uint8_t *samples,
    unsigned width, unsigned height, unsigned black, unsigned white);

void nikon_raw_pixels_rgb(const NikonRawPixels *p, unsigned x, unsigned y,
                                unsigned w, unsigned h, uint8_t rgb[3]);

/* Full-range BT.601 functional output. uv_half=true is NV12; false is NV16.
 * Padding is initialized, source samples remain immutable. */
uint8_t *nikon_raw_pixels_yuv(const NikonRawPixels *p, unsigned w,
                                   unsigned h, unsigned stride, bool uv_half);

void nikon_raw_pixels_free(NikonRawPixels *p);

#endif /* HW_ARM_NIKON_RAW_PIXELS_PUBLIC_H */
