/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_Z63_Z9LAB_INTERNAL_PUBLIC_H
#define HW_ARM_NIKON_Z63_Z9LAB_INTERNAL_PUBLIC_H

/*
 * Nikon Z 6III -- ../z9-qemu's capture-side models, carried in.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This file is qemu/nikon-z9-lab.c from ../zr-qemu (WonderLantern's shared
 * EXPEED 7 bring-up board; GPL-2.0-or-later), sha256 <hash>,
 * written by z63-tools/import_z9lab.py with the edits that script lists:
 * a plain object instead of a machine, a compat flag that turns its strict
 * stop into a reported miss, its CPU-patch lines removed, and an attachment
 * section at the end. How the Z 6III board uses it, and what has been
 * checked against this image, is in hw/arm/nikon-z63-z9lab.h. Do not edit
 * by hand: change the script, or ../z9-qemu, and re-run it.
 */
/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Nikon Z9 C5.32 bring-up board. Experimental, not a hardware specification.
 * Input evidence and all unverified mappings: ../README.md.
 * Deliberately independent of the frozen Z7 board and its CPU/GIC patches.
 */
#include "qemu/osdep.h"
#ifdef _WIN32
/* windows.h legacy macros; every one of these is an ordinary
 * identifier in the code carried in here. */
#undef near
#undef far
#undef interface
#endif
#include "qemu/cutils.h"
#include <math.h>
#include "qapi/error.h"
#include "qobject/qlist.h"
#include "qemu/error-report.h"
#include "qemu/units.h"
#include "qemu/module.h"
#include "qemu/timer.h"
#include "hw/arm/boot.h"
#include "hw/arm/machines-qom.h"
#include "hw/boards.h"
#include "hw/core/cpu.h"
#include "hw/loader.h"
#include "hw/irq.h"
#include "hw/qdev-properties.h"
#include "hw/sysbus.h"
#include "hw/pci/pci_host.h"
#include "hw/pci-host/designware.h"
#include "hw/intc/arm_gicv3_common.h"
#include "system/address-spaces.h"
#include "system/cpus.h"
#include "system/qtest.h"
#include "system/runstate.h"
#include "exec/icount.h"
#include "ui/console.h"
#include "target/arm/cpu.h"
#include "target/arm/arm-powerctl.h"
#include "nikon-raw-pixels.h"

#define TYPE_NIKON_Z9_LAB "nikon-z63-z9lab"
#define Z9_NAND_MAIN 2048u
#define Z9_NAND_SPARE 64u
#define Z9_NAND_PAGE (Z9_NAND_MAIN + Z9_NAND_SPARE)
#define Z9_NAND_PPB 64u
#define Z9_NAND_PAGES (2048u * Z9_NAND_PPB)
#define Z9_PATH_MAX_EDGES 32768u
OBJECT_DECLARE_SIMPLE_TYPE(NikonZ9State, NIKON_Z9_LAB)

typedef struct WlRawPacketRecord {
    bool owned;
    uint64_t address, epoch;
    uint32_t capacity, width, height, descriptor_slot;
} WlRawPacketRecord;

typedef struct Z9MultiCounter {
    NikonZ9State *owner;
    QEMUTimer *timer;
    unsigned channel;
    uint32_t count, pending, periods, pwm_pulse;
    bool pwm_initialized, pwm_polarity;
    int64_t epoch_ns;
    uint64_t expirations;
    bool running, reset;
} Z9MultiCounter;
typedef struct {
    hwaddr base;
    uint32_t bytes;
} nikon_z63_z9lab_anon_dsp_load_ram_t;
extern const nikon_z63_z9lab_anon_dsp_load_ram_t dsp_load_ram[8];

/* Opt-in storage for the union of 21 original C5.32 software pool extents.
 * Native 148 pool owners and paused-CPU translations establish the addresses;
 * they do not measure physical DRAM capacity or a sensor layout. Keep the
 * observed 512-byte gap unmapped. RAM is demand-backed, never prefilled with
 * scene pixels, and produces no readiness or image-completion event.
 * Evidence: ../evidence/z9-image-bank-149-profile.json. */
typedef struct ImageBankRange {
    hwaddr base, end;
} ImageBankRange;
extern const ImageBankRange image_bank_ranges[2];
extern const ImageBankRange zr_image_bank_ranges[1];
const ImageBankRange *image_bank_layout(Object *obj, unsigned *count);
uint64_t image_bank_bytes(Object *obj);

/* External clock fixture: complete 16-bit words, not pin-level SPI timing. */
typedef struct Z9SerialTransfer {
    bool linked;
    unsigned txch, rxch, units, sent, received;
    unsigned head, queued;
    uint16_t tx_fifo[64];
    uint64_t src, dst;
} Z9SerialTransfer;

typedef struct Z9SerialPIO {
    bool active;
    uint16_t tx[64], rx[64];
    unsigned tx_head, tx_queued, rx_head, rx_queued, word_bits;
    uint32_t conditions, pending, start;
    uint64_t written, clocked, read;
} Z9SerialPIO;

/* Native 40269198/91c8 writes, 4026e924 space polling; 64 transport
 * slots are provisioned, not a measured hardware depth. The synchronous
 * consumer assembles packets separately, and commits only complete packets. */
typedef struct Z9PathEdge {
    double x0, y0, x1, y1;
} Z9PathEdge;

typedef struct Z9Graphics {
    uint32_t fifo[64];
    unsigned head, queued;
    uint32_t header, payload[4095];
    unsigned wanted, received;
    bool trailer, fault;
    uint32_t table_address;
    uint32_t parameters[4096];
    uint32_t param10, param11;
    uint32_t vectors[4096], config45[4096], config46[0x80];
    uint32_t config47[4096], config48[4096];
    uint64_t barriers, empty_engine_syncs;
    /* Explicit functional image model, not a reconstruction of the GV380T
     * instruction ISA. Only measured selectors and image states are accepted. */
    uint32_t image_selector, image_control[2], image_geometry[5];
    uint32_t path_direction;
    uint32_t image_matrix[9];
    uint32_t color_tables[6][256];
    bool color_written[6][256], color_matrix_valid, color_offset_valid;
    bool yuv_forward_valid, yuv_inverse_valid;
    bool image_initialized, image_pending;
    uint64_t image_jobs, image_pixels, image_syncs;
    uint64_t image_source, image_target;
    bool path_controls[2], path_pending;
    uint32_t path_matrix[9], path_paint_matrix[2][6], path_paint_mask, path_paint_valid;
    bool path_glyph;
    uint32_t glyph_translation[2];
    unsigned inline_path_phase;
    unsigned inline_path_end;
    Z9PathEdge path_edges[Z9_PATH_MAX_EDGES];
    unsigned path_edge_count, path_kind, stroke_cap, stroke_join;
    bool stroke_cap_valid, stroke_join_valid;
    uint64_t path_program, path_jobs, path_pixels, path_target, path_descriptors;
    uint64_t path_covered_samples, path_partial_pixels;
    unsigned path_samples_per_axis;
    unsigned clear_phase;
    uint32_t clear_geometry[5], clear_color;
    uint64_t clear_jobs, clear_pixels, clear_target;
    uint32_t irq_mask, pending, buffer70, config74;
    uint32_t fifo2[128], regs2[8], header2, payload2;
    unsigned head2, queued2, phase2;
    bool trailer2, fault2;
    uint64_t words2, packets2, fences2;
    uint32_t geometry2[10];
    unsigned geometry2_received;
    uint64_t zr_secondary_jobs, zr_secondary_pixels;
    uint64_t zr_secondary_source, zr_secondary_color, zr_secondary_alpha;
    unsigned zr_secondary_width, zr_secondary_height;
    unsigned ring_head, ring_pending, descriptor_words;
    bool ring_fault;
    uint64_t descriptors, descriptor_reads;
    uint64_t last_ring_phys, last_command_phys;
    uint32_t last_descriptor[2];
    uint32_t tables[2][192];
    uint64_t words, packets, table_words;
} Z9Graphics;

typedef struct Z9Engine1518 {
    uint32_t config[0x2000 / 4];
    uint64_t lut[8][128];
    unsigned lut_bank, lut_cursor;
    bool lut_selected, lut_low_pending;
    uint32_t lut_low, pending;
    uint64_t lut_entries, reset_pulses;
    qemu_irq irq;
    bool irq_level;
    uint64_t drains, drain_acks;
    uint64_t stream_frames, stream_acks, stream_cancelled;
    uint32_t z63_frames;    /* z63-lv-frame-done: frames since the gate opened */
} Z9Engine1518;

typedef struct Ex7OwnedRaw {
    uint64_t address, bytes, frame, hash;
    uint32_t geometry, pitch;
    bool acknowledged;
} Ex7OwnedRaw;

typedef struct Ex7RawTransport {
    qemu_irq frame_irq;
    uint32_t frame_pending, frame_result_bytes;
    uint64_t frame_jobs, frame_bytes, frame_frame;
    uint64_t conversion_jobs, conversion_bytes;
    bool last_conversion;
    uint64_t frame_source, frame_target;
    uint64_t frame_hash, frame_readback, frame_acks;
    uint64_t frame_input_hash, reencode_jobs;
    uint32_t reprogram_fields;
    uint32_t iface, subscription;   /* z63: `interface` is a windows.h macro */
    uint64_t control_writes, empty_w1cs;
    uint32_t parameters[0x42c / 4];
    uint64_t parameter_writes;
    uint32_t descriptors[10];
    uint64_t descriptor_writes;
} Ex7RawTransport;

typedef struct Ex7JPEGPort {
    qemu_irq irq;
    uint32_t pending, core, height;
    bool result_valid;
    uint64_t bytes, capacity, jobs, acks, core_acks;
} Ex7JPEGPort;

typedef struct Ex7CaptureSurface {
    bool valid, committed, thumbnail_used;
    unsigned kind, output, width, height, stride;
    uint64_t generation, serial, y, uv, count_passes, commits;
} Ex7CaptureSurface;

