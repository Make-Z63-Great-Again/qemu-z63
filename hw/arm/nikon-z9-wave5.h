/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_Z9_WAVE5_PUBLIC_H
#define HW_ARM_NIKON_Z9_WAVE5_PUBLIC_H

/* SPDX-License-Identifier: GPL-2.0-or-later
 * Authored functional Wave5-compatible HEVC/AVC device. The compatible 5210
 * identity is an explicit virtual profile, not measured Nikon silicon.
 * Original microcode execution is required by default and is not available.
 * Explicit diagnostic mode: actual input RAM -> x265 -> actual output RAM.
 * Opaque code DMA checks never prove vendor ISA execution. No files or RTOS
 * flags are injected. The host reference buffers belong to this backend.
 */
#include "qemu/thread.h"
#include "nikon-wave5-codec.h"

#define WL_W5_BASE UINT64_C(0x16010000)
#define WL_W5_INSTANCES 4
#define WL_W5_REG(off) ((off) / 4)

typedef struct WlWave5Instance {
    bool created, configured, buffers, result, sequence_result, ring;
    unsigned width, height, depth, fps_n, fps_d;
    unsigned keyframe_period;
    unsigned source_index, bytes, nal_type, output_bus;
    unsigned main_surface;
    unsigned codec_mode;
    unsigned crop[4]; /* left, top, right, bottom: coded-surface pixels */
    int recon_index;
    uint32_t submit_tick, complete_tick;
    uint64_t pictures, output;
    uint64_t ring_physical;
    unsigned ring_bus, ring_capacity, ring_written;
    uint64_t work_physical;
    unsigned work_bus, work_capacity;
    bool report_requested;
    uint32_t header_lengths[4]; /* AUD, VPS (HEVC only), SPS, PPS; no prefix */
    WlHevcCodec *codec;
} WlWave5Instance;

typedef struct WlWave5Job {
    struct WlWave5State *owner;
    WlWave5Instance *instance;
    uint8_t *input;
    unsigned strides[3], source_index, nal_type;
    unsigned main_surface;
    uint64_t output, pts;
    unsigned capacity, input_bytes, output_bus;
    uint32_t input_crc;
    GByteArray *encoded;
    bool done, valid;
} WlWave5Job;

typedef struct WlWave5State {
    NikonZ9State *board;
    uint32_t regs[0x2000 / 4], pending, interrupt_mask;
    bool booted, sleeping, busy, lossless;
    unsigned last_command, instances, fio_address;
    uint32_t fio_data, fio_words[18];
    uint64_t writes, reads, commands, completions, rejections, resets;
    uint32_t external_reset_held;
    uint64_t external_resets;
    uint64_t boot_bytes, input_bytes, output_bytes;
    uint64_t boot_physical;
    uint32_t boot_crc, input_crc, output_crc;
    const char *boot_rejection, *source_rejection;
    WlWave5Instance instance[WL_W5_INSTANCES];
    WlWave5Job *job;
    QemuMutex lock;
    QEMUTimer *timer;
    qemu_irq irq;
} WlWave5State;

static const uint16_t wave5_fio_offsets[] = {
    0x88f0,0x88f4,0xfe10,0xfe14,0x8e10,0x8e14,0x9e10,0x9e14,
    0xfe0c,0xfec0,0xfee0,0xfea0,0xfea4,0xfea8,0xfeac,0xff00,
    0xfe64,0xfe6c
};

bool wave5_bus_stopped(WlWave5State *w);

bool wave5_fio(WlWave5State *w,uint32_t control);

bool wave5_address(NikonZ9State *s, uint64_t address, uint64_t bytes, uint64_t *physical);

bool wave5_code_address(WlWave5State *w,uint32_t address,uint64_t bytes,uint64_t *physical);

void wave5_irq_update(WlWave5State *w);

void wave5_complete(WlWave5State *w, unsigned reason);

uint32_t wave5_virtual_tick(void);

bool wave5_report(WlWave5State *w,WlWave5Instance *i);

void *wave5_encode_worker(void *opaque);

void wave5_tick(void *opaque);

bool wave5_snapshot(WlWave5State *w,WlWave5Instance *i,WlWave5Job *job);

bool wave5_command(WlWave5State *w,unsigned command,bool core_start);

/* The native movie power sequence asserts all seven bank8 bits16..22
 * after destroying its codec, and releases them before the next INIT.
 * Previously these writes only changed the bootstrap latch: CUR_PC stayed
 * nonzero and the original VDI returned CALLED_BEFORE on a fresh session.
 * Model the observed complete reset bundle, not an invented mapping of an
 * individual bit to a physical subcore. Active DMA/results remain protected.
 */
bool wave5_external_reset(NikonZ9State *s,hwaddr address,uint32_t value);

bool wave5_access(NikonZ9State *s,hwaddr address,uint64_t *value,unsigned size,bool write);

bool get_wave5_model(Object *obj,Error **errp);
char *get_wave5_irq(Object *obj,Error **errp);
void set_wave5_irq(Object *obj,const char *text,Error **errp);
void set_wave5_model(Object *obj,bool value,Error **errp);
bool get_wave5_lossless(Object *obj,Error **errp);
bool get_wave5_diagnostic(Object *obj,Error **errp);
void set_wave5_diagnostic(Object *obj,bool value,Error **errp);
void set_wave5_lossless(Object *obj,bool value,Error **errp);
char *get_wave5_state(Object *obj,Error **errp);

#endif /* HW_ARM_NIKON_Z9_WAVE5_PUBLIC_H */
