/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_EXPEED_CAPTURE_POOL_PUBLIC_H
#define HW_ARM_NIKON_EXPEED_CAPTURE_POOL_PUBLIC_H

/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Bounded physical NV16 producer records. Metadata never substitutes for
 * RAM, completion or a guest ACK. Count passes do not release a frame. */
bool capture_pool_overlap(uint64_t a, uint64_t n, uint64_t b, uint64_t m);

bool capture_pool_writable(NikonZ9State *s, const uint64_t *p,
                                  const uint64_t *n, unsigned count,
                                  unsigned records);

void capture_pool_record(NikonZ9State *s, unsigned kind, unsigned output,
                                uint64_t generation, uint64_t y, uint64_t uv,
                                unsigned w, unsigned h, unsigned stride);

bool capture_pool_current_owned(NikonZ9State *s);

int capture_pool_thumbnail_source(NikonZ9State *s, uint64_t y, uint64_t uv,
                                         unsigned w, unsigned h, unsigned stride);

bool capture_pool_border(NikonZ9State *s, const Ex7CaptureSurface *f,
                                 const uint32_t *c);

int capture_pool_jpeg_owner(NikonZ9State *s, unsigned bank);

bool capture_pool_small_owner(NikonZ9State *s, int owner);

void capture_pool_jpeg_complete(NikonZ9State *s, int owner, bool count);

bool get_capture_frame_pool(Object *obj, Error **errp);
void set_capture_frame_pool(Object *obj, bool value, Error **errp);
char *get_capture_frame_pool_state(Object *obj, Error **errp);

#endif /* HW_ARM_NIKON_EXPEED_CAPTURE_POOL_PUBLIC_H */