struct NikonZ9State {
    Object parent;
    uint64_t ram_size;      /* z63: was s->ram_size */
    MemoryRegion *z63_dram; /* z63: was MACHINE(s)->ram (PCIe DMA) */
    bool compat;            /* z63: misses are reported, not stopped */
    bool compat_miss;
    uint64_t compat_misses;
    MemoryRegion image_ram;
    MemoryRegion image_bank_ram[ARRAY_SIZE(image_bank_ranges)];
    bool image_bank_model;
    MemoryRegion boot_mailbox;
    MemoryRegion service_sram;
    MemoryRegion low_service_ram;
    bool low_service_ram_model;
    bool low_service_status_valid;
    uint32_t low_service_status_input;
    uint64_t low_service_status_reads;
    bool service_controller_model;
    bool service_core_event_model;
    bool service_controller_status_valid;
    uint32_t service_controller_status_input;
    uint64_t service_controller_status_reads;
    uint64_t service_controller_writes[6];
    bool service_cluster_inputs_valid;
    uint32_t service_cluster_ready_input;
    uint32_t service_cluster_busy_input;
    uint32_t service_cluster_completion_input;
    bool service_cluster_completed;
    uint64_t service_cluster_reads[3];
    uint32_t service_cluster_regs[6];
    uint64_t service_cluster_writes[7];
    MemoryRegion helper_sram;
    MemoryRegion dsp_load_ram[ARRAY_SIZE(dsp_load_ram)];
    MemoryRegion unknown;
    MemoryRegion boot_dma;
    uint32_t dma[6][0x80 / 4];
    qemu_irq dma_irq[6];
    uint32_t power_status;
    uint32_t peripheral_release8;
    bool yuvcmp_released, yuvcmp_config_model, yuvcmp_channels_model;
    uint64_t yuvcmp_arms, yuvcmp_stops;
    uint32_t yuvcmp_config[0x22000 / 4];
    uint64_t yuvcmp_config_writes, yuvcmp_local_resets;
    uint64_t yuvcmp_reset_asserts, yuvcmp_reset_releases;
    uint32_t graphics_config18;
    uint32_t graphics_config80;
    Z9Graphics graphics;
    Z9Engine1518 engine1518[3];
    bool graphics_image_model;
    bool graphics_path_model;
    bool graphics_clear_model;
    uint8_t uart[0x40];
    uint32_t serial_reset[11];
    uint32_t serial_config[11][10];
    uint32_t gpio_irq_config[2][7];
    bool ccomp_gpio_model, ccomp_gpio_request, ccomp_gpio_level;
    qemu_irq ccomp_gpio_irq;
    QEMUTimer *ccomp_gpio_timer;
    uint64_t ccomp_gpio_requests, ccomp_gpio_responses, ccomp_gpio_acks;
    bool capture_gpio_model;
    qemu_irq capture_gpio_irq[2];
    uint32_t capture_gpio_levels;
    uint64_t capture_gpio_edges, capture_gpio_acks;
    uint32_t control_17a032c;
    uint32_t control_17a0010[4];
    uint32_t usb_soc_config[4];
    uint32_t zr_control1782_config[5];
    bool zr_sd_empty_fixture;
    uint32_t zr_display_shared_config[5];
    uint32_t zr_display_output_config[0x414 / 4];
    bool zr_dsi_command_model;
    uint8_t zr_dsi_payload[1024], zr_dsi_last_payload[1024];
    unsigned zr_dsi_payload_bytes, zr_dsi_last_bytes;
    uint32_t zr_dsi_last_header, zr_dsi_ulps, zr_dsi_error_status;
    uint32_t zr_dsi_bad_header, zr_dsi_bad_bytes, zr_dsi_missing_bytes;
    uint64_t zr_dsi_packets, zr_dsi_bytes, zr_dsi_underflows;
    bool zr_dsi_display_on, zr_dsi_sleep_out;
    bool zr_lcd_control_fixture;
    uint64_t zr_lcd_control_monitors, zr_lcd_control_writes;
    unsigned zr_lcd_control_last_bytes;
    uint8_t zr_lcd_control_last_payload[16];
    uint32_t usb_phy6_config[0x3c / 4];
    uint32_t reset_17a0300;
    uint32_t nand_regs[0x2100 / 4];
    uint32_t nand_features[256];
    GHashTable *nand_pages;
    uint64_t nand_operations;
    qemu_irq nand_irq;
    /* Original copied 44f21ec4 / 44f22120; opt-in functional NOR only.
     * The existing 128 MiB image aperture and incomplete zero-fill backing
     * are retained. It is not a recovered camera flash image or chip ID. */
    bool nor_model, nor_wel, nor_busy, nor_program_active;
    uint32_t nor_regs[0xb8 / 4], nor_command, nor_command_address, nor_response, nor_flags;
    uint32_t nor_offset, nor_length, nor_received, nor_erase_length;
    uint8_t nor_program[256];
    QEMUTimer *nor_command_timer, *nor_media_timer;
    uint64_t nor_commands, nor_erases, nor_programs, nor_bytes, nor_errors;
    uint32_t peripheral_global[3];
    uint32_t peripheral24[24][7];
    qemu_irq peripheral24_irq[24];
    Z9SerialTransfer serial_transfer[11];
    Z9SerialPIO serial_pio[11];
    qemu_irq serial_irq[11];
    char *serial_last_tx;
    bool serial8_write_peer_enabled;
    QEMUTimer *serial8_write_peer_timer;
    uint64_t serial8_write_peer_descriptor, serial8_write_peer_limit;
    uint64_t serial8_write_peer_words, serial8_write_peer_batches;
    const char *serial8_write_peer_fault;
    GChecksum *serial8_write_peer_source_hash, *serial8_write_peer_wire_hash;
    bool serial_write_peer_enabled;
    bool audio_register_retention;
    GHashTable *audio_register_map;
    unsigned audio_register_phase, audio_register_address;
    uint64_t audio_register_writes, audio_register_reads, audio_register_reset_reads, audio_program_writes;
    QEMUTimer *serial_write_peer_timer;
    uint64_t serial_write_peer_descriptor, serial_write_peer_limit;
    uint64_t serial_write_peer_words, serial_write_peer_batches;
    const char *serial_write_peer_fault;
    GChecksum *serial_write_peer_source_hash, *serial_write_peer_wire_hash;
    uint32_t peripheral_pair[2];
    uint32_t general_dma[8][9];
    qemu_irq general_dma_irq[8];
    uint32_t multi_io_control[3];
    uint32_t multi_io_preload;
    uint32_t multi_io_loaded[13];
    uint32_t multi_io_config[13][16];
    uint32_t multi_io_irq[13][3];
    bool multi_io_counter_model;
    Z9MultiCounter multi_counter[10];
    qemu_irq multi_counter_irq[10];
    bool adc_fixture, adc_input_valid;
    uint16_t adc_input[4], adc_samples[4];
    uint32_t adc_control, adc_timing, adc_config, adc_status;
    uint32_t adc_threshold[2];
    uint64_t adc_conversions;
    qemu_irq adc_irq;
    uint32_t serial5_config[5][4];
    bool serial5_audio_config_model;
    bool serial5_audio_idle_drain_model;
    uint64_t serial5_audio_idle_drain_reads[5];
    uint32_t serial5_audio_config[5][4];
    uint32_t serial5_audio_enable;
    uint64_t serial5_audio_writes, serial5_audio_starts, serial5_audio_stops;
    bool serial5_audio_sample_enabled[5];
    uint32_t serial5_audio_samples[5][4];
    uint64_t serial5_audio_sample_updates, serial5_audio_sample_reads;
    unsigned serial5_pcm_phase[5];
    uint64_t serial5_pcm_blocks[5], serial5_pcm_words[5], serial5_pcm_irqs[5];
    qemu_irq clock_irq;
    uint32_t engine_config[3];
    uint32_t engine_hold[2], engine_bank[2];
    uint32_t engine_arm[2][7];
    uint32_t engine_setup_hold[2][3], engine_shared_hold[4];
    uint32_t engine_output_select[2], engine_output_enable[2];
    bool engine1548_config_model;
    bool engine1548_control_model;
    uint32_t engine1548_control[2][2];
    uint32_t engine1548_subunit_control[2][2];
    uint64_t engine1548_starts, engine1548_stops, engine1548_clears;
    uint32_t engine1548_fields[2][0x600 / 4];
    uint32_t engine1548_subunit_fields[2][6];
    uint32_t engine1548_pair_parameters[2][2][4];
    uint32_t engine1548_addresses[2][10][2];
    uint32_t engine1548_direct_fields[2][10];
    uint32_t engine1548_direct_ratio[2][4];
    uint32_t engine1548_direct_pair[2];
    uint32_t engine1548_direct_control[2];
    uint32_t engine1548_requested_bank[2];
    uint32_t engine1548_layer_fields[2][2][0x294 / 4];
    uint32_t engine1548_ratio_fields[2][2][6];
    uint32_t engine1548_small_triplets[2][18];
    uint32_t engine1548_points[2][64];
    uint32_t engine1548_geometry[2][6];
    uint32_t engine1548_layout[2][8];
    uint32_t engine1548_layer_request[2][2];
    uint64_t engine1548_layer_request_writes;
    uint32_t engine1548_coefficients[2][0x4000 / 4];
    uint32_t engine1548_pending[2][2], engine1548_output_fields[2][0x500 / 4];
    uint32_t engine1548_overlay_control[2];
    uint32_t engine1548_aux_parameters[2][6];
    bool engine1548_scanout_model;
    QEMUTimer *engine1548_scanout_timer;
    QemuConsole *engine1548_console;
    qemu_irq engine1548_irq;
    uint64_t engine1548_scanout_ticks, engine1548_scanout_frames, engine1548_scanout_acks;
    uint64_t engine1548_scanout_color, engine1548_scanout_alpha;
    uint64_t engine1548_video_frames, engine1548_video_y, engine1548_video_uv;
    bool engine1548_last_frame_has_video;
    uint32_t engine1548_scanout_width, engine1548_scanout_height;
    uint32_t engine152_config[0x200 / 4];
    uint32_t engine152_pending;
    bool engine152_reset;
    uint64_t engine152_reset_asserts, engine152_reset_releases;
    bool engine152_control_model, engine152_active;
    uint64_t engine152_starts, engine152_stops;
    uint32_t engine152_latched[0x200 / 4];
    bool primary19bc_zero_results_input;
    uint64_t primary19bc_result_reads[2];
    bool pipeline_aux_zero_input;
    uint64_t pipeline_aux_result_reads;
    uint32_t engine151_config[2][0x7000 / 4];
    bool engine151_average_result_model, engine151_average_valid;
    uint32_t engine151_green_means[2];
    uint64_t engine151_green_samples, engine151_capture_cancels;
    bool engine151_capture_pixels_model, engine151_capture_pending;
    bool engine151_capture_waiting, engine151_capture_wait_failed;
    unsigned engine151_capture_wait_bank;
    uint64_t engine151_capture_wait_after, engine151_capture_wait_requests;
    uint64_t engine151_capture_wait_completions, engine151_capture_wait_cancels;
    uint64_t engine151_capture_jobs, engine151_capture_bytes, engine151_capture_acks;
    uint64_t engine151_capture_consumed_frame, engine151_capture_source;
    uint64_t engine151_capture_y, engine151_capture_uv;
    unsigned engine151_capture_width, engine151_capture_height, engine151_capture_stride;
    bool engine151_control_model;
    bool engine151_raw_output_model;
    uint64_t engine151_raw_output_jobs, engine151_raw_output_bytes, engine151_raw_output_target, engine151_raw_output_source, engine151_raw_output_frame;
    Ex7OwnedRaw engine151_owned_raw[64];
    unsigned engine151_owned_raw_cursor;
    bool engine151_active[2];
    qemu_irq engine151_irq[2];
    uint64_t engine151_drains[2], engine151_drain_acks[2];
    uint32_t engine151_latched[2][0x7000 / 4];
    uint64_t engine151_starts[2], engine151_stops[2];
    uint64_t engine151_parameter_valid[2];
    uint32_t engine1542_config[40][0x1000 / 4];
    bool capture_frame_pool_model;
    Ex7CaptureSurface capture_surfaces[64];
    uint64_t capture_pool_productions;
    int capture_thumbnail_pool_source;
    bool capture_nv16_model, capture_nv16_requested, capture_nv16_failed;
    uint64_t capture_nv16_requests, capture_nv16_jobs, capture_nv16_bytes;
    uint64_t capture_nv16_input_bytes, capture_nv16_cancels, capture_nv16_consumed151;
    uint64_t capture_nv16_y[3], capture_nv16_uv[3], capture_nv16_jpeg_consumed[3];
    uint32_t capture_nv16_w[3], capture_nv16_h[3], capture_nv16_stride[3];
    uint32_t capture_nv16_source[0x220 / 4], capture_nv16_output[3][0x100 / 4];
    uint32_t capture_nv16_geometry[3][0x40 / 4];
    bool video_preview_model;
    uint64_t video_preview_y[3], video_preview_uv[3], video_preview_jpeg_consumed[3];
    uint32_t video_preview_w[3], video_preview_h[3], video_preview_pitch[3], video_preview_sub[3];
    uint64_t capture_thumbnail_consumed_video;
    unsigned capture_thumbnail_source_sub;
    uint32_t video_preview_written[7];
    uint64_t video_preview_jobs, video_preview_input_bytes, video_preview_output_bytes;
    bool capture_thumbnail_model, capture_thumbnail_failed;
    uint64_t capture_thumbnail_requests, capture_thumbnail_jobs, capture_thumbnail_bytes;
    uint64_t capture_thumbnail_input_bytes, capture_thumbnail_consumed_nv16;
    uint64_t capture_thumbnail_y, capture_thumbnail_uv;
    uint32_t capture_thumbnail_source_owner, capture_thumbnail_w, capture_thumbnail_h, capture_thumbnail_stride;
    uint32_t capture_thumbnail_output[0x100 / 4], capture_thumbnail_geometry[0x40 / 4];
    bool engine1542_ram_input_model, engine1542_ram_input_active;
    uint32_t engine1542_ram_input_valid, engine1542_ram_input_latched[0x100 / 4];
    uint64_t engine1542_ram_input_starts, engine1542_ram_input_stops;
    uint32_t engine1542_pending[40];
    uint64_t engine1542_acks[40];
    bool raw_pipeline_model;
    uint32_t raw_histogram[3][256];
    uint64_t raw_histogram_frames, raw_histogram_samples;
    unsigned raw_histogram_source;
    bool raw_histogram_luma;
    bool video_yuv_output_events_model;
    bool video_source_end_model;
    bool video_secondary_isp_model;
    uint64_t video_secondary_isp_frames;
    bool video_secondary_sensor_model, video_secondary_sensor_ready;
    bool video_secondary_parallel_model;
    bool video_source_ram_model;
    uint64_t video_source_ram_epoch, video_source_ram_jobs, video_source_ram_bytes;
    uint64_t video_source_ram_rejects, video_source_ram_y, video_source_ram_uv, video_source_ram_rgb;
    unsigned video_source_ram_row, video_source_ram_width, video_source_ram_height;
    unsigned video_source_ram_pitch, video_source_ram_rgb_pitch;
    uint64_t video_secondary_parallel_epoch;
    NikonRawPixels *video_secondary_sensor_pixels;
    char *video_secondary_sensor_sha256;
    uint64_t video_secondary_sensor_epoch, video_secondary_sensor_consumed;
    uint64_t video_secondary_sensor_bytes, video_secondary_sensor_cancels;
    bool video_secondary_source_end_model;
    bool video_receiver_before_supplier_model;
    bool video_primary_boundaries_model, video_primary_input_boundary_model;
    uint64_t video_primary_input_epoch, video_primary_input_frames;
    uint64_t video_primary_decoded_input_epoch, video_primary_sensor_input_epoch;
    bool engine151_active_program_model;
    uint64_t engine151_latched_parameter_valid[2];
    uint32_t video_primary_boundaries_pending;
    uint64_t video_primary_boundaries_frames, video_primary_input_acks;
    uint64_t video_primary_output_acks, video_primary_boundaries_cancels;
    unsigned video_secondary_source_group;
    uint64_t video_secondary_source_ends, video_secondary_source_acks, video_secondary_source_cancels;
    unsigned video_source_group_transfers;
    uint64_t video_source_group_ends, video_source_group_acks, video_source_group_cancels;
    uint64_t video_yuv_output_frames, video_yuv_output_refills, video_yuv_output_banks, video_yuv_output_waits;
    bool raw_pipeline_1514_completion_model;
    bool raw_pipeline_151c_completion_model;
    bool raw_pipeline_input_pair_model;
    uint64_t raw_pipeline_input_pair_completions, raw_pipeline_input_pair_acks;
    uint64_t raw_pipeline_input_pair_cancelled;
    uint64_t raw_pipeline_1514_completions, raw_pipeline_1514_acks;
    NikonRawPixels *raw_pixels;
    QEMUTimer *raw_pipeline_timer;
    qemu_irq engine1542_irq;
    uint64_t raw_pipeline_frames, raw_pipeline_bytes, raw_pipeline_rejects;
    uint64_t raw_admission_ticks, raw_admission_changes, raw_admission_counts[32];
    struct {
        uint64_t time_ns, frames, epoch;
        uint32_t blocked, route, row;
    } raw_admission_history[128];
    bool engine151_video_stream_model;
    bool video_peripheral_control_model, video_peripheral_pending;
    bool wave5_model, wave5_busy, wave5_lossless_requested, wave5_realized;
    bool wave5_host_codec_diagnostic;
    uint32_t wave5_irq_number;
    struct WlWave5State *wave5;
    bool video_raw_transport_model, video_raw_packet_owned, video_raw_frame_ready, video_raw_ring_latched;
    bool video_raw_packet_ring_model, video_raw_receiver_banks_model;
    bool video_raw_he_codec_model;
    bool video_raw_receiver_wait_bank;
    uint16_t video_raw_receiver_fresh;
    unsigned video_raw_receiver_bank;
    WlRawPacketRecord video_raw_packets[64];
    WlRawPacketRecord *video_raw_packet_extra;
    unsigned video_raw_packet_extra_count;
    uint64_t video_raw_ring_full_waits, video_raw_receiver_refills;
    uint64_t video_raw_receiver_latches, video_raw_reposted_packets;

