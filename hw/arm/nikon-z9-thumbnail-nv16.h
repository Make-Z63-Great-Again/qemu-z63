/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_Z9_THUMBNAIL_NV16_PUBLIC_H
#define HW_ARM_NIKON_Z9_THUMBNAIL_NV16_PUBLIC_H

/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Native-derived A2 RAM -> B4/F4; functional nearest NV16, no physical ISP.
 * Completed capture NV16 or movie small/mid NV12 supplies a finite request. */
/* Only completed small/mid movie NV12/NV16 outputs have this provenance.
 * RAM control has no independent authority to guess a chroma layout. */
int video_preview_source(NikonZ9State *s, uint64_t y, uint64_t uv,
                                unsigned w, unsigned h, unsigned pitch);

bool capture_thumbnail_prepare(NikonZ9State *s);

void capture_thumbnail_run(NikonZ9State *s);

bool get_capture_thumbnail_model(Object *obj, Error **errp);

void set_capture_thumbnail_model(Object *obj, bool value, Error **errp);

char *get_capture_thumbnail_state(Object *obj, Error **errp);

#endif /* HW_ARM_NIKON_Z9_THUMBNAIL_NV16_PUBLIC_H */
