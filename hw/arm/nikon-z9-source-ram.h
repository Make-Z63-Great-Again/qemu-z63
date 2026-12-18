/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_Z9_SOURCE_RAM_PUBLIC_H
#define HW_ARM_NIKON_Z9_SOURCE_RAM_PUBLIC_H

/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Explicit functional D8 -> packed Y/UV RAM -> source1 RGB RAM route.
 * The packed12 layouts and BT.601 transform below are simulator contracts,
 * not measured Nikon formats/ISP arithmetic. Native configuration identifies
 * the paired RAM spans. Neither a firmware PC nor an application flag is used.
 * The existing functional Bayer tone path has eight-bit component precision;
 * twelve-bit storage does not make this original twelve-bit ISP processing.
 */

void source_ram_pack12(uint8_t *p, unsigned index, unsigned value);

unsigned source_ram_unpack12(const uint8_t *p, unsigned index);

bool source_ram_overlap(uint64_t a, uint64_t an, uint64_t b, uint64_t bn);

void video_source_ram_frame(NikonZ9State *s, const NikonRawPixels *pixels,
                                   uint64_t epoch);

bool get_video_source_ram_model(Object *obj, Error **errp);

void set_video_source_ram_model(Object *obj, bool value, Error **errp);

char *get_video_source_ram_state(Object *obj, Error **errp);

#endif /* HW_ARM_NIKON_Z9_SOURCE_RAM_PUBLIC_H */