    bool task1500_global_pulse_model;
    uint32_t task1500_global_pulse[3];
    uint64_t task1500_global_pulse_asserts[3], task1500_global_pulse_releases[3];
    uint64_t video_raw_epoch, video_raw_decoded_epoch, video_raw_consumed_epoch;
    uint64_t video_raw_ring_latches;
    bool video_forced_stop_model;
    bool video_processing_config_model;
    uint32_t video_processing_global[4], video_processing_ports[2][192];
    uint64_t video_processing_valid[2][3];
    uint64_t video_processing_writes, video_processing_reads, video_processing_status_acks;
    bool video_nr_reset_model;
    bool video_initial_reset_model;
    bool video_reset15_released;
    uint64_t video_reset15_asserts, video_reset15_releases;
    uint64_t video_nr_initial_releases[2];
    uint64_t video_nr_reset_asserts[2], video_nr_reset_releases[2];
    bool video_backend_drain_model;
    bool video_backend_drain_requested[2], video_backend_drain_done[2];
    bool video_backend_locally_disabled[2];
    uint64_t video_backend_drain_requests[2], video_backend_drain_events[2], video_backend_drain_acks[2];
    bool video_backend_reject_valid, video_backend_reject_descriptor, video_backend_reject_active;
    bool video_backend_reject_owned, video_backend_reject_requested, video_backend_reject_done;
    unsigned video_backend_reject_port, video_backend_reject_size;
    uint64_t video_backend_reject_value;
    uint32_t video_backend_reject_source_active, video_backend_reject_source_hold;
    uint32_t video_backend_reject_hold, video_backend_reject_pending;
    uint64_t video_forced_stop_requests, video_forced_stop_commands, video_forced_stop_cancelled_frames;
    bool video_stop_reject_valid, video_stop_reject_descriptor, video_stop_reject_route;
    uint32_t video_stop_reject_value, video_stop_reject_active, video_stop_reject_requested;
    uint32_t video_stop_reject_done, video_stop_reject_direct_done, video_stop_reject_allowed;
    unsigned video_stop_reject_size;
    uint64_t video_raw_encode_jobs, video_raw_decode_jobs, video_raw_encode_rejects, video_raw_decode_rejects;
    uint64_t video_raw_internal_bytes, video_raw_packet_bytes, video_raw_decoded_bytes, video_raw_packet_address;
    uint32_t video_raw_width, video_raw_height, video_raw_pitch, video_raw_crc, video_raw_packet_row;
    bool video_raw_queued_input_model;
    uint32_t video_raw_source_width, video_raw_source_height, video_raw_crop_x, video_raw_crop_y;
    uint32_t video_raw_receiver_left, video_raw_receiver_top, video_raw_receiver_mode;
    uint64_t video_raw_input_events;
    uint32_t video_raw_compressed_bytes, video_raw_pixels_crc;
    uint8_t *video_raw_compressed;
    uint8_t *video_raw_decoded_packet;
    uint32_t video_raw_decoded_packet_bytes;
    uint64_t video_raw_decode_cache_hits, video_raw_decompressions;
    bool video_main_model;
    struct WlMainOutputState *video_main;
    uint16_t video_main_valid[2], video_main_written[2];
    bool raw_pipeline_cache_internal[3];
    NikonRawPixels *video_raw_pixels;
    QEMUTimer *video_raw_timer;
    qemu_irq video_raw_decoder_irq;
    uint32_t video_peripheral_selection, video_peripheral_latched;
    uint64_t video_peripheral_commands, video_peripheral_polls;
    bool engine1530_active;
    uint64_t engine1530_starts, engine1530_stops;
    uint64_t raw_pipeline_video_frames, raw_pipeline_video_acks;
    uint64_t raw_pipeline_y[3], raw_pipeline_uv[3];
    unsigned raw_pipeline_row;
    unsigned raw_pipeline_bank;
    uint64_t raw_pipeline_bank_written[2], raw_pipeline_batches, raw_pipeline_repeated_batches;
    bool raw_pipeline_wait_bank;
    bool raw_pipeline_refill_notified;
    bool raw_pipeline_output_done;     /* z63-lv-frame-done */
    bool z63_e_armed;                  /* the RSZ E unit was enabled */
    unsigned z63_raw_owed;             /* capture ticks without their frame */
    bool z63_path2_end;                /* z63-150c-path2-end: +0x210 bit 31 */
    bool z63_sensor_vd;                /* z63-sensor-vd */
    bool z63_still;                    /* z63-still-capture */
    uint64_t z63_still_ends;           /* still frames ended with their data */
    bool z63_still_source200_seen;
    bool z63_still_window_consumed;
    bool z63_sensor_started;           /* capture timing has run */
    uint64_t z63_sensor_frames;
    uint8_t *raw_pipeline_cache[3];
    unsigned raw_pipeline_width[3], raw_pipeline_height[3], raw_pipeline_stride[3];
    bool raw_pipeline_uv_half[3];
    bool engine1543_capture_control_model;
    bool engine1543_video_control_model, engine1543_retained_start_model, engine1543_video_program_known;
    uint64_t engine1543_retained_starts;
    bool capture_stream_rearm_model;
    uint64_t capture_stream_rearms;
    bool engine1543_control_model;
    uint32_t engine1543_valid[3];
    uint64_t engine1543_buffer_valid[3];
    uint32_t engine1543_latched[3][0x1000 / 4];
    bool engine1543_active[3], engine1543_held[3];
    uint64_t engine1543_starts[3], engine1543_stops[3], engine1543_holds[3];
    uint32_t engine151_hold[2], engine151_reset_flags[2], engine151_pending[2];
    uint64_t engine151_empty_stops[2], engine151_initializations[2];
    uint32_t engine_pair_init[2][3];
    bool engine1540_waiting[2], engine1540_wait_failed[2];
    uint64_t engine1540_wait_after[2], engine1540_wait_requests[2];
    uint64_t engine1540_wait_completions[2], engine1540_wait_cancels[2];
    uint32_t engine_1504_init[0x804 / 4];
    uint32_t task_1500_desc[32][0x50 / 4];
    uint32_t task_1500_selector[56];
    uint32_t engine_1500_init;
    bool task1500_control_model;
    uint32_t task1500_valid[32];
    bool task1500_route_valid[56];
    uint32_t task1500_arm_seen, task1500_status_clear_seen, task1500_active;
    uint32_t task1500_latched[32][0x50 / 4];
    uint64_t task1500_ack_writes, task1500_status_clears, task1500_starts, task1500_stops;
    uint32_t engine_150c_init[0x324 / 4];
    uint32_t engine_150c_upper_fields[9], engine_150c_upper_addresses[6][4];
    uint32_t engine_150c_upper_table[60], engine_150c_upper_lut[4][17];
    uint32_t engine_150c_primary[0x1d40 / 4];
    uint32_t engine_150c_upper_bank[6];
    uint32_t engine_150c_upper_control;
    /* Second object instance of the same native configuration setters.
     * Independent storage; opt-in functional latching below. */
    uint32_t engine_150c_second_fields[9], engine_150c_second_addresses[6][4];
    uint32_t engine_150c_second_table[60], engine_150c_second_lut[4][17];
    uint32_t engine_150c_second_primary[0x1d40 / 4];
    uint32_t engine_150c_second_bank[6], engine_150c_second_control;
    uint32_t engine_150ce_config[0x58 / 4];
    uint32_t engine_150ce_second_config[0x58 / 4];
    uint32_t engine150ce_parameters[2][0x110 / 4];
    uint32_t engine150ce_parameters_latched[2][0x110 / 4];
    uint32_t engine_150cea_flags[2], engine150cea_latched[2];
    uint32_t engine150cea_config[0x200 / 4], engine150cea_config_latched[0x200 / 4];
    uint32_t engine150d5_config[0xa0 / 4], engine150d5_config_latched[0xa0 / 4];
    uint32_t engine150d51_config[0xc4 / 4], engine150d51_config_latched[0xc4 / 4];
    uint32_t engine150d52_config[0xa4 / 4], engine150d52_config_latched[0xa4 / 4];
    uint32_t engine150d6_config[0x1604 / 4], engine150d6_config_latched[0x1604 / 4];
    uint32_t engine150d8_config[0x1504 / 4], engine150d8_config_latched[0x1504 / 4];
    uint32_t engine150d9a_config[0x160 / 4], engine150d9a_latched[0x160 / 4];
    bool engine150c_control_model;
    uint32_t engine150c_configured, engine150c_latched, engine150c_active;
    uint32_t engine150c_upper_latched[9], engine150c_e_latched[0x58 / 4];
    uint32_t engine150c_table_latched[60], engine150c_lut_latched[4][17];
    uint32_t engine150c_primary_latched[0x1d40 / 4];
    uint64_t engine150c_upper_targets[6], engine150c_e_targets[4];
    uint32_t engine150c_second_latched[9], engine150c_second_e_latched[0x58 / 4];
    uint32_t engine150c_second_table_latched[60], engine150c_second_lut_latched[4][17];
    uint32_t engine150c_second_primary_latched[0x1d40 / 4];
    uint64_t engine150c_second_targets[6], engine150c_second_e_targets[4];
    uint64_t engine150c_commits, engine150c_starts;
    bool primary_metadata14c_input_valid;
    uint32_t primary_metadata14c_input;
    uint64_t primary_metadata14c_reads;
    bool primary_d980_single_model, primary_d980_single_armed, primary_d980_live_single_model;
    QEMUTimer *primary_d980_single_timer;
    uint64_t primary_d980_input_epoch, primary_d980_single_epoch, primary_d980_single_frames;
    uint64_t primary_d980_single_cancelled, primary_d980_single_requests;
    unsigned primary_d980_single_attempts;
    bool primary_d980_source_notify_model;
    uint64_t primary_d980_source_notifications;
    bool primary_d980_prepared_start_model, primary_d980_prepared;
    bool primary_d980_single_source200_latched;
    uint64_t primary_d980_prepare_requests, primary_d980_prepared_starts, primary_d980_prepare_cancelled;
    bool engine15e2_preflight_model, engine15e2_last_count_only;
    uint64_t engine15e2_count_consumed[7], engine15e2_count_jobs, engine15e2_thumbnail_consumed;
    bool engine15e2_limit_disabled_model, engine15e2_result474_model;
    uint64_t engine15e2_limit_disabled_jobs;
    uint32_t engine15e2_encoded_width, engine15e2_encoded_height, engine15e2_encoded_scale;
    bool engine15e2_jpeg_model, engine15e2_jpeg_requested, engine15e2_jpeg_result_valid;
    bool engine15e2_deferred_input_model, engine15e2_deferred_failed;
    uint64_t engine15e2_deferred_waits, engine15e2_deferred_notifications;
    Ex7JPEGPort jpeg_ports[2];
    bool z63_jdec_on;                       /* z63-jpeg-decode */
    bool z63_jdec_active[2], z63_jdec_start[2], z63_jdec_go[2];
    unsigned z63_jdec_phase[2];             /* 0 idle, 1 at the header, 2 done */
    uint32_t z63_jdec_pending[2], z63_jdec_core[2], z63_jdec_hold[2];
    uint64_t z63_jdec_jobs, z63_jdec_errors;
    bool z63_jdec_frame;
    uint64_t z63_jdec_y, z63_jdec_uv;
    unsigned z63_jdec_w, z63_jdec_h, z63_jdec_yp, z63_jdec_cp;
    unsigned z63_jdec_format;
    bool z63_playback_resize_model, z63_playback_resize_active;
    uint32_t z63_playback_resize_valid, z63_playback_resize_latched[0x100 / 4];
    uint64_t z63_playback_resize_jobs, z63_playback_resize_bytes;
    bool z63_playback_resize_skipped;
    bool engine15e2_alternate_bank_model;
    unsigned engine15e2_active_bank;
    uint32_t engine15e2_jpeg_pending, engine15e2_jpeg_core;
    uint64_t engine15e2_jpeg_requests, engine15e2_jpeg_jobs, engine15e2_jpeg_bytes;
    unsigned engine15e2_jpeg_chroma_divisor;
    uint64_t engine15e2_jpeg_input_bytes, engine15e2_jpeg_acks, engine15e2_jpeg_core_acks;
    uint64_t engine15e2_jpeg_consumed_job, engine15e2_jpeg_output, engine15e2_jpeg_last_bytes;
    uint64_t engine15e2_jpeg_y, engine15e2_jpeg_uv, engine15e2_jpeg_capacity;
    unsigned engine15e2_jpeg_width, engine15e2_jpeg_height, engine15e2_jpeg_stride;
    bool engine15e2_config_model;
    uint32_t engine15e2_config[2][0x500 / 4];
    uint64_t engine15e2_config_writes[2], engine15e2_idle_resets[2];
    bool engine153_inplace_identity_model;
    bool engine153_alternate_bank_model;
    uint64_t engine153_identity_hash;
    bool engine153_deferred_input_model, engine153_waiting[2], engine153_wait_failed[2];
    unsigned engine153_cancel_reset_stage[2];
    uint64_t engine153_wait_after[2], engine153_wait_requests[2], engine153_wait_completions[2], engine153_wait_cancels[2];
    uint8_t engine153_wait_descriptor[2][0x7c0];
    bool engine153_frame_pass_model;
    qemu_irq engine153_irq[2];
    uint32_t engine153_pending[2];
    uint64_t engine153_jobs[2], engine153_bytes[2], engine153_acks[2];
    uint64_t engine153_consumed_dma_frame[2], engine153_last_source[2], engine153_last_target[2];
    bool engine152c_config_model;
    bool engine1544_config_model;
    bool engine1544_neutral_copy_model;
    qemu_irq engine1544_copy_irq;
    uint32_t engine1544_copy_pending;
    uint64_t engine1544_copy_jobs, engine1544_copy_bytes, engine1544_copy_acks;
    uint64_t engine1544_copy_source, engine1544_copy_target;
    uint64_t engine1544_copy_hash, engine1544_copy_readback, engine1544_copy_nonzero;
    bool engine1540_descriptors_model;
    bool engine1540_parameters_model;
    bool engine1540_control_model;
    bool engine1540_frame_pass_model, engine1540_lossless14_model;
    Ex7RawTransport raw_transport[2];
    bool engine1540_alternate_bank_model;
    uint32_t engine1544_config[0x400 / 4];
    uint64_t engine1544_writes, engine1544_empty_resets, engine1544_empty_w1cs;
    bool engine152c_request_model, engine152c_request_pending;
    bool engine152c_stream_model, engine152c_stream_copy_model, engine152c_stream_requested;
    uint16_t engine152c_stream_outputs_valid, engine152c_stream_inputs_valid;
    uint32_t engine152c_stream_pending, engine152c_stream_capacity, engine152c_stream_row;
    uint32_t engine152c_stream_width, engine152c_stream_height, engine152c_stream_last_bank;
    uint64_t engine152c_stream_outputs[4], engine152c_stream_last_input;
    uint64_t engine152c_stream_requests, engine152c_stream_cancels, engine152c_stream_jobs;
    uint64_t engine152c_stream_bytes, engine152c_stream_acks, engine152c_stream_rejects;
    qemu_irq engine152c_stream_irq;
    QEMUTimer *engine152c_stream_timer;
    uint64_t engine152c_requests, engine152c_request_cancellations;
    uint64_t engine152c_request_in, engine152c_request_out;
    unsigned engine152c_request_capacity, engine152c_request_width, engine152c_request_height;
    unsigned engine152c_request_pitch, engine152c_request_codec;
    uint32_t engine152c_config[2][0x600 / 4], engine152c_fifo[64];
    unsigned engine152c_fifo_words;
    bool backend_program_epoch_model, backend_program_fresh, backend_program_dirty;
    unsigned backend_program_cursor;
    uint64_t backend_program_reset_epochs, backend_program_uploads, backend_program_words, backend_program_latches;
    uint64_t engine152c_writes[2], engine152c_empty_resets;
    uint32_t engine1530_config[0x55c / 4], engine15b0_config[0xb0 / 4];
    uint64_t engine1530_writes, engine1530_empty_resets;
    bool engine153_config_model;
    uint32_t engine153_config[2][0x150 / 4];
    uint64_t engine153_config_writes[2], engine153_reset_pulses[2];
    bool primary_capture_direct_stop_model, primary_capture_deferred;
    uint64_t primary_capture_deferred_epoch, primary_capture_deferred_requests;
    uint64_t primary_capture_direct_stops;
    uint32_t primary_capture_direct_coalesced_units;
    uint32_t primary_capture_command_pending;
    uint64_t primary_capture_command_events, primary_capture_command_acks;
    bool primary_d980_channel_boundary_model;
    uint64_t primary_d980_channel_boundaries, primary_d980_channel_coalesced;
    bool primary_d980_stream_model;
    uint32_t primary_d980_latched[28], primary_d980_pending;
    unsigned primary_d980_slot;
    uint64_t primary_d980_frames, primary_d980_bytes, primary_d980_last_encoded;
    uint64_t primary_d980_last_physical, primary_d980_rejects, primary_d980_acks, primary_d980_cancelled;
    uint8_t *primary_d980_cache;
    unsigned primary_d980_cache_width, primary_d980_cache_height, primary_d980_cache_stride;
    unsigned primary_d980_cache_format;
    bool primary_d980_packed14_model;
    bool primary20_empty_reset_model, primary20_reset_asserted;
    bool primary21_reset_asserted;
    uint64_t primary21_reset_asserts, primary21_reset_releases;
    uint64_t primary20_reset_asserts, primary20_reset_releases;
    bool primary_d980_model;
    uint32_t primary_d980_words[28], primary_d980_submitted[28], primary_d980_valid;
    uint64_t primary_d980_writes, primary_d980_submits;
    bool primary19d_config_model;
    uint32_t primary19d_config_words[61];
    uint64_t primary19d_config_valid, primary19d_config_writes;
    uint64_t primary19d_config_reads;
    bool primary19d_submit_model;
    uint32_t primary19d_submitted_words[61];
    uint64_t primary19d_submits;
    bool primary19bc_config_model, primary19bc_submit_model;
    uint32_t primary19bc_words[2][13], primary19bc_valid[2];
    uint32_t primary19bc_submitted_words[2][13];
    uint64_t primary19bc_writes[2], primary19bc_submits[2];
    bool primary194_config_model;
    uint32_t primary194_words[0x600 / 4];
    bool primary194_valid[0x600 / 4];
    uint64_t primary194_writes;
    bool primary194_submit_model;
    uint32_t primary194_submitted_words[0x600 / 4];
    uint64_t primary194_submits;
    bool primary_parameter_control_model;
    uint32_t primary_parameter19d_latched[61];
    uint32_t primary_parameter19bc_latched[2][13];
    uint32_t primary_parameter194_latched[0x600 / 4];
    uint32_t primary_parameter150d_latched[0x1504 / 4];
    uint64_t primary_parameter_commits, primary_parameter_starts;
    bool engine150c_stop_model;
    qemu_irq engine150c_irq;
    uint32_t engine150c_stop_requested, engine150c_stop_done;
    uint32_t engine150c_stop_reset_asserted, engine150c_stop_reset_released;
    uint32_t engine150c_stop_pending;
    uint64_t engine150c_stop_requests, engine150c_stop_events, engine150c_stop_acks;
    uint32_t engine150c_direct_stop_done, engine150c_direct_stop_pending;
    uint32_t engine150c_direct_stop_pending1;
    uint64_t engine150c_direct_stop_requests, engine150c_direct_stop_events;
    uint64_t engine150c_direct_stop_acks;
    bool zr_primary_bank1_model;
    uint32_t zr_primary_bank1_pending;
    uint64_t zr_primary_bank1_inputs, zr_primary_bank1_acks;
    qemu_irq zr_primary_bank1_irq;
    bool engine150c_bit2_model;
    uint32_t engine150c_bit2_pending;
    uint64_t engine150c_bit2_inputs, engine150c_bit2_acks;
    bool engine150c_bit6_model;
    uint32_t engine150c_bit6_pending;
    uint64_t engine150c_bit6_inputs, engine150c_bit6_acks;
    bool primary_empty_end_model;
    QEMUTimer *primary_empty_end_timer;
    uint32_t primary_empty_end_pending;
    uint64_t primary_empty_end_events, primary_empty_end_acks;
    bool primary_reset_idle_stop_model;
    uint32_t primary_reset_previous_units, engine150c_idle_stop_requested, primary_idle_direct_done;
    uint64_t primary_reset_idle_stop_requests;
    bool primary_stopped_source_reset_model, primary_preview_reset_model;
    uint64_t primary_preview_resets;
    bool primary_reset_parameter_retention_model;
    uint32_t primary_reset_parameter_retained;
    uint64_t primary_reset_parameter_retention_events;
    unsigned primary_reset_stage;
    uint64_t primary_reset_count, primary_idle_pulse_resets;
    bool primary_reset_queued_start_model;
    uint32_t primary_reset_queued_units, primary_reset_queued_d980[28];
    uint64_t primary_reset_queued_starts, primary_reset_resumed_starts, primary_masked_end_restarts;
    uint64_t primary_empty_capture_stops, primary_empty_capture_epoch;
    /* Optional software-view statistics fed by a real Bayer fixture. No
     * physical sensor geometry or complete ISP semantics are inferred. */
    bool statistics_model;
    bool z63_vd_statistics;     /* z63-vd-statistics */
    bool statistics_owed;       /* a frame boundary came while pending */
    char *statistics_raw_path, *statistics_raw_sha256;
    QEMUTimer *statistics_timer;
    uint16_t statistics_means[12][30];
    uint32_t statistics_pending;
    uint32_t raw_primary_pending;
    bool raw_source_boundary_model;
    uint32_t raw_source_pending;
    uint64_t raw_source_boundaries, raw_source_notifications, raw_source_acks;
    uint64_t raw_source_cancelled;
    uint64_t raw_primary_events, raw_primary_acks;
    uint64_t statistics_source_samples, statistics_frames, statistics_bytes;
    uint64_t statistics_events, statistics_acks, statistics_rejects;
    uint64_t statistics_target;
    uint64_t statistics_records, statistics_cancelled;
    unsigned statistics_last_records;
    uint32_t stream154c_config[3][0x400 / 4];
    bool stream154c_stop_model;
    uint64_t stream154c_stop_requests[3], stream154c_reset_commands[3];
    bool event_programmed_clock_model;
    uint64_t event_programmed_clock_ticks[15], event_programmed_clock_events[15];
    uint64_t event_programmed_clock_coalesced[15];
    uint32_t event_mask_1508;
    uint32_t event_pending_1508;
    uint32_t event_config_1508[15][13];
    uint32_t event_active_1508[15][13];
    uint32_t event_mode_1508[17];
    uint32_t event_control_1508[4];
    uint32_t event_group_1508[2];
    uint32_t event_global_1508[4];
    uint32_t event_aux_1508[4][9];
    uint32_t event_extended_1508[0x314 / 4];
    uint32_t event_front_1508[0x344 / 4];
    uint32_t event_secondary_front_1508[0x124 / 4];
    bool event1508_front_model;
    bool event1508_front_address_model;
    uint32_t event_front_latched_1508[0x344 / 4];
    uint64_t event_front_requests_1508;
    uint32_t event_secondary_front_latched_1508[0x124 / 4];
    uint64_t event_secondary_front_requests_1508;
    uint64_t event_mode3_writes_1508[17];
    uint32_t event_capture_config_1508[2][0x154 / 4];
    bool event1508_aux_config_model;
    bool event1508_aux_status_valid;
    uint32_t event_aux_status[2][4];
    uint64_t event_aux_status_reads[2][4], event_aux_status_acks[2][4];
    uint64_t event_aux_status_inputs;
    bool event1508_aux_model;
    bool event1508_aux_paired_boundary;
    uint32_t event_aux0_pending;
    uint64_t event_aux0_inputs, event_aux0_acks;
    qemu_irq event_aux0_irq;
    bool event1508_aux1_model;
    uint32_t event_aux1_pending;
    uint64_t event_aux1_inputs, event_aux1_acks;
    qemu_irq event_aux1_irq;
    bool event1508_channel_model, event1508_timing_model, event1508_global1_model;
    bool event1508_global0_model;
    bool event1508_global0_paired_boundary;
    bool event1508_global0_bit26_model;
    bool event1508_global0_bit10_model;
    qemu_irq event_global0_irq;
    uint32_t event_global0_pending;
    uint64_t event_global0_inputs, event_global0_acks;
    bool event1508_group_model;
    uint32_t event_group_latched[2];
    uint64_t event_group_requests[2];
    bool event1508_command_model;
    uint64_t event_command_requests[3];
    qemu_irq event_channel_irq;
    qemu_irq event_global1_irq;
    uint32_t event_global1_pending;
    uint64_t event_global1_inputs, event_global1_acks;
    QEMUTimer *event_timing_timer;
    QEMUTimer *event_front_boundary_timer;
    bool event_front_boundary_model, event_front_boundary_active;
    bool event_front_global_end_model, event_output0_boundary_model;
    bool event_front_boundary_pending;
    uint64_t event_front_boundary_requests, event_front_boundary_ticks;
    uint64_t event_front_boundary_coalesced, event_front_boundary_cancelled;
    QEMUTimer *event_secondary_timing_timer;
    bool event_secondary_timing_model;
    bool event_secondary_timing_active;
    uint64_t event_secondary_timing_ticks;
    uint64_t event_secondary_commit_requests;
    uint32_t event_output_group_running;
    uint64_t event_timing_period_ns, event_timing_ticks;
    uint64_t event_channel_inputs, event_channel_acks;
    bool event_timing_active;
    bool event1508_stop_model;
    uint64_t event_stop_notifications;
    uint32_t event_direct_1508[15];
    uint32_t event_pair_1508[15][2];
    uint32_t event_output_config_1508[0x154 / 4];
    uint32_t setup1524_control44, setup1524_control48;
    bool setup1524_pulse_asserted;
    uint64_t setup1524_control_pulses;
    bool config1524_model;
    uint32_t config1524_words[65], config1524_valid;
    uint64_t config1524_extended_valid;
    bool config1524_control100_input_valid;
    uint32_t config1524_control100_initial;
    uint64_t config1524_control100_reads;
    bool engine1524_control_model, engine1524_armed;
    uint64_t engine1524_starts, engine1524_disables;
    uint32_t engine1524_enable_fields[65];
    uint64_t config1524_writes;
    bool engine1524_mvd_model;
    qemu_irq engine1524_irq;
    uint32_t engine1524_status;
    uint64_t engine1524_result_pointer;
    unsigned engine1524_input_width, engine1524_input_height, engine1524_input_stride;
    uint64_t engine1524_input_jobs, engine1524_processed_jobs;
    uint64_t engine1524_input_bytes, engine1524_result_bytes;
    uint64_t engine1524_completion_events, engine1524_acks, engine1524_rejects;
    uint64_t engine1524_source_address, engine1524_destination_address;
    char *engine1524_input_sha256;
    uint8_t *engine1524_previous_luma;
    size_t engine1524_previous_luma_size;
    bool bootstrap_fixtures;
    bool bus_window_fixture;
    bool nand_fixture;
    bool serial_fixture;
    bool i2c_fixture;
    bool orientation_fixture;
    bool zr_orientation_fixture;
    bool zr_orientation_input_set;
    uint8_t zr_orientation_input[6];
    bool zr_secondary_resample_model;
    uint8_t zr_orientation_regs[3][0x80];
    uint64_t zr_orientation_written[3][2];
    unsigned zr_orientation_bank, zr_orientation_pointer;
    uint64_t zr_orientation_monitors, zr_orientation_writes, zr_orientation_reads;
    uint64_t zr_orientation_samples;
    bool pcie_empty_fixture;
    uint8_t pcie_link_diagnostic_mask;
    bool pcie_dbi_model;
    bool pcie_ram_dma_input, pcie_image_ram_dma_input;
    MemoryRegion pcie_image_ram_dma[ARRAY_SIZE(image_bank_ranges)];
    bool pcie_intx_model;
    qemu_irq pcie_legacy_irq;
    uint32_t pcie_intx_levels, pcie_intx_pending;
    uint64_t pcie_intx_assertions, pcie_intx_acks;
    MemoryRegion pcie_ram_dma;
    DeviceState *pcie_dbi_host;
    MemoryRegion pcie_dbi, pcie_atu, pcie_cpu_window;
    uint32_t pcie_dbi_ro_enable;
    uint64_t pcie_dbi_reads, pcie_dbi_writes, pcie_atu_writes, pcie_cpu_reads, pcie_cpu_writes, pcie_link_status_reads;
    uint32_t pcie_qos_config[4];
    uint32_t pcie_port_selection;
    uint32_t pcie_syscon[2][3];
    uint32_t pcie_wrapper[2][5];
    uint32_t ipu_config[0xa0 / 4];
    uint32_t dsp_init[3][0x44 / 4];
    bool dsp_boot_mailbox_model;
    bool dsp_ram_aperture_fixture;
    bool dsp_session_init_model;
    bool dsp_motion_functional_model;
    bool dsp_correction_init_model;
    struct WlDspBootState *dsp_boot;
    uint32_t core1b_config[0x44 / 4];
    uint64_t general_dma_fill[8];
    uint32_t i2c[4][11];
    uint8_t i2c_tx[4][16];
    unsigned i2c_tx_count[4];
    uint8_t i2c_rx[4][16];
    unsigned i2c_rx_count[4], i2c_rx_head[4];
    uint8_t orientation_regs[0x32], orientation_pointer;
    uint64_t orientation_written;
    unsigned orientation_reads, orientation_writes, orientation_monitors;
    bool i2c_monitor[4];
    qemu_irq i2c_irq[4];
    uint32_t syscon[0x8100 / 4];
    uint64_t bus_config[256];
    uint64_t bus_windows[17][2][32][3];
    uint64_t bus_controls[17][2][2];
    bool control1380_model, control1380_input_valid;
    uint32_t control1380_busy, control1380_phase;
    uint32_t control1380_parameter, control1380_latched;
    uint64_t control1380_requests, control1380_applies, control1380_releases;
    uint64_t control1380_reads[4];
    bool config150d_model;
    bool engine150d_control_model;
    uint32_t config150d_words[2][0x1504 / 4];
    uint32_t config150d_latched[0x1504 / 4];
    uint64_t config150d_writes[2];
    uint64_t config150d_commits;
    bool secondary150d_submit_model;
    bool secondary150d_valid[0x1504 / 4];
    uint32_t secondary150d_submitted[0x1504 / 4];
    uint64_t secondary150d_submits;
    bool engine150d_readback_valid;
    uint32_t engine150d_readback[5];
    uint64_t engine150d_readback_reads[5];
    bool stopped_unknown;
};
uint32_t *config150d_word(NikonZ9State *s, hwaddr addr, unsigned size,
                                 uint32_t *mask, unsigned *bank);
