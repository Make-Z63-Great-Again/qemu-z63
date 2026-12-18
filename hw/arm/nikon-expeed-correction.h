/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_EXPEED_CORRECTION_PUBLIC_H
#define HW_ARM_NIKON_EXPEED_CORRECTION_PUBLIC_H

/* SPDX-License-Identifier: GPL-2.0-or-later
 * Functional calibration initialization and generic same-CFA neighbor plan.
 * Original instruction execution/vendor transforms remain unsupported.
 * Internal state is owned by this host model, never guest flags.
 */
#define WL_CPC_PARAMETER_BYTES 132
#define WL_CPC_CALIBRATION_BYTES 1504
#define WL_CPC_CONTEXT_BYTES 2304
typedef struct WlCorrectionPoint {
    uint16_t x, y;
    uint32_t row_offset, sample_index, cfa_phase, column_block, neighbor_count;
    uint32_t neighbors[4];
} WlCorrectionPoint;
typedef struct WlCorrectionWork {
    bool queued, configured, rx;
    uint32_t opcode, reject, raw_count, parameter_crc, calibration_crc, context_crc;
    uint64_t parameter, calibration;
    uint32_t width, height, stride, frame_bytes;
    uint8_t parameters[WL_CPC_PARAMETER_BYTES];
    uint8_t payload[WL_CPC_CALIBRATION_BYTES];
    uint8_t context[WL_CPC_CONTEXT_BYTES];
    WlCorrectionPoint plan[50];
    uint32_t plan_count, plan_crc;
    uint64_t requests, completed, replies, acks, cancelled, resets;
    uint64_t parameter_bytes_read, calibration_bytes_read, internal_bytes_written;
} WlCorrectionWork;

void correction_reset(WlCorrectionWork *c);

void correction_initialize(WlCorrectionWork *c);

#endif /* HW_ARM_NIKON_EXPEED_CORRECTION_PUBLIC_H */
