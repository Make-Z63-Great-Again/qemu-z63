/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_EXPEED_VIDEO_PREVIEW_PUBLIC_H
#define HW_ARM_NIKON_EXPEED_VIDEO_PREVIEW_PUBLIC_H

/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Finite A1 byte8/packed10 NV12 RAM -> B3/B4/B5 preview outputs.
 * Functional nearest sampling/10-to-8 conversion, NOT Nikon ISP algorithms.
 * Native578 submits this independent RAM job during movie stop. No header,
 * codec, OS or camera-file completion is supplied by this device. */
#define WL_PREVIEW_BITS_A ((1u<<1)|(1u<<2)|(1u<<3)|(1u<<4)| \
    (1u<<8)|(1u<<9)|(1u<<10)|(1u<<11)|(1u<<14)|(1u<<15)| \
    (1u<<16)|(1u<<19)|(1u<<20))
#define WL_PREVIEW_BITS_B ((1u<<3)|(1u<<4)|(1u<<8)|(1u<<9)| \
    (1u<<10)|(1u<<11)|(1u<<14)|(1u<<15)|(1u<<16))
#define WL_PREVIEW_BITS_F 0x1fffU

void video_preview_written(NikonZ9State *s, unsigned i, unsigned off);

uint8_t video_preview_sample(const uint8_t *p, unsigned pitch,
                                    unsigned x, unsigned y, unsigned bits);

bool video_preview_transfer(NikonZ9State *s);

bool get_video_preview_model(Object *obj, Error **errp);
void set_video_preview_model(Object *obj, bool value, Error **errp);
char *get_video_preview_state(Object *obj, Error **errp);

#endif /* HW_ARM_NIKON_EXPEED_VIDEO_PREVIEW_PUBLIC_H */
