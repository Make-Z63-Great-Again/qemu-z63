/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_EXPEED_MOTION_PUBLIC_H
#define HW_ARM_NIKON_EXPEED_MOTION_PUBLIC_H

/* SPDX-License-Identifier: GPL-2.0-or-later
 * Explicit functional FAST-9 and integer SAD translation, not Nikon KRAN.
 * Original messages19/1a/1b name initialization/KLT-RANSAC/FAST. The static
 * output view has32 header bytes,128x16 point records and20 trailer bytes.
 * Arithmetic, threshold, age word and translation classification below are
 * declared functional conventions; no CEVA instruction is executed.
 */
#define WL_MOTION_POINTS 128
#define WL_MOTION_RESULT_BYTES 0x834
typedef struct WlMotionPoint { uint16_t x, y, age; } WlMotionPoint;
typedef struct WlMotionHistory {
    uint8_t *previous;
    unsigned width, height, stride, count;
    WlMotionPoint points[WL_MOTION_POINTS];
} WlMotionHistory;

/* Functional MovingDetector adapter. Grid/descriptor ownership follows the
 * original ARM ABI; integer block SAD and threshold arithmetic below are
 * authored approximations, not executed XM6 instructions or Nikon MVD. */
typedef struct WlMovingWork {
    uint8_t *input[2];
    uint64_t sources[2], destinations[8], workspace;
    unsigned widths[2], heights[2], strides[2], pitches[8];
    unsigned center_x, center_y, threshold, workspace_bytes;
    int hint_x, hint_y;
    unsigned valid_cells, foreground_cells;
} WlMovingWork;
typedef struct WlMotionJob {
    QEMUTimer *timer;
    uint8_t *input;
    uint64_t config, source, result, workspace;
    unsigned width, height, stride, input_bytes, result_bytes, opcode, group;
    bool scheduled, ready, rx;
    WlMotionHistory history[2];
    WlMovingWork moving;
    uint64_t requests, completed, replies, acks, cancelled, bytes_read, bytes_written;
    uint32_t input_crc, result_crc, features, tracks, inliers, reject;
    int32_t dx, dy;
} WlMotionJob;

void motion_history_clear(WlMotionHistory *h);

void motion_job_reset(WlMotionJob *m);

unsigned motion_corner_score(const uint8_t *input, unsigned stride,
                                     unsigned x, unsigned y);

/* One strong candidate per16x16 cell followed by score order and8px
 * spacing keeps the pool bounded and spread over the actual image. */
unsigned motion_seed(WlMotionHistory *h, const uint8_t *input);

unsigned motion_patch_sad(const WlMotionHistory *h, const uint8_t *current,
                                  unsigned x, unsigned y, int dx, int dy);

int motion_median(int *values, unsigned count);

void motion_track(WlMotionJob *m, WlMotionHistory *h, uint8_t *result);

void motion_compute(WlMotionJob *m, uint8_t *result);

void moving_compute(WlMovingWork *w, uint8_t planes[8][4096],
                           uint8_t tail[16], uint8_t scratch[2048]);

#endif /* HW_ARM_NIKON_EXPEED_MOTION_PUBLIC_H */
