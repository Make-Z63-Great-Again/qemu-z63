/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_Z9_D980_PUBLIC_H
#define HW_ARM_NIKON_Z9_D980_PUBLIC_H

/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Functional external Bayer writer for the observed D980 mode2 profile.
 * Packed12 little-endian pairs and CFA-cell resampling are explicit lab
 * assumptions. Native format2/stride values alone do not prove the physical
 * wire packing, optical margins or actual sensor precision. */
bool primary_d980_description(NikonZ9State *s, const uint32_t *c,
    unsigned slot, unsigned *width, unsigned *height, unsigned *stride,
    uint64_t *encoded, uint64_t *physical);

bool primary_d980_ready(NikonZ9State *s);

uint8_t *primary_d980_pack12(const NikonRawPixels *p,
                                  unsigned width, unsigned height, unsigned stride);

/* Little-endian contiguous14-bit groups are an explicit lab hypothesis.
 * The native mode1 and pitch alone do not establish physical wire packing. */
uint8_t *primary_d980_pack14(const NikonRawPixels *p,
                                  unsigned width, unsigned height, unsigned stride);

bool primary_d980_receive(NikonZ9State *s, bool single_input);

void primary_d980_tick(NikonZ9State *s);

/* Admission diagnostics describe real device ownership, never a completion.
 * Native630 loses the third finite request before RAW production; retain the
 * small control transition sequence so reset and front ordering can be
 * compared without dumping image buffers or stopping the original CPU. */
void primary_d980_input_trace(NikonZ9State *s, const char *action,
                                     uint32_t previous, uint32_t value);

void primary_d980_single_cancel(NikonZ9State *s);

void primary_d980_single_tick(void *opaque);

void primary_d980_single_arm(NikonZ9State *s);

void primary_d980_single_mode(NikonZ9State *s, unsigned channel,
                                    uint32_t previous, uint32_t value);

#endif /* HW_ARM_NIKON_Z9_D980_PUBLIC_H */
