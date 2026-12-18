/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_WAVE5_CODEC_PUBLIC_H
#define HW_ARM_NIKON_WAVE5_CODEC_PUBLIC_H

/* SPDX-License-Identifier: GPL-2.0-or-later
 * Authored functional HEVC/AVC backend. Uses installed public x265/x264 APIs;
 * no Nikon firmware, microcode or compression implementation is included.
 * Input planes are immutable actual DMA snapshots, never preview upshifts.
 */
#include <x265.h>
#include <x264.h>

typedef struct WlHevcCodec {
    const x265_api *api;
    x265_param *param;
    x265_encoder *encoder;
    x264_param_t *avc_param;
    x264_t *avc_encoder;
    unsigned codec_mode; /* Explicit Wave5 convention: 1 HEVC, 3 AVC. */
    unsigned width, height, depth;
    uint64_t frames;
} WlHevcCodec;

void wl_hevc_close(WlHevcCodec *codec);

WlHevcCodec *wl_hevc_open(unsigned width, unsigned height, unsigned depth,
                               unsigned fps_n, unsigned fps_d, bool lossless,
                               unsigned keyframe_period);

WlHevcCodec *wl_video_open(unsigned mode, unsigned width, unsigned height, unsigned depth,
                                unsigned fps_n, unsigned fps_d, bool lossless,
                                const unsigned crop[4], unsigned keyframe_period);

bool wl_header_nal(GByteArray *output, const uint8_t *data,
                          unsigned bytes, uint32_t *length);

bool wl_hevc_headers(WlHevcCodec *codec, GByteArray *output,
                            unsigned options, uint32_t lengths[4]);

bool wl_hevc_picture(WlHevcCodec *codec, uint8_t *planes[3], const unsigned strides[3],
                            uint64_t pts, GByteArray *output, unsigned *nal_type);

#endif /* HW_ARM_NIKON_WAVE5_CODEC_PUBLIC_H */