bool get_config150d_model(Object *obj, Error **errp);
void set_config150d_model(Object *obj, bool value, Error **errp);
char *get_config150d_state(Object *obj, Error **errp);
bool secondary150d_ready(NikonZ9State *s);
bool get_secondary150d_submit_model(Object *obj, Error **errp);
void set_secondary150d_submit_model(Object *obj, bool value, Error **errp);
char *get_secondary150d_submit_state(Object *obj, Error **errp);
bool get_engine150d_control_model(Object *obj, Error **errp);
void set_engine150d_control_model(Object *obj, bool value, Error **errp);
char *get_config150d_latched(Object *obj, Error **errp);
void set_engine150d_readback_input(Object *obj, const char *value, Error **errp);
char *get_engine150d_readback_state(Object *obj, Error **errp);
extern const hwaddr control1380_status[4];
bool control1380_read(NikonZ9State *s, hwaddr addr, unsigned size,
                             uint64_t *value);
bool control1380_write(NikonZ9State *s, hwaddr addr,
                              uint64_t value, unsigned size);
bool get_control1380_model(Object *obj, Error **errp);
void set_control1380_model(Object *obj, bool value, Error **errp);
void set_control1380_busy_input(Object *obj, const char *value, Error **errp);
char *get_control1380_state(Object *obj, Error **errp);
bool syscon_retention(NikonZ9State *s, hwaddr addr);
uint32_t *pcie_qos_word(NikonZ9State *s, hwaddr addr, unsigned size);
uint32_t *pcie_syscon_word(NikonZ9State *s, hwaddr addr, unsigned size,
                                 uint32_t *mask);

/* Native Z9 4028bab4..be58 configures two wrapper apertures before
 * entering DBI. Only observed fields are retained. Initial zero is an
 * explicit diagnostic assumption, not a measured power-on value. */
uint32_t z9_pcie_wrapper_link_input(NikonZ9State *s);
void z9_pcie_intx_update(NikonZ9State *s);
uint32_t *pcie_wrapper_word(NikonZ9State *s, hwaddr addr, unsigned size,
                                  uint32_t *mask);
bool pcie_wrapper_init_write(NikonZ9State *s, hwaddr addr,
                                    uint64_t value, unsigned size);
bool bus_retention(hwaddr addr, unsigned size);
extern const uint32_t window_bases[17][3];
void provision_bus_windows(NikonZ9State *s);
uint64_t *bus_window(NikonZ9State *s, hwaddr addr, unsigned size);
uint64_t *bus_control(NikonZ9State *s, hwaddr addr, unsigned size);
void unknown_access(NikonZ9State *s, hwaddr addr, uint64_t value,
                           unsigned size, bool write);
void nor_media_complete(void *opaque);
void nor_command_complete(void *opaque);
bool nor_known_command(uint32_t command);
bool nor_config_offset(unsigned off);
bool nor_register_read(NikonZ9State *s, hwaddr addr, unsigned size,
                              uint64_t *value);
bool nor_register_write(NikonZ9State *s, hwaddr addr, unsigned size,
                               uint64_t value);
void nor_window_write(void *opaque, hwaddr addr, uint64_t value, unsigned size);
extern const MemoryRegionOps nor_window_ops;
char *get_nor_state(Object *obj, Error **errp);
void clock_update_irq(NikonZ9State *s);
bool graphics_table_range(uint32_t address, unsigned count,
                                 unsigned *bank, unsigned *index);

bool dma_ram_range(NikonZ9State *s, uint64_t addr, uint64_t bytes);
bool graphics_dma_address(NikonZ9State *s, uint32_t local,
                                 uint64_t bytes, uint64_t *physical);
float graphics_float(uint32_t word);
bool graphics_color_range(uint32_t address, unsigned count,
                                 unsigned *bank, unsigned *index);
bool graphics_color_ready(Z9Graphics *g);
void graphics_color_pixel(Z9Graphics *g, const uint8_t *in, uint8_t *out);
bool graphics_image48(unsigned reg, uint32_t value);
bool graphics_surface_height(Z9Graphics *g, uint32_t direction,
                                    unsigned y0, unsigned y1, unsigned *height);
unsigned graphics_surface_row(uint32_t direction, unsigned height, unsigned y);

typedef struct Z9ImageInput {
    const uint8_t *bytes;
    unsigned width, height, stride;
    bool a8, stencil, filter;
    uint8_t paint[4];
    double matrix[9], determinant;
} Z9ImageInput;
bool graphics_image_position(const Z9ImageInput *in, unsigned x, unsigned y,
                                    double *sx, double *sy);
void graphics_image_sample(Z9Graphics *g, const Z9ImageInput *in,
                                  double sx, double sy, uint8_t *out);
void graphics_image_blend(const uint8_t *a, uint8_t *b, bool over);
int graphics_yuv_round(int value, unsigned shift);
void graphics_yuv_encode(Z9Graphics *g, const uint8_t rgba[2][4], uint8_t *out);
void graphics_yuv_decode(Z9Graphics *g, const uint8_t *packed,
                                const uint8_t *alpha, uint8_t rgba[2][4]);
bool graphics_spans_overlap(uint64_t a, uint64_t n, uint64_t b, uint64_t m);

typedef struct Z9ImageSpan {
    unsigned row, begin, end;
} Z9ImageSpan;
bool graphics_render_yuva(NikonZ9State *s, const Z9ImageInput *in, bool over,
                                 uint64_t src, uint64_t src_bytes, unsigned surface_height,
                                 uint64_t *destination, uint64_t *pixels);
bool graphics_render_image(NikonZ9State *s);
bool graphics_path_edge(Z9PathEdge *edges, unsigned *count,
                               const double *m, double x0, double y0,
                               double x1, double y1);
extern const double graphics_identity[9];

typedef struct Z9PathContour {
    unsigned first, end;
    bool closed;
} Z9PathContour;
bool graphics_path_line(Z9PathEdge *edges, unsigned *count,
                               double x0, double y0, double x1, double y1);
bool graphics_path_polygon(Z9PathEdge *edges, unsigned *count,
                                  const double *m, const double v[][2], unsigned n);
unsigned graphics_arc_steps(double radius, double angle, double tolerance);
bool graphics_path_disc(Z9PathEdge *edges, unsigned *count,
                               const double *m, double x, double y, double r, double tol);
bool graphics_path_arc(Z9PathEdge *edges, unsigned *count, double tol,
                              unsigned op, double x, double y, const double *v);
double graphics_point_distance(double x, double y, const double a[2], const double b[2]);
bool graphics_path_bezier(Z9PathEdge *edges, unsigned *count, double tol,
                                 const double p[4][2], unsigned depth);
bool graphics_path_stroke(Z9Graphics *g, Z9PathEdge *edges, unsigned *count,
                                 const double *m, double tol, const Z9PathEdge *center,
                                 const Z9PathContour *contours, unsigned ncontours);
bool graphics_path_queue(NikonZ9State *s, uint64_t command);

typedef struct Z9PathCrossing {
    double x;
    int winding;
} Z9PathCrossing;

typedef struct Z9PathActiveEdge {
    double min_y, max_y;
    unsigned index;
} Z9PathActiveEdge;
int graphics_edge_start_compare(const void *a, const void *b);
int graphics_crossing_compare(const void *a, const void *b);
bool graphics_zero_path_yuva(NikonZ9State *s, const uint8_t *mask,
                                    unsigned pitch, unsigned height,
                                    unsigned samples, bool over,
                                    uint64_t *target);
bool graphics_black_path_yuva(NikonZ9State *s, const uint8_t *mask,
                                    unsigned pitch, unsigned height,
                                    unsigned samples, bool over, unsigned source_alpha,
                                    uint64_t *target);
bool graphics_render_path(NikonZ9State *s);
bool graphics_clear_packet(NikonZ9State *s, unsigned reg);
bool graphics_init48(unsigned reg, uint32_t value);
bool graphics_init46(unsigned reg, uint32_t value);
bool graphics_commit(NikonZ9State *s);
bool graphics_consume(NikonZ9State *s, uint32_t word);
bool graphics_fifo_write(NikonZ9State *s, uint32_t value);
bool zr_secondary_resample(NikonZ9State *s);
char *get_zr_secondary_state(Object *obj, Error **errp);
bool graphics_secondary_commit(NikonZ9State *s);
bool graphics_secondary_consume(NikonZ9State *s, uint32_t word);
bool graphics_secondary_write(NikonZ9State *s, uint32_t word);
bool graphics_submit(NikonZ9State *s, uint32_t count);
char *get_graphics_state(Object *obj, Error **errp);
uint32_t *zr_control1782_word(NikonZ9State *s, hwaddr addr,
                                    unsigned size, uint32_t *mask);
uint32_t *usb_soc_word(NikonZ9State *s, hwaddr addr, unsigned size,
                              uint32_t *mask);
uint32_t *engine_setup_word(NikonZ9State *s, hwaddr addr, unsigned size);
uint32_t *engine_output_select_word(NikonZ9State *s, hwaddr addr,
                                          unsigned size);
bool zr_dsi_enabled(NikonZ9State *s);
uint32_t zr_dsi_phy_status(NikonZ9State *s);
bool zr_dsi_read(NikonZ9State *s, hwaddr addr, unsigned size, uint64_t *value);
bool zr_dsi_write(NikonZ9State *s, hwaddr addr, uint64_t value, unsigned size);
char *get_zr_dsi_state(Object *obj, Error **errp);
uint32_t *engine1548_field_word(NikonZ9State *s, hwaddr addr,
                                      unsigned size, uint32_t *mask);
uint32_t *engine1548_control_word(NikonZ9State *s, hwaddr addr, unsigned size);
void engine1548_scanout_irq_update(NikonZ9State *s);
bool engine1548_scanout_active(NikonZ9State *s);
void engine1548_scanout_update(NikonZ9State *s);
bool engine1548_scanout_fetch(NikonZ9State *s);
void engine1548_scanout_tick(void *opaque);
void engine1548_console_update(void *opaque);
extern const GraphicHwOps engine1548_console_ops;
char *get_engine1548_scanout_state(Object *obj, Error **errp);
bool engine1548_control_write(NikonZ9State *s, hwaddr addr,
                                     uint64_t value, unsigned size);
