/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_EXPEED_PROGRAMMED_CLOCK_PUBLIC_H
#define HW_ARM_NIKON_EXPEED_PROGRAMMED_CLOCK_PUBLIC_H

/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Functional programmed-channel waveform from the explicit source clock.
 * Native drivers register fifteen distinct channel callbacks and commit
 * independent configuration. This implements the observed 06011000/20 mode
 * class at one edge per explicit source period. The parameter units, waveform
 * phases and physical timing are not established. No image completion, DMA,
 * application notification or firmware address is selected here.
 * Channels zero and one retain their existing independent producers.
 */

uint32_t programmed_clock_configured_mask(NikonZ9State *s);

uint32_t programmed_clock_armed_mask(NikonZ9State *s);

void programmed_clock_tick(NikonZ9State *s);

bool get_event_programmed_clock_model(Object *obj, Error **errp);

void set_event_programmed_clock_model(Object *obj, bool value, Error **errp);

char *get_event_programmed_clock_state(Object *obj, Error **errp);

#endif /* HW_ARM_NIKON_EXPEED_PROGRAMMED_CLOCK_PUBLIC_H */
