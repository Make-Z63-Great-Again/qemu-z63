/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_Z9_VIDEO_RAW_PUBLIC_H
#define HW_ARM_NIKON_Z9_VIDEO_RAW_PUBLIC_H

/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Functional internal video RAW transport. This authored WLVR/zlib envelope
 * is a simulator-only lossless transport, NOT Nikon compression. Both ends
 * run in modeled devices; original firmware instructions are unchanged.
 * External Bayer -> packed14 FIFO -> real packet RAM -> checked unpack ->
 * functional ISP. No CPU/RTOS flags, media files or display pixels supplied.
 */
#include <zlib.h>
#include "nikon-he-runtime.h"

/* These are provenance records for actual RAM, not hardware FIFO entries.
 * CPU-owned R3D packets can outlive both receiver banks. Growing metadata
 * neither copies pixels nor acknowledges a firmware/software consumer. */
unsigned video_raw_packet_slots(NikonZ9State *s);

WlRawPacketRecord *video_raw_packet_at(NikonZ9State *s,unsigned row);

bool video_raw_record_posted(NikonZ9State *s,unsigned row);


bool video_raw_descriptor(NikonZ9State *s);

void video_raw_decoder_irq_update(NikonZ9State *s);

/* Four original receiver destinations are independent RAM leases. Producer
 * W1C advances its write cursor, but never consumes compressed image bytes.
 * No software-RAW/R3D consumer is invented: only the modeled decoder releases
 * a packet after a complete RAM read, header validation and checked decode.
 * This bounded receiver-before-decoder queue is opt-in. Once the decoder
 * runs, retain the established downstream backpressure instead of assuming
 * that a producer ACK permits speculative pipeline depth or STOP disposal. */
unsigned video_raw_owned_packets(NikonZ9State *s);

unsigned video_raw_oldest_packet(NikonZ9State *s);

bool video_raw_has_decoder_packet(NikonZ9State *s);

/* Decode only the complete actual receiver RAM. Host-source compression
 * caches are deliberately inaccessible here. Caller still validates the
 * descriptor, RAM lease, epoch, active request and pending IRQ ownership. */
bool video_raw_he_pixels(NikonZ9State *s,uint64_t source,
                                unsigned capacity,unsigned w,unsigned h);

bool video_raw_decode(NikonZ9State *s);

/* Functional even-phase ROI on the declared sensor frame. Sampling uses
 * full-frame coordinates before cropping; resizing directly to the ROI
 * would change every pixel's field of view. Physical ISP math is unverified. */
uint8_t *video_raw_pack_window(const NikonRawPixels *p,
                                    unsigned source_w, unsigned source_h,
                                    unsigned left, unsigned top,
                                    unsigned width, unsigned height,
                                    unsigned pitch);

/* The native receiver posts four address pairs in either bank. Statusbit4
 * reaches the original callback which requests a new supplier quartet and
 * switches108. Signal it only after four whole RAM writes. A fresh bank needs
 * all eight newly written address words; W1C alone never replenishes it. */
bool video_raw_receiver_bank_ready(NikonZ9State *s);

unsigned video_raw_packet_destination(NikonZ9State *s,uint64_t address,unsigned capacity);

void video_raw_packet_overwrite(NikonZ9State *s,uint64_t address,unsigned capacity);

bool video_raw_receive(NikonZ9State *s);

void video_raw_tick(void *opaque);

bool get_video_raw_he_codec_model(Object *obj, Error **errp);
void set_video_raw_he_codec_model(Object *obj,bool value,Error **errp);
bool get_video_raw_transport_model(Object *obj, Error **errp);
bool get_video_raw_queued_input_model(Object *obj, Error **errp);
void set_video_raw_queued_input_model(Object *obj, bool value, Error **errp);
void set_video_raw_transport_model(Object *obj, bool value, Error **errp);
char *get_video_raw_transport_state(Object *obj, Error **errp);

bool get_video_raw_packet_ring_model(Object *obj, Error **errp);
void set_video_raw_packet_ring_model(Object *obj, bool value, Error **errp);
char *get_video_raw_packet_ring_state(Object *obj, Error **errp);

bool get_video_raw_receiver_banks_model(Object *obj, Error **errp);
void set_video_raw_receiver_banks_model(Object *obj, bool value, Error **errp);

#endif /* HW_ARM_NIKON_Z9_VIDEO_RAW_PUBLIC_H */