char *get_engine1548_source_state(Object *obj, Error **errp);
char *get_engine1548_state(Object *obj, Error **errp);
uint32_t *engine1548_coefficient_word(NikonZ9State *s, hwaddr addr,
                                            unsigned size, uint32_t *mask);
uint32_t *engine1548_pending_word(NikonZ9State *s, hwaddr addr,
                                        unsigned size);
uint32_t *engine1548_output_word(NikonZ9State *s, hwaddr addr,
                                       unsigned size, uint32_t *mask);
uint32_t *usb_phy6_word(NikonZ9State *s, hwaddr addr, unsigned size,
                               uint32_t *allowed);
bool ipu_init_read(NikonZ9State *s, hwaddr addr, unsigned size,
                          uint64_t *value);
bool ipu_init_write(NikonZ9State *s, hwaddr addr, uint64_t value,
                           unsigned size);
int dsp_init_channel(NikonZ9State *s, hwaddr addr, unsigned size);
uint32_t task1500_ready_mask(NikonZ9State *s);
bool get_task1500_control_model(Object *obj, Error **errp);
void set_task1500_control_model(Object *obj, bool value, Error **errp);
char *get_task1500_control_state(Object *obj, Error **errp);
bool task1500_status_address(hwaddr addr, unsigned *ch);
bool task1500_global_pulse_access(NikonZ9State *s, hwaddr addr,
                                        uint64_t *value, unsigned size, bool write);
bool get_task1500_global_pulse_model(Object *obj, Error **errp);
void set_task1500_global_pulse_model(Object *obj, bool value, Error **errp);
char *get_task1500_global_pulse_state(Object *obj, Error **errp);
bool task1500_control_write(NikonZ9State *s, hwaddr addr, uint64_t value, unsigned size);
uint32_t *task_1500_word(NikonZ9State *s, hwaddr addr, unsigned size,
                               uint32_t *mask);
uint32_t *core1b_word(NikonZ9State *s, hwaddr addr, unsigned size,
                            uint32_t *mask);
int i2c_channel(NikonZ9State *s, hwaddr addr, unsigned size);
void i2c_update_irq(NikonZ9State *s, unsigned ch);
bool zr_lcd_control_enabled(NikonZ9State *s);
bool zr_lcd_control_transfer(NikonZ9State *s, unsigned ch);
char *get_zr_lcd_control_state(Object *obj, Error **errp);
bool orientation_config_byte(unsigned reg);
bool orientation_transfer(NikonZ9State *s, unsigned ch);
bool zr_orientation_enabled(NikonZ9State *s);
bool zr_orientation_config_byte(unsigned bank, unsigned reg);
const uint8_t *zr_orientation_sample(NikonZ9State *s);
char *get_zr_orientation_input(Object *obj, Error **errp);
void set_zr_orientation_input(Object *obj, const char *value, Error **errp);
bool zr_orientation_transfer(NikonZ9State *s, unsigned ch);
char *get_zr_orientation_state(Object *obj, Error **errp);
bool i2c_read(NikonZ9State *s, hwaddr addr, unsigned size, uint64_t *value);
bool i2c_write(NikonZ9State *s, hwaddr addr, uint64_t value, unsigned size);
int general_dma_channel(hwaddr addr, unsigned size, unsigned *word);
bool general_dma_address(NikonZ9State *s, unsigned ch, unsigned direction,
                                uint32_t local, uint64_t bytes, uint64_t *phys);
void general_dma_write(NikonZ9State *s, unsigned ch, unsigned word,
                              hwaddr addr, uint32_t value);
uint32_t *event_config_1508(NikonZ9State *s, hwaddr addr, unsigned size);
uint32_t *event_field_1508(NikonZ9State *s, hwaddr addr,
                                  unsigned size, uint32_t *mask);

void event_secondary_timing_update(NikonZ9State *s);
void event_front_boundary_update(NikonZ9State *s);
bool event_commit_1508(NikonZ9State *s, hwaddr addr, uint64_t value,
                              unsigned size);
void event_aux0_update_irq(NikonZ9State *s);
void event_aux1_update_irq(NikonZ9State *s);

void event_timing_update(NikonZ9State *s);
void engine150c_bit2_pulse(NikonZ9State *s);
void engine150c_bit6_pulse(NikonZ9State *s);
bool get_event1508_group_model(Object *obj, Error **errp);
void set_event1508_group_model(Object *obj, bool value, Error **errp);
char *get_event1508_group_state(Object *obj, Error **errp);
bool get_event1508_command_model(Object *obj, Error **errp);
bool get_event1508_aux_config_model(Object *obj, Error **errp);
void set_event1508_aux_config_model(Object *obj, bool value, Error **errp);
char *get_event1508_aux_config_state(Object *obj, Error **errp);
void set_event1508_command_model(Object *obj, bool value, Error **errp);
char *get_event1508_command_state(Object *obj, Error **errp);
void event_global0_update_irq(NikonZ9State *s);
bool get_event1508_global0_model(Object *obj, Error **errp);
void set_event1508_global0_model(Object *obj, bool value, Error **errp);
bool get_event1508_global0_paired_boundary(Object *obj, Error **errp);
void set_event1508_global0_paired_boundary(Object *obj, bool value, Error **errp);
bool get_event1508_global0_bit26_model(Object *obj, Error **errp);
void set_event1508_global0_bit26_model(Object *obj, bool value, Error **errp);
bool get_event1508_global0_bit10_model(Object *obj, Error **errp);
void set_event1508_global0_bit10_model(Object *obj, bool value, Error **errp);
void set_event_global0_bit10_input(Object *obj, const char *value, Error **errp);
void set_event_global0_input(Object *obj, const char *value, Error **errp);
char *get_event_global0_state(Object *obj, Error **errp);
void event_global1_update_irq(NikonZ9State *s);
bool get_event1508_global1_model(Object *obj, Error **errp);
void set_event1508_global1_model(Object *obj, bool value, Error **errp);
void set_event_global1_input(Object *obj, const char *value, Error **errp);
char *get_event_global1_state(Object *obj, Error **errp);

/* Original 40c2b124 registers INTID fe -> 40c2b190, whose first callback
 * slot is the observed 41159e0c. Only external channel-zero status is
 * currently supplied. No DMA/pixel completion is inferred from this bit. */
void primary_capture_deferred_try(NikonZ9State *s);
void event_channel_update_irq(NikonZ9State *s);
bool get_event1508_channel_model(Object *obj, Error **errp);
void set_event1508_channel_model(Object *obj, bool value, Error **errp);
void set_event_channel_input(Object *obj, const char *value, Error **errp);
void event_front_boundary_expire(void *opaque);
bool get_event_output0_boundary_model(Object *obj, Error **errp);
void set_event_output0_boundary_model(Object *obj, bool value, Error **errp);
bool get_event_front_global_end_model(Object *obj, Error **errp);
void set_event_front_global_end_model(Object *obj, bool value, Error **errp);
bool get_event_front_boundary_model(Object *obj, Error **errp);
void set_event_front_boundary_model(Object *obj, bool value, Error **errp);
char *get_event_front_boundary_state(Object *obj, Error **errp);
void event_secondary_timing_expire(void *opaque);
bool get_event_secondary_timing_model(Object *obj, Error **errp);
void set_event_secondary_timing_model(Object *obj, bool value, Error **errp);
char *get_event_secondary_timing_state(Object *obj, Error **errp);

/* A functional external timing source. The period is explicit host input;
 * enabling group0 and channel0 is an observed control boundary, not a
 * recovered physical sensor clock specification. It supplies only status
 * edges to two already modeled IRQ paths, without modifying guest RAM/PC. */
bool z63_sensor_timing(NikonZ9State *s);

bool statistics_active(NikonZ9State *s);
void statistics_tick(void *opaque);
void z63_sensor_frame(NikonZ9State *s);
void raw_pipeline_tick(void *opaque);

void raw_source_boundary_tick(NikonZ9State *s);
void primary_d980_tick(NikonZ9State *s);
void primary_d980_single_cancel(NikonZ9State *s);
void primary_d980_single_arm(NikonZ9State *s);

/* This explicitly selected finite input owns the RAW data and its source
 * notification until original stop/reset. A free-running counter clock
 * does not consume its preparation, write another frame or satisfy its
 * input wait before the real single-frame DMA. Physical timing unverified. */
bool video_raw_descriptor(NikonZ9State *s);
void video_backend_drain_tick(NikonZ9State *s);
void engine152c_stream_irq_update(NikonZ9State *s);

bool video_raw_has_decoder_packet(NikonZ9State *s);
bool video_raw_packet_blocks_producer(NikonZ9State *s);

bool video_raw_receive(NikonZ9State *s);
void video_primary_input_boundary_tick(NikonZ9State *s, bool sensor);
void video_raw_decoder_irq_update(NikonZ9State *s);
bool primary_d980_finite_input_owned(NikonZ9State *s);

#include "nikon-expeed-programmed-clock.h"
void event_timing_expire(void *opaque);
bool get_event1508_timing_model(Object *obj, Error **errp);
void set_event1508_timing_model(Object *obj, bool value, Error **errp);
void set_event_timing_period(Object *obj, const char *value, Error **errp);
char *get_event_channel_state(Object *obj, Error **errp);
bool get_event1508_aux_model(Object *obj, Error **errp);
bool get_event1508_aux_paired_boundary(Object *obj, Error **errp);
void set_event1508_aux_paired_boundary(Object *obj, bool value, Error **errp);
void set_event1508_aux_model(Object *obj, bool value, Error **errp);
void set_event_aux0_input(Object *obj, const char *value, Error **errp);
char *get_event_aux0_state(Object *obj, Error **errp);
bool get_event1508_aux1_model(Object *obj, Error **errp);
void set_event1508_aux1_model(Object *obj, bool value, Error **errp);
void set_event_aux1_input(Object *obj, const char *value, Error **errp);
char *get_event_aux1_state(Object *obj, Error **errp);
bool event_aux_status_index(hwaddr addr, unsigned size,
                                   unsigned *bank, unsigned *word);
void set_event_aux_status_input(Object *obj, const char *value, Error **errp);
char *get_event_aux_status_state(Object *obj, Error **errp);
char *get_event1508_front_state(Object *obj, Error **errp);
bool serial5_audio_config_access(NikonZ9State *s, hwaddr addr,
                                       uint64_t *value, unsigned size, bool write);
bool get_serial5_audio_idle_drain_model(Object *obj, Error **errp);
void set_serial5_audio_idle_drain_model(Object *obj, bool value, Error **errp);
char *get_serial5_audio_idle_drain_state(Object *obj, Error **errp);
bool get_serial5_audio_config_model(Object *obj, Error **errp);
void set_serial5_audio_config_model(Object *obj, bool value, Error **errp);
char *get_serial5_audio_config_state(Object *obj, Error **errp);
bool serial5_audio_sample_access(NikonZ9State *s, hwaddr addr,
                                       uint64_t *value, unsigned size, bool write);
void set_serial5_audio_sample_input(Object *obj, const char *value, Error **errp);
char *get_serial5_audio_sample_state(Object *obj, Error **errp);
uint32_t *serial5_config(NikonZ9State *s, hwaddr addr, unsigned size);
uint32_t *serial11_config(NikonZ9State *s, hwaddr addr, unsigned size);
void nand_reset(NikonZ9State *s);
uint32_t *peripheral24_word(NikonZ9State *s, hwaddr addr, unsigned size);
void pdma_irq_update(NikonZ9State *s, unsigned ch);
bool pdma_ram_address(NikonZ9State *s, unsigned direction,
                             uint32_t local, size_t bytes, uint64_t *phys);
void pdma_progress(NikonZ9State *s, unsigned ch, unsigned remaining);
bool serial_refill(NikonZ9State *s, unsigned ch);

void serial_write_peer_schedule(NikonZ9State *s, unsigned ch);
void serial_pio_update(NikonZ9State *s, unsigned ch);
void serial_abort(NikonZ9State *s, unsigned ch);
bool pdma_write(NikonZ9State *s, unsigned ch, unsigned word, uint32_t value);
int serial5_pcm_request(NikonZ9State *s, unsigned channel, uint64_t *physical);
void set_serial5_pcm_input(Object *obj, const char *value, Error **errp);
char *get_serial5_pcm_state(Object *obj, Error **errp);
bool serial_enable(NikonZ9State *s, unsigned ch);
char *get_serial_last_tx(Object *obj, Error **errp);
char *get_serial_state(Object *obj, Error **errp);
void set_serial_clock(Object *obj, const char *value, Error **errp);
void serial8_write_peer_schedule(NikonZ9State *s, unsigned ch);
bool audio_register_packet(NikonZ9State *s, const uint8_t *data,
                                  unsigned count, bool read, bool commit);
void set_audio_register_retention(Object *obj, bool value, Error **errp);
bool get_audio_register_retention(Object *obj, Error **errp);
char *get_audio_register_state(Object *obj, Error **errp);
void serial_write_peer_tick(void *opaque);
void serial8_write_peer_tick(void *opaque);
void set_serial8_write_peer(Object *obj, const char *value, Error **errp);
char *get_serial8_write_peer_state(Object *obj, Error **errp);
void set_serial_write_peer(Object *obj, const char *value, Error **errp);
char *get_serial_write_peer_state(Object *obj, Error **errp);
bool nand_config_word(unsigned off);
void nand_irq_update(NikonZ9State *s);
bool nand_ram_address(NikonZ9State *s, uint64_t local, size_t bytes, uint64_t *phys);
bool nand_transfer(NikonZ9State *s, uint32_t command, uint64_t *physical,
                          size_t *amount);
bool nand_command(NikonZ9State *s, uint32_t command);
bool nand_register_read(NikonZ9State *s, hwaddr addr, unsigned size,
                               uint64_t *value);
bool nand_register_write(NikonZ9State *s, hwaddr addr, unsigned size,
                                uint32_t value);
void ccomp_gpio_update(NikonZ9State *s);
void ccomp_gpio_feedback(void *opaque);
bool ccomp_gpio_write(NikonZ9State *s, hwaddr addr, uint64_t value, unsigned size);
bool get_ccomp_gpio_model(Object *obj, Error **errp);
void set_ccomp_gpio_model(Object *obj, bool value, Error **errp);
char *get_ccomp_gpio_state(Object *obj, Error **errp);
void capture_gpio_update(NikonZ9State *s);
bool get_capture_gpio_model(Object *obj, Error **errp);
void set_capture_gpio_model(Object *obj, bool value, Error **errp);
void set_capture_gpio_input(Object *obj, const char *value, Error **errp);
char *get_capture_gpio_state(Object *obj, Error **errp);
uint32_t *gpio_irq_word(NikonZ9State *s, hwaddr addr, unsigned size);
uint32_t *multi_io_word(NikonZ9State *s, hwaddr addr, unsigned size);
uint64_t multi_counter_tick_ns(NikonZ9State *s, unsigned ch);
uint32_t multi_counter_value(Z9MultiCounter *c);
void multi_counter_irq_update(Z9MultiCounter *c);
void multi_counter_pause(Z9MultiCounter *c);
bool multi_counter_arm(Z9MultiCounter *c);
void multi_counter_expire(void *opaque);
bool multi_counter_address(NikonZ9State *s, hwaddr addr);
bool multi_counter_read(NikonZ9State *s, hwaddr addr, uint64_t *value);
bool multi_counter_write(NikonZ9State *s, hwaddr addr, uint32_t value);
char *get_multi_counter_state(Object *obj, Error **errp);

uint64_t dma_read(void *opaque, hwaddr addr, unsigned size);
void dma_write(void *opaque, hwaddr addr, uint64_t value, unsigned size);
int dma_extra_offset(hwaddr addr, unsigned size);
uint32_t *stream154c_word(NikonZ9State *s, hwaddr addr, unsigned size,
                               bool write, uint32_t *mask);
char *get_stream154c_state(Object *obj, Error **errp);
uint32_t engine150c_stop_causes(uint32_t engines);
uint32_t engine150c_stop_command(uint32_t engines);

