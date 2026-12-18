/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_Z9_CAPTURE_NV16_PUBLIC_H
#define HW_ARM_NIKON_Z9_CAPTURE_NV16_PUBLIC_H

/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Functional capture stream: actual owned NV16 RAM -> configured outputs.
 * Internal 16-bit packing and Nikon filter/ISP algorithms are not emulated.
 * The semantic stream retains NV16; fixed-point phases/scales use a declared
 * nearest-sample convention. No CPU state, OS flags or camera files supplied.
 */
uint64_t capture_nv16_address(const uint32_t *c, unsigned off);

bool capture_nv16_span(NikonZ9State *s, uint64_t p, uint64_t n);

unsigned capture_nv16_coordinate(const uint32_t *f, unsigned at, bool y);

bool capture_nv16_prepare(NikonZ9State *s);

void capture_nv16_cancel(NikonZ9State *s);

void capture_nv16_try(NikonZ9State *s);

int capture_nv16_jpeg_owner(NikonZ9State *s, unsigned bank);

bool get_capture_nv16_model(Object *obj, Error **errp);

void set_capture_nv16_model(Object *obj, bool value, Error **errp);

char *get_capture_nv16_state(Object *obj, Error **errp);

#endif /* HW_ARM_NIKON_Z9_CAPTURE_NV16_PUBLIC_H */
