/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_EXPEED_DSP_BOOT_PUBLIC_H
#define HW_ARM_NIKON_EXPEED_DSP_BOOT_PUBLIC_H

/* SPDX-License-Identifier: GPL-2.0-or-later
 * Functional DSP boot interface; no CEVA instructions are executed.
 * Original ZR ARM path:40e2ee50 ->40e0a71c ->40e0aca0 ->40e98130.
 * Port1 receives messages; port0 acknowledges outgoing messages. The
 * descriptor encodes a mailbox slot, not the nine-word payload length.
 */
#define WL_DSP_BOOT_CHANNELS 3
#define WL_DSP_BOOT_SLOTS 8
#define WL_DSP_BOOT_DELAY_NS 1000000
#define WL_DSP_SESSION_ALLOCATION_BYTES 0x56e40
#define WL_DSP_SESSION_WORKSPACE_BYTES 0x44e00
#define WL_DSP_MODULE_WORKSPACE_BYTES 0x384d00
#include <zlib.h>
#include "nikon-expeed-motion.h"
#include "nikon-expeed-correction.h"
typedef struct WlDspBootChannel {
    QEMUTimer *timer, *tx_timer;
    QEMUTimer *init_timer;
    NikonZ9State *owner;
    unsigned channel;
    qemu_irq irq, tx_irq;
    uint32_t claims[8], lengths[8], destinations[8], tx[8][16], rx[16], core_control;
    uint32_t tx_written[8], last_tx[16], last_tx_written, last_tx_control;
    uint32_t last_tx_claim, last_tx_route, last_tx_destination;
    unsigned tx_slot;
    bool reset_held, scheduled, booted, rx_pending, tx_scheduled, tx_pending;
    uint64_t requests, replies, acknowledgements, cancelled;
    uint64_t tx_requests, tx_confirmations, tx_acks, tx_cancelled;
    bool init_scheduled, init_ready, init_configured, rx_is_init;
    uint32_t init_opcode, init_group, init_program_bytes[2], init_crc[2];
    uint8_t *init_program[2];
    uint64_t init_parameter, init_workspace;
    uint32_t init_workspace_bytes;
    uint64_t init_requests, init_completed, init_replies, init_acks, init_cancelled;
    uint32_t init_reject_code;
    uint64_t init_debug_parameter, init_debug_window[3], init_debug_header[9];
    WlMotionJob motion;
    WlCorrectionWork correction;
    bool init_is_correction;
} WlDspBootChannel;
typedef struct WlDspBootState {
    WlDspBootChannel channels[3];
} WlDspBootState;
static const hwaddr wl_dsp_csrs[] = {0x1c800000, 0x1d800000, 0x1fc00000};
static const hwaddr wl_dsp_mailboxes[] = {0x1c802000, 0x1d802000, 0x1fc02000};
static const unsigned wl_dsp_rx_irqs[] = {78, 82, 74};

void dsp_boot_irq_update(WlDspBootChannel *d);
/* Explicit functional session initialization. Program data remains opaque;
 * no CEVA/NeuPro instruction or inference is executed. Unknown processing
 * commands do not acquire a successful result from this backend. */
bool dsp_session_ram_address(NikonZ9State *s, unsigned channel,
                                    uint32_t local, uint32_t bytes, uint64_t *physical);
bool dsp_session_overlap(uint64_t a, uint32_t na, uint64_t b, uint32_t nb);
bool dsp_correction_submit(NikonZ9State *s, WlDspBootChannel *d,
                                  const uint32_t *words, uint32_t written);
void dsp_motion_try_reply(WlDspBootChannel *d);
void dsp_motion_complete(void *opaque);
bool dsp_motion_submit(NikonZ9State *s, WlDspBootChannel *d,
                               const uint32_t *words, uint32_t written);
bool dsp_moving_submit(NikonZ9State *s, WlDspBootChannel *d,
                              const uint32_t *words, uint32_t written);
bool dsp_session_program_address(NikonZ9State *s, unsigned channel,
                                        uint32_t local, uint32_t bytes, uint64_t *physical);
void dsp_session_program_free(WlDspBootChannel *d);
void dsp_session_try_reply(WlDspBootChannel *d);
void dsp_session_initialize(void *opaque);
bool dsp_session_submit(NikonZ9State *s, WlDspBootChannel *d,
                               const uint32_t *words, uint32_t written_mask);
void dsp_boot_tx_complete(void *opaque);
void dsp_boot_complete(void *opaque);
bool dsp_boot_program_present(NikonZ9State *s, unsigned channel);
bool dsp_boot_csr_write(NikonZ9State *s, hwaddr addr,
                               uint64_t value, unsigned size);
bool dsp_boot_status_access(NikonZ9State *s, hwaddr addr,
                                  uint64_t *value, unsigned size, bool write);
bool dsp_boot_mailbox_access(NikonZ9State *s, hwaddr addr,
                                    uint64_t *value, unsigned size, bool write);
void dsp_boot_init(NikonZ9State *s, DeviceState *gic);
bool get_dsp_boot_mailbox_model(Object *obj, Error **errp);
void set_dsp_boot_mailbox_model(Object *obj, bool value, Error **errp);
bool get_dsp_session_init_model(Object *obj, Error **errp);
void set_dsp_session_init_model(Object *obj, bool value, Error **errp);
bool get_dsp_motion_functional_model(Object *obj, Error **errp);
void set_dsp_motion_functional_model(Object *obj, bool value, Error **errp);
char *get_dsp_motion_state(Object *obj, Error **errp);
bool get_dsp_correction_init_model(Object *obj, Error **errp);
void set_dsp_correction_init_model(Object *obj, bool value, Error **errp);
char *get_dsp_correction_state(Object *obj, Error **errp);
char *get_dsp_boot_mailbox_state(Object *obj, Error **errp);

#endif /* HW_ARM_NIKON_EXPEED_DSP_BOOT_PUBLIC_H */