void statistics_update(NikonZ9State *s);
void primary_empty_end_update(NikonZ9State *s);
void engine150c_stop_irq_update(NikonZ9State *s);
uint32_t primary_empty_end_causes(uint32_t engines);
void primary_empty_end_tick(void *opaque);
bool get_primary_empty_end_model(Object *obj, Error **errp);
typedef struct {
    unsigned offset;
    uint32_t mask;
} nikon_z63_z9lab_anon_primary19d_config_fields_t;
extern const nikon_z63_z9lab_anon_primary19d_config_fields_t primary19d_config_fields[61];
bool get_primary19d_config_model(Object *obj, Error **errp);
void set_primary19d_config_model(Object *obj, bool value, Error **errp);
char *get_primary19d_config_state(Object *obj, Error **errp);
bool get_primary19d_submit_model(Object *obj, Error **errp);
void set_primary19d_submit_model(Object *obj, bool value, Error **errp);
char *get_primary19d_submit_state(Object *obj, Error **errp);
typedef struct {
    unsigned offset;
    uint32_t mask;
} nikon_z63_z9lab_anon_primary19bc_fields_t;
extern const nikon_z63_z9lab_anon_primary19bc_fields_t primary19bc_fields[13];
extern const hwaddr primary19bc_bases[2];
bool get_primary19bc_config_model(Object *obj, Error **errp);
void set_primary19bc_config_model(Object *obj, bool value, Error **errp);
bool get_primary19bc_submit_model(Object *obj, Error **errp);
void set_primary19bc_submit_model(Object *obj, bool value, Error **errp);
char *get_primary19bc_config_state(Object *obj, Error **errp);
char *get_primary19bc_submit_state(Object *obj, Error **errp);
bool primary194_field_mask(unsigned off, uint32_t *mask);
bool get_primary194_config_model(Object *obj, Error **errp);
void set_primary194_config_model(Object *obj, bool value, Error **errp);
char *get_primary194_config_state(Object *obj, Error **errp);
bool get_primary194_submit_model(Object *obj, Error **errp);
void set_primary194_submit_model(Object *obj, bool value, Error **errp);
char *get_primary194_submit_state(Object *obj, Error **errp);
void set_primary_metadata14c_input(Object *obj, const char *value, Error **errp);
char *get_primary_metadata14c_state(Object *obj, Error **errp);
void set_primary_empty_end_model(Object *obj, bool value, Error **errp);
char *get_primary_empty_end_state(Object *obj, Error **errp);
void statistics_load(NikonZ9State *s);
bool get_statistics_model(Object *obj, Error **errp);
void set_statistics_model(Object *obj, bool value, Error **errp);
char *get_statistics_raw(Object *obj, Error **errp);
void set_statistics_raw(Object *obj, const char *value, Error **errp);
char *get_statistics_state(Object *obj, Error **errp);
void zr_primary_bank1_irq_update(NikonZ9State *s);
void set_zr_primary_bank1_input(Object *obj, const char *value, Error **errp);
bool zr_primary_bank1_read(NikonZ9State *s, hwaddr addr, unsigned size, uint64_t *value);
bool zr_primary_bank1_write(NikonZ9State *s, hwaddr addr, uint64_t value, unsigned size);
char *get_zr_primary_bank1_state(Object *obj, Error **errp);
void set_engine150c_bit2_input(Object *obj, const char *value, Error **errp);
void set_engine150c_bit6_input(Object *obj, const char *value, Error **errp);
bool engine150c_stop_read(NikonZ9State *s, hwaddr addr,
                                 unsigned size, uint64_t *value);
typedef struct {
    unsigned offset;
    uint32_t mask;
} nikon_z63_z9lab_anon_config1524_fields_t;
extern const nikon_z63_z9lab_anon_config1524_fields_t config1524_fields[65];
uint32_t engine1524_parameter(const uint32_t *words, unsigned offset);
uint32_t engine1524_luma_sad(const uint8_t *current,
                                    const uint8_t *previous,
                                    unsigned x, unsigned y,
                                    int dx, int dy, unsigned width,
                                    unsigned height, unsigned stride);

/* Native registration at 40c1345c passes hexadecimal 0x134 unchanged
 * through 40c00710 to the GIC driver: decimal INTID 308. */
enum { ENGINE1524_INTID = 0x134 };
void engine1524_irq_update(NikonZ9State *s);
bool engine1524_mvd_process(NikonZ9State *s);
void set_config1524_control100_input(Object *obj, const char *value, Error **errp);
bool get_config1524_model(Object *obj, Error **errp);
bool get_engine1524_control_model(Object *obj, Error **errp);
bool get_engine1524_mvd_model(Object *obj, Error **errp);
bool get_low_service_ram_model(Object *obj, Error **errp);
void set_low_service_ram_model(Object *obj, bool value, Error **errp);
void set_low_service_status_input(Object *obj, const char *value,
                                         Error **errp);
char *get_low_service_status_state(Object *obj, Error **errp);
bool get_service_controller_model(Object *obj, Error **errp);
void set_service_controller_model(Object *obj, bool value, Error **errp);
void set_service_controller_status_input(Object *obj, const char *value,
                                                Error **errp);
void set_service_cluster_inputs(Object *obj, const char *value,
                                       Error **errp);
char *get_service_controller_state(Object *obj, Error **errp);
bool service_controller_write(NikonZ9State *s, hwaddr addr,
                                     uint64_t value, unsigned size);
bool service_cluster_read(NikonZ9State *s, hwaddr addr,
                                unsigned size, uint64_t *value);
bool service_cluster_write(NikonZ9State *s, hwaddr addr,
                                  uint64_t value, unsigned size);
char *get_service_cluster_state(Object *obj, Error **errp);
void set_engine1524_mvd_model(Object *obj, bool value, Error **errp);
void set_engine1524_control_model(Object *obj, bool value, Error **errp);
char *get_engine1524_state(Object *obj, Error **errp);
void set_config1524_model(Object *obj, bool value, Error **errp);
char *get_config1524_state(Object *obj, Error **errp);
char *get_setup1524_state(Object *obj, Error **errp);
bool get_service_core_event_model(Object *obj, Error **errp);
void set_service_core_event_model(Object *obj, bool value, Error **errp);
char *get_runtime_clock_state(Object *obj, Error **errp);
typedef struct { unsigned offset; uint32_t mask; } nikon_z63_z9lab_anon_primary_d980_fields_t;
extern const nikon_z63_z9lab_anon_primary_d980_fields_t primary_d980_fields[28];
bool get_primary_d980_model(Object *obj, Error **errp);
void set_primary_d980_model(Object *obj, bool value, Error **errp);
bool get_primary_d980_stream_model(Object *obj, Error **errp);
void set_primary_d980_stream_model(Object *obj, bool value, Error **errp);
bool get_primary_d980_packed14_model(Object *obj, Error **errp);
void set_primary_d980_packed14_model(Object *obj, bool value, Error **errp);
bool get_primary20_empty_reset_model(Object *obj, Error **errp);
void set_primary20_empty_reset_model(Object *obj, bool value, Error **errp);
char *get_primary20_reset_state(Object *obj, Error **errp);
char *get_yuvcmp_empty_reset_state(Object *obj, Error **errp);
char *get_primary_routing_reset_state(Object *obj, Error **errp);
bool get_primary_d980_single_model(Object *obj, Error **errp);
void set_primary_d980_single_model(Object *obj, bool value, Error **errp);
char *get_primary_d980_single_state(Object *obj, Error **errp);
bool get_primary_d980_source_notify_model(Object *obj, Error **errp);
void set_primary_d980_source_notify_model(Object *obj, bool value, Error **errp);
char *get_primary_d980_source_notify_state(Object *obj, Error **errp);
bool get_primary_d980_live_single_model(Object *obj, Error **errp);
void set_primary_d980_live_single_model(Object *obj, bool value, Error **errp);
bool get_primary_d980_prepared_start_model(Object *obj, Error **errp);
void set_primary_d980_prepared_start_model(Object *obj, bool value, Error **errp);
char *get_primary_d980_prepared_start_state(Object *obj, Error **errp);
bool get_primary_d980_channel_boundary_model(Object *obj, Error **errp);
void set_primary_d980_channel_boundary_model(Object *obj, bool value, Error **errp);
char *get_primary_d980_channel_boundary_state(Object *obj, Error **errp);
bool get_primary_capture_direct_stop_model(Object *obj, Error **errp);
void set_primary_capture_direct_stop_model(Object *obj, bool value, Error **errp);
char *get_primary_capture_direct_stop_state(Object *obj, Error **errp);
char *get_primary_d980_state(Object *obj, Error **errp);
bool primary_d980_write(NikonZ9State *s, hwaddr addr, uint64_t value, unsigned size);
bool get_primary_stopped_source_reset_model(Object *obj, Error **errp);
void set_primary_stopped_source_reset_model(Object *obj, bool value, Error **errp);
bool get_primary_preview_reset_model(Object *obj, Error **errp);
void set_primary_preview_reset_model(Object *obj, bool value, Error **errp);
char *get_primary_preview_reset_state(Object *obj, Error **errp);
bool get_primary_reset_idle_stop_model(Object *obj, Error **errp);
void set_primary_reset_idle_stop_model(Object *obj, bool value, Error **errp);
bool get_primary_reset_queued_start_model(Object *obj, Error **errp);
void set_primary_reset_queued_start_model(Object *obj, bool value, Error **errp);
char *get_primary_reset_queued_start_state(Object *obj, Error **errp);
char *get_primary_reset_state(Object *obj, Error **errp);
bool get_primary_reset_parameter_retention_model(Object *obj, Error **errp);
void set_primary_reset_parameter_retention_model(Object *obj, bool value, Error **errp);
char *get_primary_reset_parameter_retention_state(Object *obj, Error **errp);

uint32_t primary_direct_map(uint32_t bits, unsigned group, bool inverse);
bool capture_stream_can_rearm(NikonZ9State *s, unsigned j);
bool primary_future_capture_graph_owned(NikonZ9State *s);
bool primary_idle_pulse_quiescent(NikonZ9State *s);
bool primary_bounded_reset_write(NikonZ9State *s, hwaddr addr,
                                        uint64_t value, unsigned size);
typedef struct { uint32_t engine, cause; unsigned group; } nikon_z63_z9lab_anon_primary_direct_stops_t;
extern const nikon_z63_z9lab_anon_primary_direct_stops_t primary_direct_stops[13];
bool video_forced_stop_quiescent(NikonZ9State *s);
bool get_video_forced_stop_model(Object *obj, Error **errp);
void set_video_forced_stop_model(Object *obj, bool value, Error **errp);
char *get_video_forced_stop_state(Object *obj, Error **errp);
bool engine150c_stop_write(NikonZ9State *s, hwaddr addr,
                                  uint64_t value, unsigned size);
bool get_primary_parameter_control_model(Object *obj, Error **errp);
void set_primary_parameter_control_model(Object *obj, bool value, Error **errp);
char *get_primary_parameter_control_state(Object *obj, Error **errp);

bool primary_d980_ready(NikonZ9State *s);
uint32_t primary_masked_capture_end_restart(NikonZ9State *s, uint64_t value);
bool engine150c_control_write(NikonZ9State *s, hwaddr addr,
                                     uint64_t value, unsigned size);
char *get_engine150c_state(Object *obj, Error **errp);
uint32_t engine150c_primary_mask(unsigned off);
uint32_t engine150cea_mask(unsigned off);
uint32_t engine150ce_parameter_mask(unsigned off);
uint32_t engine150d6_mask(unsigned off);
uint32_t engine150d8_mask(unsigned off);
uint32_t *engine_150c_upper_word(NikonZ9State *s, hwaddr addr, unsigned size,
                                       uint32_t *mask);

/* Original objects a02808598/a028085b0/a028085c8 contain these three
 * independent bases. 40c0ad78 configures two groups of four channels.
 * Parameter writes do not create pixels. The RAW model additionally supports
 * source gating and a synchronous drain, since its DMA work is synchronous. */
void capture_nv16_try(NikonZ9State *s);
void capture_nv16_cancel(NikonZ9State *s);
void raw_pipeline_irq_update(NikonZ9State *s);
int engine1518_instance(NikonZ9State *s, hwaddr addr, unsigned size,
                               unsigned *off);
uint32_t engine1518_mask(unsigned off);
void engine1518_update_irq(Z9Engine1518 *e);
bool engine1518_read(NikonZ9State *s, hwaddr addr, unsigned size,
                            uint64_t *value);
bool engine1518_write(NikonZ9State *s, hwaddr addr, uint64_t value,
                             unsigned size);
char *get_engine1518_state(Object *obj, Error **errp);
uint32_t engine152_mask(unsigned off);
bool get_engine152_control_model(Object *obj, Error **errp);
void set_engine152_control_model(Object *obj, bool value, Error **errp);
bool get_primary19bc_zero_results_input(Object *obj, Error **errp);
void set_primary19bc_zero_results_input(Object *obj, bool value, Error **errp);
char *get_primary19bc_result_state(Object *obj, Error **errp);
bool get_pipeline_aux_zero_input(Object *obj, Error **errp);
void set_pipeline_aux_zero_input(Object *obj, bool value, Error **errp);
bool engine152_read(NikonZ9State *s, hwaddr addr, unsigned size,
                           uint64_t *value);
bool engine152_write(NikonZ9State *s, hwaddr addr, uint64_t value,
                            unsigned size);
char *get_engine152_state(Object *obj, Error **errp);
int engine151_instance(NikonZ9State *s, hwaddr addr, unsigned size,
                              unsigned *off);
uint32_t engine151_mask(unsigned instance, unsigned off);
bool get_engine151_control_model(Object *obj, Error **errp);
void set_engine151_control_model(Object *obj, bool value, Error **errp);
bool engine151_program_ready(NikonZ9State *s, unsigned i,
                                    const uint32_t *c, uint64_t parameter_valid);
bool engine151_control_ready(NikonZ9State *s, unsigned i);
bool engine151_running_ready(NikonZ9State *s, unsigned i);
bool get_engine151_active_program_model(Object *obj, Error **errp);
void set_engine151_active_program_model(Object *obj, bool value, Error **errp);
char *get_engine151_active_program_state(Object *obj, Error **errp);
char *get_engine151_control_state(Object *obj, Error **errp);
void engine151_update_irq(NikonZ9State *s, unsigned i);
bool engine151_read(NikonZ9State *s, hwaddr addr, unsigned size,
                           uint64_t *value);
unsigned engine151_capture_sample(const uint8_t *row, unsigned x, unsigned bits);
bool engine151_raw_output_ready(NikonZ9State *s, unsigned i,
    uint64_t source, uint64_t inbytes, uint64_t y, uint64_t uv, uint64_t plane);
bool get_engine151_raw_output_model(Object *obj, Error **errp);
void set_engine151_raw_output_model(Object *obj, bool value, Error **errp);
char *get_engine151_raw_output_state(Object *obj, Error **errp);

void engine15e2_deferred_input_notify(NikonZ9State *s);
void engine1540_wait_try(NikonZ9State *s);
void engine1540_wait_cancel(NikonZ9State *s);

bool engine153_future_source(NikonZ9State *s, uint64_t source);
bool primary_d980_effective_geometry(NikonZ9State *s, bool validate_only,
                                            unsigned *format, unsigned *width,
                                            unsigned *height, unsigned *stride);
bool engine151_capture_pixels(NikonZ9State *s, unsigned i, bool validate_only);
bool engine151_capture_queue(NikonZ9State *s);
void engine151_capture_wait_cancel(NikonZ9State *s, unsigned i);
void engine151_capture_wait_try(NikonZ9State *s);
char *get_engine151_capture_wait_state(Object *obj, Error **errp);
bool get_engine151_capture_pixels_model(Object *obj, Error **errp);
void set_engine151_capture_pixels_model(Object *obj, bool value, Error **errp);
char *get_engine151_capture_pixels_state(Object *obj, Error **errp);
bool engine151_video_ready(NikonZ9State *s, unsigned i);
bool video_secondary_isp_ready(NikonZ9State *s);
bool video_secondary_parallel_route(NikonZ9State *s);
bool video_secondary_sensor_route(NikonZ9State *s);
void video_secondary_sensor_cancel(NikonZ9State *s);
bool video_secondary_sensor_receive(NikonZ9State *s);
bool get_video_secondary_parallel_model(Object *obj, Error **errp);
void set_video_secondary_parallel_model(Object *obj, bool value, Error **errp);
bool get_video_secondary_sensor_model(Object *obj, Error **errp);
void set_video_secondary_sensor_model(Object *obj, bool value, Error **errp);
char *get_video_secondary_sensor_state(Object *obj, Error **errp);
bool get_video_secondary_source_end_model(Object *obj, Error **errp);
void set_video_secondary_source_end_model(Object *obj, bool value, Error **errp);
char *get_video_secondary_source_end_state(Object *obj, Error **errp);
bool get_video_primary_boundaries_model(Object *obj, Error **errp);
void set_video_primary_boundaries_model(Object *obj, bool value, Error **errp);
bool get_video_primary_input_boundary_model(Object *obj, Error **errp);
void set_video_primary_input_boundary_model(Object *obj, bool value, Error **errp);
char *get_video_primary_boundaries_state(Object *obj, Error **errp);
bool get_video_receiver_before_supplier_model(Object *obj, Error **errp);
void set_video_receiver_before_supplier_model(Object *obj, bool value, Error **errp);
bool get_video_secondary_isp_model(Object *obj, Error **errp);
void set_video_secondary_isp_model(Object *obj, bool value, Error **errp);
char *get_video_secondary_isp_state(Object *obj, Error **errp);
bool get_video_source_end_model(Object *obj, Error **errp);
void set_video_source_end_model(Object *obj, bool value, Error **errp);
char *get_video_source_end_state(Object *obj, Error **errp);
bool get_video_yuv_output_events_model(Object *obj, Error **errp);
void set_video_yuv_output_events_model(Object *obj, bool value, Error **errp);
char *get_video_yuv_output_state(Object *obj, Error **errp);
bool get_engine151_video_stream_model(Object *obj, Error **errp);
void set_engine151_video_stream_model(Object *obj, bool value, Error **errp);
bool engine151_write(NikonZ9State *s, hwaddr addr, uint64_t value,
                            unsigned size);
char *get_engine151_state(Object *obj, Error **errp);
extern const uint32_t engine1542_bases[40];

#include "nikon-expeed-capture-pool.h"
#include "nikon-z9-capture-nv16.h"
int engine1542_instance(NikonZ9State *s, hwaddr addr, unsigned size,
                              unsigned *off);
unsigned engine1542_status(unsigned i);
uint32_t engine1542_mask(unsigned i, unsigned off);
uint32_t z63_e_histogram_mask(unsigned off);
bool engine1542_read(NikonZ9State *s, hwaddr addr, unsigned size,
                            uint64_t *value);
