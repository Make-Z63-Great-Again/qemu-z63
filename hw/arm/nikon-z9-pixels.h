/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_Z9_PIXELS_PUBLIC_H
#define HW_ARM_NIKON_Z9_PIXELS_PUBLIC_H

/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Functional streaming RAW -> IMPRSZ output exploration. Run234 provides
 * A0/B0..2/F0..2 and bank0 descriptors. 40c2590c registers INTID6a.
 * Resampling, NV12/NV16 selection, ring pacing and frame bit0 are explicit
 * model assumptions; this does not emulate physical EXPEED processing. */
void raw_pipeline_irq_update(NikonZ9State *s);

bool raw_pipeline_address(NikonZ9State *s, uint64_t encoded,
                                 uint64_t bytes, uint64_t *physical);

/* Input timing is independent of IMPRSZ destination setup. Original ZR
 * 412aa7a0 maps primary subgroup1 bit29 to source wait400000; Z9 uses the
 * same cause at410b6ae8. No OS state is written by the device. This source
 * model produces no guest DMA, resize completion or saved RAW file. */
void raw_source_boundary_receive(NikonZ9State *s, bool single_input);

void raw_source_boundary_tick(NikonZ9State *s);

bool get_raw_source_boundary_model(Object *obj, Error **errp);

void set_raw_source_boundary_model(Object *obj, bool value, Error **errp);

char *get_raw_source_boundary_state(Object *obj, Error **errp);

/* Functional histogram bins, not the original ISP statistic algorithm.
 * The original reader exposes256 24-bit words for Y, or three such arrays.
 * This approximation bins the selected completed output's active pixels;
 * padding is excluded. Source index0..2 and Y-vs-RGB selection are declared
 * functional routing, not verified physical EXPEED register semantics.
 * No raw-source screenshot or LCD destination participates in this path. */
unsigned raw_histogram_clip(int value);

void raw_histogram_complete(NikonZ9State *s, unsigned source);

#include "nikon-expeed-main-output.h"
#include "nikon-z9-source-ram.h"


/* Read-only bounded gate history, retained across source STOP. */
void raw_admission_observe(NikonZ9State *s, bool primary, bool secondary,
    bool sensor_secondary, const NikonRawPixels *pixels);

void raw_admission_json(NikonZ9State *s,GString *out);

void raw_pipeline_tick(void *opaque);

bool get_raw_pipeline_model(Object *obj, Error **errp);

void set_raw_pipeline_model(Object *obj, bool value, Error **errp);

char *get_raw_pipeline_state(Object *obj, Error **errp);

bool get_raw_pipeline_1514_completion_model(Object *obj, Error **errp);

void set_raw_pipeline_1514_completion_model(Object *obj, bool value, Error **errp);

char *get_raw_pipeline_1514_completion_state(Object *obj, Error **errp);

bool get_raw_pipeline_151c_completion_model(Object *obj, Error **errp);

void set_raw_pipeline_151c_completion_model(Object *obj, bool value, Error **errp);

char *get_raw_pipeline_151c_completion_state(Object *obj, Error **errp);

bool get_raw_pipeline_input_pair_model(Object *obj, Error **errp);

void set_raw_pipeline_input_pair_model(Object *obj, bool value, Error **errp);

char *get_raw_pipeline_input_pair_state(Object *obj, Error **errp);

#endif /* HW_ARM_NIKON_Z9_PIXELS_PUBLIC_H */
