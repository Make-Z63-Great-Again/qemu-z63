/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_EXPEED_LOSSLESS_PUBLIC_H
#define HW_ARM_NIKON_EXPEED_LOSSLESS_PUBLIC_H

/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Copyright (C) 2026 RdWing */
/* Nikon 14-bit lossless output for the observed Z8 C3.11 F0 profile.
 * This encodes a guest-produced packed Bayer buffer. It does not implement
 * the physical codec, its timing, lossy modes, HE or HE*.
 * Format reference: LibRaw's nikon_load_raw in src/decoders/decoders_dcraw.cpp
 * (https://github.com/LibRaw/LibRaw). The canonical code lengths and category
 * ordering below describe the 14-bit lossless bitstream format.
 */
#ifndef NIKON_Z8_LOSSLESS_H
#define NIKON_Z8_LOSSLESS_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct NikonZ8LosslessBits {
    uint8_t *out;
    size_t capacity, used;
    uint32_t pending;
    unsigned held;
} NikonZ8LosslessBits;

bool nikon_z8_lossless_put(NikonZ8LosslessBits *b,
                                unsigned value, unsigned bits);

/* Input rows contain four little-endian 14-bit samples per seven bytes.
 * Row padding is ignored. Output is a continuous MSB-first Huffman stream.
 * The four predictors must match the NEF's F0 linearization metadata.
 * A failure leaves *written=0; callers must not DMA partial output or raise
 * completion. Input/output buffers must not overlap.
 */
bool nikon_z8_lossless14_encode(const uint8_t *input, size_t input_size,
    unsigned width, unsigned height, unsigned stride, const uint16_t seeds[4],
    uint8_t *output, size_t capacity, size_t *written);
#endif

#endif /* HW_ARM_NIKON_EXPEED_LOSSLESS_PUBLIC_H */