bool get_engine1543_control_model(Object *obj, Error **errp);
void set_engine1543_control_model(Object *obj, bool value, Error **errp);
bool get_engine1543_capture_control_model(Object *obj, Error **errp);
void set_engine1543_capture_control_model(Object *obj, bool value,
                                                 Error **errp);
bool engine1543_capture_ready(NikonZ9State *s, unsigned j);
bool z63_engine1543_standby_ready(NikonZ9State *s, unsigned j);
bool engine1543_video_ready(NikonZ9State *s, unsigned j);
bool get_engine1543_video_control_model(Object *obj, Error **errp);
void set_engine1543_video_control_model(Object *obj, bool value, Error **errp);
bool engine1543_ready(NikonZ9State *s, unsigned j);
bool get_capture_stream_rearm_model(Object *obj, Error **errp);
void set_capture_stream_rearm_model(Object *obj, bool value, Error **errp);
char *get_capture_stream_rearm_state(Object *obj, Error **errp);
bool engine1543_retained_video_start(NikonZ9State *s, unsigned j, uint64_t value);
bool get_engine1543_retained_start_model(Object *obj, Error **errp);
void set_engine1543_retained_start_model(Object *obj, bool value, Error **errp);
bool engine1543_control_write(NikonZ9State *s, unsigned i,
                                    hwaddr addr, uint64_t value);
char *get_engine1543_control_state(Object *obj, Error **errp);

#include "nikon-z9-pixels.h"
void engine153_deferred_try(NikonZ9State *s);
#include "nikon-z9-d980.h"
#include "nikon-z9-jpeg.h"
bool primary_d980_submitted_geometry(NikonZ9State *s, unsigned *format,
                                            unsigned *width, unsigned *height,
                                            unsigned *stride);


#include "nikon-z9-thumbnail-nv16.h"
#include "nikon-expeed-video-preview.h"
extern const unsigned engine1542_ram_input_offsets[14];
bool engine1542_ram_input_ready(NikonZ9State *s);
bool engine1542_ram_input_control(NikonZ9State *s, hwaddr addr, uint64_t value);
extern const unsigned z63_playback_resize_offsets[11];
int z63_playback_resize_offset(unsigned off);
void z63_playback_resize_run(NikonZ9State *s);
bool z63_playback_resize_control(NikonZ9State *s, hwaddr addr,
                                        uint64_t value);
bool get_engine1542_ram_input_model(Object *obj, Error **errp);
void set_engine1542_ram_input_model(Object *obj, bool value, Error **errp);
char *get_engine1542_ram_input_state(Object *obj, Error **errp);
bool engine1542_write(NikonZ9State *s, hwaddr addr, uint64_t value,
                             unsigned size);
char *get_engine1542_state(Object *obj, Error **errp);
uint32_t *engine_init_word(NikonZ9State *s, hwaddr addr, unsigned size);
void adc_irq_update(NikonZ9State *s);
bool adc_read(NikonZ9State *s, hwaddr addr, unsigned size, uint64_t *value);
bool adc_write(NikonZ9State *s, hwaddr addr, uint64_t value, unsigned size);
void set_adc_input(Object *obj, const char *value, Error **errp);
char *get_adc_state(Object *obj, Error **errp);
void engine153_irq_update(NikonZ9State *s, unsigned bank);
bool engine153_frame_pass(NikonZ9State *s, unsigned bank, bool validate_only);
bool engine153_deferred_queue(NikonZ9State *s, unsigned bank);
bool get_engine153_deferred_input(Object *obj, Error **errp);
void set_engine153_deferred_input(Object *obj,bool value,Error **errp);
char *get_engine153_deferred_state(Object *obj, Error **errp);
bool get_engine153_alternate_bank_model(Object *obj, Error **errp);
void set_engine153_alternate_bank_model(Object *obj, bool value, Error **errp);
char *get_engine153_alternate_bank_state(Object *obj, Error **errp);
bool get_engine153_frame_pass_model(Object *obj, Error **errp);
void set_engine153_frame_pass_model(Object *obj, bool value, Error **errp);
char *get_engine153_frame_pass_state(Object *obj, Error **errp);
bool get_engine153_inplace_identity_model(Object *obj, Error **errp);
void set_engine153_inplace_identity_model(Object *obj, bool value, Error **errp);
char *get_engine153_inplace_identity_state(Object *obj, Error **errp);
uint32_t yuvcmp_config_mask(unsigned off);
bool yuvcmp_config_access(NikonZ9State *s, hwaddr addr,
                                 uint64_t *value, unsigned size, bool write);
bool get_yuvcmp_config_model(Object *obj, Error **errp);
void set_yuvcmp_config_model(Object *obj, bool value, Error **errp);
bool get_yuvcmp_channels_model(Object *obj, Error **errp);
void set_yuvcmp_channels_model(Object *obj, bool value, Error **errp);
char *get_yuvcmp_config_state(Object *obj, Error **errp);
bool video_peripheral_access(NikonZ9State *s, hwaddr addr,
                                    uint64_t *value, unsigned size, bool write);
bool video_processing_word(unsigned off);
bool video_processing_input_idle(NikonZ9State *s);
bool video_processing_port_initialized(NikonZ9State *s,unsigned port);
bool video_processing_config_access(NikonZ9State *s,hwaddr addr,
                                          uint64_t *value,unsigned size,bool write);
bool get_video_processing_config_model(Object *obj, Error **errp);
void set_video_processing_config_model(Object *obj,bool value,Error **errp);
char *get_video_processing_config_state(Object *obj,Error **errp);
bool video_reset15_access(NikonZ9State *s, hwaddr addr, uint64_t value, unsigned size);
bool video_nr_fresh_release(NikonZ9State *s, hwaddr addr, uint64_t value, unsigned size);
bool video_nr_empty_assert(NikonZ9State *s, hwaddr addr,
                                  uint64_t value, unsigned size);
bool video_nr_reset_access(NikonZ9State *s, hwaddr addr,
                                  uint64_t value, unsigned size);
bool get_video_initial_reset_model(Object *obj, Error **errp);
void set_video_initial_reset_model(Object *obj, bool value, Error **errp);
char *get_video_initial_reset_state(Object *obj, Error **errp);
bool get_video_nr_reset_model(Object *obj, Error **errp);
void set_video_nr_reset_model(Object *obj, bool value, Error **errp);
char *get_video_nr_reset_state(Object *obj, Error **errp);
bool get_video_peripheral_control_model(Object *obj, Error **errp);
void set_video_peripheral_control_model(Object *obj, bool value, Error **errp);
char *get_video_peripheral_control_state(Object *obj, Error **errp);
bool video_backend_drain_control(NikonZ9State *s, hwaddr addr,
                                        uint64_t value, unsigned size);
void video_backend_drain_ack(NikonZ9State *s, unsigned i, uint32_t value);
bool get_video_backend_drain_model(Object *obj, Error **errp);
void set_video_backend_drain_model(Object *obj, bool value, Error **errp);
char *get_video_backend_drain_state(Object *obj, Error **errp);
bool engine1530_stream_control(NikonZ9State *s, hwaddr addr,
                                      uint64_t value, unsigned size);
uint32_t *engine1530_config_register(NikonZ9State *s, hwaddr addr,
                                          uint32_t *mask, unsigned *off, bool *core);
bool engine1530_config_read(NikonZ9State *s, hwaddr addr,
                                  unsigned size, uint64_t *value);
bool engine1530_config_write(NikonZ9State *s, hwaddr addr,
                                   uint64_t value, unsigned size);
char *get_engine1530_config_state(Object *obj, Error **errp);
bool engine153_config_register(NikonZ9State *s, hwaddr addr,
                                      unsigned *bank, unsigned *off, uint32_t *mask);
bool engine153_config_read(NikonZ9State *s, hwaddr addr,
                                  unsigned size, uint64_t *value);
bool engine153_config_write(NikonZ9State *s, hwaddr addr,
                                   uint64_t value, unsigned size);
bool get_engine153_config_model(Object *obj, Error **errp);
void set_engine153_config_model(Object *obj, bool value, Error **errp);
char *get_engine153_config_state(Object *obj, Error **errp);
void engine15e2_jpeg_irq_update(NikonZ9State *s);
int engine15e2_owned_source(NikonZ9State *s, unsigned b);
uint64_t engine15e2_source_generation(NikonZ9State *s, int owner);
unsigned engine15e2_source_chroma_divisor(NikonZ9State *s,int owner);
bool engine15e2_small_count_owner(NikonZ9State *s, int owner);
bool engine15e2_queued_count(NikonZ9State *s, unsigned b);
bool engine15e2_jpeg_source_ready(NikonZ9State *s, unsigned b);
bool engine15e2_limit_disabled_request(NikonZ9State *s, unsigned b);
bool engine15e2_jpeg_request(NikonZ9State *s, unsigned b);
bool engine15e2_jpeg_pixels(NikonZ9State *s, unsigned b);
bool engine15e2_deferred_armed(NikonZ9State *s, unsigned b);
bool get_engine15e2_deferred_input_model(Object *obj, Error **errp);
void set_engine15e2_deferred_input_model(Object *obj, bool value, Error **errp);
char *get_engine15e2_deferred_input_state(Object *obj, Error **errp);
bool engine15e2_jpeg_read(NikonZ9State *s, unsigned b, unsigned off,
                                unsigned size, uint64_t *value);
bool engine15e2_jpeg_write(NikonZ9State *s, unsigned b, unsigned off,
                                 uint64_t value, unsigned size);
bool get_engine15e2_preflight_model(Object *obj, Error **errp);
void set_engine15e2_preflight_model(Object *obj, bool value, Error **errp);
char *get_engine15e2_preflight_state(Object *obj, Error **errp);
bool get_engine15e2_result474_model(Object *obj, Error **errp);
void set_engine15e2_result474_model(Object *obj, bool value, Error **errp);
bool get_engine15e2_limit_disabled_model(Object *obj, Error **errp);
void set_engine15e2_limit_disabled_model(Object *obj, bool value, Error **errp);
char *get_engine15e2_limit_disabled_state(Object *obj, Error **errp);
bool get_engine15e2_alternate_bank_model(Object *obj, Error **errp);
void set_engine15e2_alternate_bank_model(Object *obj, bool value, Error **errp);
char *get_engine15e2_alternate_bank_state(Object *obj, Error **errp);
bool get_engine15e2_jpeg_model(Object *obj, Error **errp);
void set_engine15e2_jpeg_model(Object *obj, bool value, Error **errp);
char *get_engine15e2_jpeg_state(Object *obj, Error **errp);
bool engine15e2_config_register(NikonZ9State *s, hwaddr addr,
                                     unsigned *bank, unsigned *off,
                                     uint32_t *mask, bool *readable);
bool engine15e2_zero_field(unsigned off);

/*
 * Z 6III (z63-jpeg-decode, z9lab_attach.c.in): a core in decode mode.
 * Playback and the menus' sample pictures decode on the same two cores
 * that encode the stills. sub_40C9B4CC runs the job: sub_40C0D0F4 resets
 * the core (+0x004 bit 31, +0x488 bit 31 polled clear), sub_40C0D4B8
 * writes mode 0x39 (bit 3: decode; bits 0..2: 1, the 4:2:2 the encoder
 * takes) and the job -- input +0x440 << 4 and its length in 512-byte
 * blocks at +0x458, scale steps at +0x400/+0x404 bits 2..3, the two
 * output planes at +0x430/+0x434 << 4 -- and sub_40C0D614 starts it:
 * +0x004 |= 1, then +0x404 = 0x4000 (input DMA). The handler
 * sub_40C0C774 takes the core through two stops:
 *
 *   status 0x08000000|0x02000000, the header: it reads the size at +0x1c
 *   (width) and +0x3c, or +0x18 when +0x3c is 0 (height), checks the
 *   stream's sampling in +0x000 bits 0..2 against the job's (else 0x2800,
 *   the job retried), programs the output -- pitches +0x410/+0x414,
 *   width/height +0x418/+0x41c, a source window +0x420..+0x428 -- sets
 *   +0x400 = 0x4000 (output DMA) and, while +0x038 reads non-zero,
 *   continues the core with +0x004 |= 2;
 *
 *   status 0x0800c000 with +0x02c bit 31, the end, as the encoder's: flags
 *   1, 0x20000 and 0x40000, whose 0x60001 the job's callback
 *   (sub_40C9BADC) takes as done, with the width and height the header
 *   stop left in the job.
 *
 * Modelled with libjpeg (nikon-z63-jpegdec.h) on the input as it is in
 * RAM: the header stop when the start and the input DMA are both set,
 * the image written as NV16 (or NV12 for a 4:2:0 stream: luma plane, then
 * Cb/Cr pairs, Cb first, as the encoder reads them) when the continue
 * and the output DMA are. DECLARED: both stops are immediate; the header
 * stop also sets status bit 12, which the handler ignores in decode mode
 * but +0x484 enables, so that the line rises (bits 25/27 are not enabled
 * there); +0x038 reads 1 between the stops; +0x030/+0x034 read 0; a
 * stream libjpeg refuses (or that is outside RAM) ends with status
 * 0x20400000, which the handler takes as an error (flag 0x40). The core
 * leaves decode mode when +0x000 is written without bit 3.
 */
#include "nikon-z63-jpegdec.h"
void z63_jdec_irq_update(NikonZ9State *s, unsigned b);
void z63_jdec_fail(NikonZ9State *s, unsigned b, const char *why);
uint8_t *z63_jdec_input(NikonZ9State *s, unsigned b, size_t *len);
void z63_jdec_header(NikonZ9State *s, unsigned b);
void z63_jdec_run(NikonZ9State *s, unsigned b);
bool z63_jdec_read(NikonZ9State *s, unsigned b, unsigned off,
                          unsigned size, uint64_t *value);
bool z63_jdec_write(NikonZ9State *s, unsigned b, unsigned off,
                           uint64_t value, unsigned size);
bool engine15e2_config_read(NikonZ9State *s, hwaddr addr,
                                 unsigned size, uint64_t *value);
bool engine15e2_config_write(NikonZ9State *s, hwaddr addr,
                                  uint64_t value, unsigned size);
bool get_engine15e2_config_model(Object *obj, Error **errp);
void set_engine15e2_config_model(Object *obj, bool value, Error **errp);
char *get_engine15e2_config_state(Object *obj, Error **errp);
bool get_engine151_average_result_model(Object *obj, Error **errp);
void set_engine151_average_result_model(Object *obj, bool value, Error **errp);
char *get_engine151_average_result_state(Object *obj, Error **errp);
bool engine152c_register(NikonZ9State *s, hwaddr addr,
                               unsigned *bank, unsigned *off, uint32_t *mask);
bool get_backend_program_epoch_model(Object *obj, Error **errp);
void set_backend_program_epoch_model(Object *obj, bool value, Error **errp);
char *get_backend_program_epoch_state(Object *obj, Error **errp);
bool engine152c_stream_start(NikonZ9State *s);
void engine152c_stream_tick(void *opaque);
bool get_engine152c_stream_model(Object *obj, Error **errp);
bool get_engine152c_stream_copy_model(Object *obj, Error **errp);
void set_engine152c_stream_model(Object *obj, bool value, Error **errp);
void set_engine152c_stream_copy_model(Object *obj, bool value, Error **errp);
char *get_engine152c_stream_state(Object *obj, Error **errp);
bool engine152c_config_read(NikonZ9State *s, hwaddr addr,
                                  unsigned size, uint64_t *value);
bool engine152c_request_start(NikonZ9State *s);
bool get_engine152c_request_model(Object *obj, Error **errp);
void set_engine152c_request_model(Object *obj, bool value, Error **errp);
char *get_engine152c_request_state(Object *obj, Error **errp);
bool engine152c_config_write(NikonZ9State *s, hwaddr addr,
                                   uint64_t value, unsigned size);

