/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_Z9_JPEG_PUBLIC_H
#define HW_ARM_NIKON_Z9_JPEG_PUBLIC_H

/* SPDX-License-Identifier: GPL-2.0-or-later */
/* WonderLantern functional JPEG backend, independent of camera firmware.
 * Input: bounded full-range NV16 RAM and explicit natural-order quantizers.
 * Output: actual baseline JPEG bytes; this helper emits no device status.
 * Uses the separately installed open-source libjpeg-turbo C API. */
#ifndef WONDERLANTERN_NV16_JPEG_H
#define WONDERLANTERN_NV16_JPEG_H

#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <setjmp.h>
#include <jpeglib.h>

typedef struct WonderLanternJPEGError {
    struct jpeg_error_mgr api;
    jmp_buf jump;
} WonderLanternJPEGError;

typedef struct WonderLanternJPEGContext {
    struct jpeg_compress_struct codec;
    WonderLanternJPEGError error;
    unsigned char *output;
    unsigned long output_bytes;
    unsigned char *row;
} WonderLanternJPEGContext;

void wonderlantern_jpeg_error(j_common_ptr codec);

/* Caller owns the returned malloc buffer; failure returns no partial bytes.
 * Both full input planes and the maximum output size must be explicit. */
int wonderlantern_nv16_jpeg_scaled(const uint8_t *y, size_t y_bytes,
                                  const uint8_t *uv, size_t uv_bytes,
                                  unsigned width, unsigned height, unsigned stride,
                                  const uint8_t quantizers[2][64], size_t capacity,
                                  unsigned scale_shift,
                                  unsigned char **output, size_t *output_bytes);

int wonderlantern_nv16_jpeg(const uint8_t *y, size_t y_bytes,
                                  const uint8_t *uv, size_t uv_bytes,
                                  unsigned width, unsigned height, unsigned stride,
                                  const uint8_t quantizers[2][64], size_t capacity,
                                  unsigned char **output, size_t *output_bytes);

#endif

#endif /* HW_ARM_NIKON_Z9_JPEG_PUBLIC_H */