#include "nikon-z9-video-raw.h"
#include "nikon-z9-wave5.h"
#include "nikon-expeed-lossless.h"
#include "nikon-expeed-dsp-boot.h"
bool get_engine152c_config_model(Object *obj, Error **errp);
void set_engine152c_config_model(Object *obj, bool value, Error **errp);
char *get_engine152c_config_state(Object *obj, Error **errp);
void engine1544_copy_update_irq(NikonZ9State *s);
bool engine1544_copy_write(NikonZ9State *s, hwaddr addr, uint64_t value, unsigned size);
bool get_engine1544_neutral_copy_model(Object *obj, Error **errp);
void set_engine1544_neutral_copy_model(Object *obj, bool value, Error **errp);
char *get_engine1544_neutral_copy_state(Object *obj, Error **errp);
bool engine1544_config_register(NikonZ9State *s, hwaddr addr, unsigned *off, uint32_t *mask);
bool engine1544_config_read(NikonZ9State *s, hwaddr addr, unsigned size, uint64_t *value);
bool engine1544_config_write(NikonZ9State *s, hwaddr addr, uint64_t value, unsigned size);
bool get_engine1544_config_model(Object *obj, Error **errp);
void set_engine1544_config_model(Object *obj, bool value, Error **errp);
char *get_engine1544_config_state(Object *obj, Error **errp);
bool raw_transport_bank(NikonZ9State *s, hwaddr addr, unsigned *bank, hwaddr *base);
bool get_engine1540_alternate_bank_model(Object *obj, Error **errp);
void set_engine1540_alternate_bank_model(Object *obj, bool value, Error **errp);
char *get_engine1540_alternate_bank_state(Object *obj, Error **errp);
bool engine1540_descriptor_address(NikonZ9State *s, hwaddr addr, unsigned *i, uint32_t *mask, unsigned *bank);
bool engine1540_descriptor_read(NikonZ9State *s, hwaddr addr, unsigned size, uint64_t *value);
bool engine1540_descriptor_write(NikonZ9State *s, hwaddr addr, uint64_t value, unsigned size);
bool get_engine1540_descriptors_model(Object *obj, Error **errp);
void set_engine1540_descriptors_model(Object *obj, bool value, Error **errp);
char *get_engine1540_descriptors_state(Object *obj, Error **errp);
bool engine1540_parameter_address(NikonZ9State *s, hwaddr addr, unsigned *off, uint32_t *mask, unsigned *bank);
bool engine1540_parameter_read(NikonZ9State *s, hwaddr addr, unsigned size, uint64_t *value);
bool engine1540_parameter_write(NikonZ9State *s, hwaddr addr, uint64_t value, unsigned size);
bool get_engine1540_parameters_model(Object *obj, Error **errp);
void set_engine1540_parameters_model(Object *obj, bool value, Error **errp);
char *get_engine1540_parameters_state(Object *obj, Error **errp);
void engine1540_frame_update_irq(NikonZ9State *s, unsigned bank);
bool engine1540_frame_read(NikonZ9State *s, hwaddr addr, unsigned size, uint64_t *value);
bool engine1540_packed_conversion(NikonZ9State *s, unsigned bank);
char *get_engine1540_reencode_state(Object *obj, Error **errp);
char *get_engine1540_conversion_state(Object *obj, Error **errp);
int engine1540_reencode_owner(NikonZ9State *s, unsigned bank, uint64_t source, uint64_t target);
bool engine1540_transfer(NikonZ9State *s, unsigned bank, bool validate_only, bool future);
bool engine1540_frame_write(NikonZ9State *s, hwaddr addr, uint64_t value, unsigned size);
char *get_engine1540_wait_state(Object *obj, Error **errp);
bool get_engine1540_lossless14(Object *obj,Error **errp);
void set_engine1540_lossless14(Object *obj,bool value,Error **errp);
bool get_engine1540_frame_pass_model(Object *obj, Error **errp);
void set_engine1540_frame_pass_model(Object *obj, bool value, Error **errp);
char *get_engine1540_frame_pass_state(Object *obj, Error **errp);
bool engine1540_control_address(NikonZ9State *s, hwaddr addr, unsigned *off, unsigned *bank);
bool engine1540_control_read(NikonZ9State *s, hwaddr addr, unsigned size, uint64_t *value);
bool engine1540_control_write(NikonZ9State *s, hwaddr addr, uint64_t value, unsigned size);
bool get_engine1540_control_model(Object *obj, Error **errp);
void set_engine1540_control_model(Object *obj, bool value, Error **errp);
char *get_engine1540_control_state(Object *obj, Error **errp);
uint64_t unknown_read(void *opaque, hwaddr addr, unsigned size);
void unknown_write(void *opaque, hwaddr addr, uint64_t value,
                          unsigned size);
extern const MemoryRegionOps unknown_ops;
void dma_irq_update(NikonZ9State *s, unsigned ch);
extern const MemoryRegionOps dma_ops;

#include "nikon-z9-pcie.h"
G_GNUC_UNUSED void nikon_z9_init(MachineState *machine);
bool get_fixtures(Object *obj, Error **errp);
bool get_multi_counter_model(Object *obj, Error **errp);
void set_multi_counter_model(Object *obj, bool value, Error **errp);
void set_fixtures(Object *obj, bool value, Error **errp);
bool get_dsp_ram_aperture_fixture(Object *obj, Error **errp);
void set_dsp_ram_aperture_fixture(Object *obj, bool value, Error **errp);
char *get_dsp_ram_aperture_state(Object *obj, Error **errp);
bool get_bus_fixture(Object *obj, Error **errp);
void set_bus_fixture(Object *obj, bool value, Error **errp);
bool get_nand_fixture(Object *obj, Error **errp);
bool get_zr_sd_empty_fixture(Object *obj, Error **errp);
void set_zr_sd_empty_fixture(Object *obj, bool value, Error **errp);
void set_nand_fixture(Object *obj, bool value, Error **errp);
bool get_nor_model(Object *obj, Error **errp);
void set_nor_model(Object *obj, bool value, Error **errp);
bool get_image_bank_model(Object *obj, Error **errp);
void set_image_bank_model(Object *obj, bool value, Error **errp);
char *get_image_bank_state(Object *obj, Error **errp);
bool get_serial_fixture(Object *obj, Error **errp);
void set_serial_fixture(Object *obj, bool value, Error **errp);
bool get_i2c_fixture(Object *obj, Error **errp);
void set_i2c_fixture(Object *obj, bool value, Error **errp);
bool get_orientation_fixture(Object *obj, Error **errp);
void set_orientation_fixture(Object *obj, bool value, Error **errp);
char *get_orientation_state(Object *obj, Error **errp);
bool get_zr_secondary_resample_model(Object *obj, Error **errp);
void set_zr_secondary_resample_model(Object *obj, bool value, Error **errp);
bool get_zr_orientation_fixture(Object *obj, Error **errp);
void set_zr_orientation_fixture(Object *obj, bool value, Error **errp);
char *get_pcie_link_diagnostic_mask(Object *obj, Error **errp);
void set_pcie_link_diagnostic_mask(Object *obj, const char *value, Error **errp);
bool get_pcie_empty_fixture(Object *obj, Error **errp);
void set_pcie_empty_fixture(Object *obj, bool value, Error **errp);
bool get_graphics_image_model(Object *obj, Error **errp);
bool get_adc_fixture(Object *obj, Error **errp);
void set_adc_fixture(Object *obj, bool value, Error **errp);
void set_graphics_image_model(Object *obj, bool value, Error **errp);
bool get_graphics_path_model(Object *obj, Error **errp);
void set_graphics_path_model(Object *obj, bool value, Error **errp);
bool get_graphics_clear_model(Object *obj, Error **errp);
void set_graphics_clear_model(Object *obj, bool value, Error **errp);
bool get_engine150c_control_model(Object *obj, Error **errp);
bool get_event1508_front_model(Object *obj, Error **errp);
bool get_event1508_front_address_model(Object *obj, Error **errp);
void set_event1508_front_address_model(Object *obj, bool value, Error **errp);
void set_event1508_front_model(Object *obj, bool value, Error **errp);
void set_engine150c_control_model(Object *obj, bool value, Error **errp);
bool get_engine150c_stop_model(Object *obj, Error **errp);
bool get_engine150c_bit6_model(Object *obj, Error **errp);
void set_engine150c_bit6_model(Object *obj, bool value, Error **errp);
bool get_zr_primary_bank1_model(Object *obj, Error **errp);
void set_zr_primary_bank1_model(Object *obj, bool value, Error **errp);
bool get_engine150c_bit2_model(Object *obj, Error **errp);
void set_engine150c_bit2_model(Object *obj, bool value, Error **errp);
bool get_stream154c_stop_model(Object *obj, Error **errp);
bool get_event1508_stop_model(Object *obj, Error **errp);
void set_event1508_stop_model(Object *obj, bool value, Error **errp);
void set_stream154c_stop_model(Object *obj, bool value, Error **errp);
void set_engine150c_stop_model(Object *obj, bool value, Error **errp);
bool get_zr_dsi_command_model(Object *obj, Error **errp);
bool get_zr_lcd_control_fixture(Object *obj, Error **errp);
void set_zr_lcd_control_fixture(Object *obj, bool value, Error **errp);
void set_zr_dsi_command_model(Object *obj, bool value, Error **errp);
bool get_engine1548_config_model(Object *obj, Error **errp);
void set_engine1548_config_model(Object *obj, bool value, Error **errp);
bool get_engine1548_control_model(Object *obj, Error **errp);
void set_engine1548_control_model(Object *obj, bool value, Error **errp);
bool get_engine1548_scanout_model(Object *obj, Error **errp);
void set_engine1548_scanout_model(Object *obj, bool value, Error **errp);
void nikon_z9_class_init(ObjectClass *oc, const void *data);
void nikon_z9_finalize(Object *obj);
extern const TypeInfo nikon_z9_type;
void nikon_z9_register_types(void);
extern const char *const z63_z9lab_refused[24];
void z63_z9lab_pcie_init(NikonZ9State *s, DeviceState *gic,
                                MemoryRegion *buffer_ext);

/*
 * The frame-boundary peer. ../z9-qemu's run loop (tools/run.py with
 * tools/z9_global1_boundary_input.py, Peer.tick) sets the 0x1508 block's
 * global1 status bit 0x80 every 33 ms of virtual time from the moment the
 * machine runs, and with auxiliary_masked the aux0 bits the firmware has
 * unmasked (aux0 mask word +0x10c, bits 0..1) -- an external frame boundary
 * standing in for the sensor's, delivered whether or not the firmware has
 * asked for anything. That is done here by a timer instead of over QMP, with
 * the same period and the same two inputs; "z63-boundary-ms=0" turns it off.
 * The period is that tool's choice, not a measured sensor timing.
 *
 * The still capture needs two more of the block's inputs at that boundary.
 * Its sensor stage 0x134 (sub_4116307C) clears flags 0x405000 of
 * 0xA04CE0DA0 and waits, up to 150 ms, for all three of them
 * (sub_4116C4EC -> sub_40D32750, flag mode 2, which the kernel's
 * sub_4017FBDC treats as AND; mode 1 is OR): 0x1000 is aux0 status bit 0
 * (ISR sub_40C29C98, event 0x41190402, sub_4115CD10) -- the input above;
 * 0x4000 is aux1's, the second bank at 0x15085400 (ISR sub_40C29D34,
 * event 0x41190404); and 0x400000 is global0 status bit 26 (the global0
 * callback sub_4115C8A4), which the firmware enables in its mask
 * (0xffe7feb7) from boot. Nothing produced the last two, so every release
 * timed out there (log 0x5070, code 0x134) and ended in camera error 0x40.
 * With event1508-aux1-model the boundary also sets the aux1 bits the
 * firmware has unmasked (+0x50c, bits 0..1); with
 * event1508-global0-bit26-model it also sets global0 bit 26 (../z9-qemu's
 * opt-in, there an injected input: "original ZR subscriber notifies
 * 400000" -- the ZR shares this body's sensor). DECLARED, both: that they
 * come with the frame boundary, every frame, is a choice; what the part
 * signals with them is not known.
 */
typedef struct Z63Z9Boundary {
    NikonZ9State *s;
    QEMUTimer *timer;
    int64_t period_ns;
    uint64_t deliveries, aux_deliveries;
    bool frame_end;                     /* z63-150c-frame-end */
    uint64_t frame_ends;
    bool path2_end;                     /* z63-150c-path2-end */
    uint64_t path2_ends;
} Z63Z9Boundary;
void z63_z9lab_150c_frame_end(Z63Z9Boundary *b);
void z63_z9lab_150c_path2_end(Z63Z9Boundary *b);
void z63_z9lab_boundary_tick(void *opaque);
void z63_z9lab_150c_started(NikonZ9State *s);
extern bool z63_z9lab_lane0_ack_on;
extern bool z63_z9lab_lv_frame_done_on;
extern bool z63_z9lab_vd_statistics_on;
extern bool z63_z9lab_miss_log_on;
void z63_z9lab_lane0_ack(NikonZ9State *s);

/*
 * z63-still-capture (off by default; for use with ../z9-qemu's capture
 * models, the D980 writer among them). A release on this image drives
 * engine 0x150c in an order ../z9-qemu's admission rules, written for the
 * Z 9, refuse:
 *
 *   - it resets the units (0x150c0014 = 0xc7ff7f, 0x150c0000/04 =
 *     0x17ff7f, 0x150c0014 = 0x4f04f; sub_40C1FD70..) while live view is
 *     still running. The model admitted that only with the source timing
 *     stopped. A reset needs no quiescence: here it is admitted live;
 *   - it then stops the live-view units (0x150c000c = 0x304f, kick 0x787d)
 *     and the direct units (0x10, 0x100 .. 0x800), now idle. Stopping an
 *     idle unit completes at once (the model's idle-stop rule, without its
 *     timing conditions);
 *   - it commits and enables the still units 0x401e (upper 2, E 4, 0x150d
 *     8, 19BC 0x10, D980 0x4000) while 19BC's direct-stop cause is still
 *     pending: this image never acknowledges that cause (it is not in its
 *     +0x200 mask). The unit may start again; its old cause keeps no claim
 *     on the new latch;
 *   - the front then asks for the still frame -- channel 0 mode 2 -> 3,
 *     source bitmap 0x200 -- with the frame timing still running, where the
 *     Z 9 had stopped it. ../z9-qemu's single-frame input
 *     (primary-d980-single-frame-model) makes its one frame there anyway
 *     once its live variant is on (primary-d980-live-single-model, which
 *     this switch sets: it was this tree's own edit until ../z9-qemu took
 *     the same capability), and the periodic D980 path stands aside for
 *     the input it owns, so the still's data is
 *     written once, at that request. Each still re-arms the writer's done
 *     status (group1 bit 26), which this image never acknowledges.
 *     With the frame, the upper unit's frame ends: +0x204 bit 6;
 *   - the capture job (0x422D0001, posted by sub_4102C770 with the units
 *     0x401e) ends only on job flag 1, which the 0x106 ISR's callback
 *     sub_40CAE2EC raises for bit 6 when the upper's +0x10 or +0x14 bit 0
 *     is set (sub_40CAD5F0 -> sub_40C1F1B0). Nothing else in the image
 *     sets them but the upper's configuration (slot +40, sub_40C1DF50),
 *     and for live view that comes from a per-mode parameter table at
 *     0x47e80000 + 0x66f0 (sub_411712C8), in resource 0x5f of SNOR_USER,
 *     which this image's SNOR_USER holds only in part: the table is zeros.
 *     The capture job's own upper configuration is empty. So the still's
 *     frame end also sets +0x14 bit 0, until the next configuration of
 *     the upper writes it again; bit 6 then ends the capture job, whose
 *     completion (0x41D0001, sub_410B05A8) is the front end's flag 0x4000;
 *   - the still's units are submitted (0x150c0060) either before or after
 *     the bounded reset, depending on task timing, and committed after it
 *     with no new submission. The model kept only units 2 and 4 across a
 *     reset (../z9-qemu's retention, observed there for those two) and
 *     refused the commit otherwise; every submitted unit now keeps its
 *     parameters;
 *   - the still's 0x1543 output instance (0x15432000) ends each capture
 *     held (0x102) and is never stopped (0x100); the next still's mode 3
 *     (0x103) found it active and was refused, which stops the machine.
 *     Held, it has stopped at its frame boundary; mode 3 re-arms it;
 *   - this image encodes alternate stills on the second JPEG core
 *     (0x15e21000, JPEG_1, INTID 122), which the model once admitted on
 *     core 0 alone. ../z9-qemu models both ports itself now, so this
 *     switch only turns its engine15e2-alternate-bank-model on: the job
 *     state stays single -- overlapping jobs are refused as before -- and
 *     belongs to the core whose start (+4 = 1) claimed it, with that
 *     core's registers and interrupt line.
 * With these, and the shutter type at "electronic shutter" (custom setting
 * d6), a release ends in DCIM/xxxNZ6_3/DSC_nnnn.JPG on the card, release
 * after release, and live view resumes.
 *
 * DECLARED: when the still frame arrives, that its frame end comes with
 * it, and that it marks a capture's frame (+0x14 bit 0) in place of the
 * missing parameter; that a reset keeps submitted parameters; that a held
 * capture instance has stopped. The edits are in import_z9lab.py (section
 * 8) and nikon-z9-d980.h.
 *
 * z63-jpeg-decode (off by default; needs engine15e2-jpeg-model and
 * engine15e2-config-model): the JPEG cores' decode mode, which playback
 * and the menus' sample pictures (Setup > monitor colour balance) use on
 * the cores that encode the stills -- mode 0x39 written by sub_40C0D4B8,
 * which the encoder's configuration model refuses. A core written a mode
 * with bit 3 belongs to the decode model until a mode without it; the
 * model decodes the stream in RAM with libjpeg and gives the handler
 * sub_40C0C774 its two stops, the header and the end. The protocol, and
 * what is DECLARED about it, is above z63_jdec_irq_update (import_z9lab.py
 * section 9, nikon-z63-jpegdec.h).
 */

Object *z63_z9lab_new(Object *owner, DeviceState *gic, uint64_t ram_size,
                      MemoryRegion *dram, MemoryRegion *buffer_ext,
                      const char *props, Error **errp);
bool z63_z9lab_read(Object *obj, hwaddr addr, unsigned size,
                    uint64_t *value);
bool z63_z9lab_write(Object *obj, hwaddr addr, uint64_t value,
                     unsigned size);
uint64_t z63_z9lab_misses(Object *obj);
extern GHashTable * z63_z9lab_missed;
void z63_z9lab_log_miss(hwaddr addr, uint64_t value, unsigned size);

#endif /* HW_ARM_NIKON_Z63_Z9LAB_INTERNAL_PUBLIC_H */
