// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


G_GNUC_UNUSED void nikon_z9_init(MachineState *machine)
{
    NikonZ9State *s = NIKON_Z9_LAB(machine);
    MemoryRegion *mem = get_system_memory();
    unsigned cpus = machine->smp.cpus;
    const unsigned num_irq = 512; /* provisioned model capacity, not measured */
    DeviceState *gic;
    SysBusDevice *gicbus;
    QList *redists;
    if (s->ccomp_gpio_model && (!s->bootstrap_fixtures ||
        object_dynamic_cast(OBJECT(s), MACHINE_TYPE_NAME("nikon-zr-lab")))) {
        error_report("ccomp-gpio-model requires fingerprinted Z9 bootstrap fixtures"); exit(1);
    }

    if (s->capture_gpio_model && !s->bootstrap_fixtures) {
        error_report("capture-gpio-model requires bootstrap fixtures");
        exit(1);
    }

    if (s->pcie_image_ram_dma_input && (!s->pcie_ram_dma_input || !s->image_bank_model)) {
        error_report("pcie-image-ram-dma-input requires work RAM aperture and allocated image banks"); exit(1);
    }
    if (s->pcie_intx_model && !s->pcie_dbi_model) {
        error_report("pcie-intx-model requires pcie-dbi-model");
        exit(1);
    }

    if (s->pcie_ram_dma_input && !s->pcie_dbi_model) {
        error_report("pcie-ram-dma-input requires pcie-dbi-model");
        exit(1);
    }

    if (s->pcie_dbi_model && (!s->bootstrap_fixtures || s->pcie_link_diagnostic_mask != 4)) {
        error_report("pcie-dbi-model requires bootstrap and explicit diagnostic port2 mask4");
        exit(1);
    }

    if (s->service_core_event_model && (cpus != 4 || !icount_enabled())) {
        error_report("service-core-event-model requires four CPUs and single-thread TCG with -icount");
        exit(1);
    }

    if (s->event1508_front_address_model && !s->bootstrap_fixtures) {
        error_report("event1508-front-address-model requires bootstrap-fixtures=on");
        exit(1);
    }
    if (s->task1500_control_model && !s->bootstrap_fixtures) {
        error_report("task1500-control-model requires bootstrap-fixtures=on");
        exit(1);
    }
    if (s->engine1543_control_model && !s->bootstrap_fixtures) {
        error_report("engine1543-control-model requires bootstrap-fixtures=on");
        exit(1);
    }
    if (s->engine151_control_model && !s->bootstrap_fixtures) {
        error_report("engine151-control-model requires bootstrap-fixtures=on");
        exit(1);
    }
    if (s->raw_pipeline_input_pair_model && !s->raw_pipeline_model) {
        error_report("raw-pipeline-input-pair-model requires raw-pipeline-model");
        exit(1);
    }
    if (s->raw_pipeline_151c_completion_model && !s->raw_pipeline_model) {
        error_report("raw-pipeline-151c-completion-model requires raw-pipeline-model");
        exit(1);
    }
    if (s->engine151_video_stream_model &&
        (!s->raw_pipeline_model || !s->engine151_control_model || !s->engine1543_video_control_model)) {
        error_report("video ISP requires RAW pipeline and original ISP/video header control");
        exit(1);
    }
    if (s->raw_pipeline_1514_completion_model && !s->raw_pipeline_model) {
        error_report("raw-pipeline-1514-completion-model requires raw-pipeline-model");
        exit(1);
    }
    if (s->raw_pipeline_model && (!s->statistics_model || !s->engine1543_control_model ||
        !s->engine151_control_model || !s->image_bank_model || !s->bootstrap_fixtures)) {
        error_report("raw-pipeline-model requires statistics RAW, image banks and151/1543 control models");
        exit(1);
    }
    if ((s->engine152_control_model || s->primary19bc_zero_results_input || s->pipeline_aux_zero_input) && !s->bootstrap_fixtures) {
        error_report("pipeline diagnostic controls require bootstrap-fixtures=on");
        exit(1);
    }

    if (s->config1524_model && !s->bootstrap_fixtures) {
        error_report("config1524-model requires bootstrap-fixtures=on");
        exit(1);
    }
    if (s->primary_metadata14c_input_valid && !s->bootstrap_fixtures) {
        error_report("primary-metadata14c-input requires bootstrap-fixtures=on");
        exit(1);
    }
    if (s->primary19d_config_model && !s->bootstrap_fixtures) {
        error_report("primary19d-config-model requires bootstrap-fixtures=on");
        exit(1);
    }
    if (s->primary19bc_config_model && !s->bootstrap_fixtures) {
        error_report("primary19bc-config-model requires bootstrap-fixtures=on");
        exit(1);
    }
    if (s->primary194_config_model && !s->bootstrap_fixtures) {
        error_report("primary194-config-model requires bootstrap-fixtures=on");
        exit(1);
    }
    if (s->primary194_submit_model && (!s->bootstrap_fixtures ||
        !s->primary194_config_model || !s->engine150c_control_model)) {
        error_report("primary194-submit-model requires bootstrap, primary194 config and engine150c control models");
        exit(1);
    }
    if (s->primary_parameter_control_model && (!s->bootstrap_fixtures ||
        !s->engine150c_control_model || !s->primary19d_submit_model ||
        !s->primary19bc_submit_model || !s->primary194_submit_model || !s->secondary150d_submit_model)) {
        error_report("primary-parameter-control-model requires bootstrap, engine150c and all four parameter submission models");
        exit(1);
    }
    if (s->primary19bc_submit_model && (!s->bootstrap_fixtures ||
        !s->primary19bc_config_model || !s->engine150c_control_model)) {
        error_report("primary19bc-submit-model requires bootstrap, primary19bc config and engine150c control models");
        exit(1);
    }
    if (s->primary19d_submit_model && (!s->bootstrap_fixtures ||
        !s->primary19d_config_model || !s->engine150c_control_model)) {
        error_report("primary19d-submit-model requires bootstrap, primary19d config and engine150c control models");
        exit(1);
    }
    if (s->engine1524_control_model &&
        (!s->config1524_model || !s->config1524_control100_input_valid)) {
        error_report("engine1524-control-model requires config1524-model and explicit control100 input");
        exit(1);
    }
    if (s->engine1524_mvd_model &&
        (!s->bootstrap_fixtures || !s->engine1524_control_model ||
         !s->config1524_model || !s->config1524_control100_input_valid ||
         !s->statistics_model || !s->raw_pipeline_model)) {
        error_report("engine1524-mvd-model requires bootstrap, RAW statistics input, RAW pipeline, and 1524 config/control models");
        exit(1);
    }
    if (s->low_service_status_valid &&
        (!s->bootstrap_fixtures || !s->low_service_ram_model)) {
        error_report("low-service-status-input requires bootstrap-fixtures and low-service-ram-model");
        exit(1);
    }
    if (s->service_controller_model &&
        (!s->bootstrap_fixtures || !s->low_service_ram_model ||
         !s->low_service_status_valid)) {
        error_report("service-controller-model requires bootstrap, low service RAM, and explicit first-stage ready status");
        exit(1);
    }
    if (s->service_controller_status_valid &&
        (!s->bootstrap_fixtures || !s->service_controller_model)) {
        error_report("service-controller-status-input requires bootstrap-fixtures and service-controller-model");
        exit(1);
    }
    if (s->service_cluster_inputs_valid &&
        (!s->bootstrap_fixtures || !s->service_controller_model)) {
        error_report("service-cluster-inputs requires bootstrap-fixtures and service-controller-model");
        exit(1);
    }

    if ((s->graphics_path_model || s->graphics_clear_model) && !s->graphics_image_model) {
        error_report("graphics path/clear models require graphics-image-model=on");
        exit(1);
    }
    if (machine->ram_size != 512 * MiB && machine->ram_size != 1024 * MiB) {
        error_report("nikon-z9-lab supports explicit 512M or 1024M work RAM");
        exit(1);
    }
    if (s->dsp_correction_init_model && !s->dsp_session_init_model) {
        error_report("dsp-correction-init-model requires explicit DSP session initialization");
        exit(1);
    }
    if (s->dsp_motion_functional_model && !s->dsp_session_init_model) {
        error_report("dsp-motion-functional-model requires explicit DSP session initialization");
        exit(1);
    }
    if (s->dsp_session_init_model &&
            (!s->dsp_boot_mailbox_model || !s->dsp_ram_aperture_fixture)) {
        error_report("dsp-session-init-model requires DSP mailbox and explicit RAM aperture");
        exit(1);
    }
    if (s->dsp_ram_aperture_fixture &&
            (!s->bootstrap_fixtures || !s->bus_window_fixture || !s->dsp_boot_mailbox_model)) {
        error_report("dsp-ram-aperture-fixture requires bootstrap, bus-window-fixture and dsp-boot-mailbox-model");
        exit(1);
    }
    if (s->bus_window_fixture) {
        if (!s->bootstrap_fixtures) {
            error_report("bus-window-fixture requires bootstrap-fixtures=on");
            exit(1);
        }
        provision_bus_windows(s);
    }
    if (s->control1380_model && (!s->bootstrap_fixtures || !s->control1380_input_valid)) {
        error_report("control1380-model requires bootstrap-fixtures and explicit control1380-busy-input");
        exit(1);
    }
    if (s->config150d_model && !s->bootstrap_fixtures) {
        error_report("config150d-model requires bootstrap-fixtures=on");
        exit(1);
    }
    if (s->secondary150d_submit_model && (!s->bootstrap_fixtures ||
        !s->config150d_model || !s->engine150c_control_model)) {
        error_report("secondary150d-submit-model requires bootstrap, config150d and engine150c control models");
        exit(1);
    }
    if (s->engine150d_control_model &&
        (!s->config150d_model || !s->engine150c_control_model)) {
        error_report("engine150d-control-model requires config150d-model and engine150c-control-model");
        exit(1);
    }
    if (s->engine150d_readback_valid && (!s->bootstrap_fixtures || !s->config150d_model)) {
        error_report("engine150d-readback-input requires bootstrap-fixtures and config150d-model");
        exit(1);
    }
    if (s->nand_fixture && !s->bootstrap_fixtures) {
        error_report("nand-fixture requires bootstrap-fixtures=on");
        exit(1);
    }
    if (s->multi_io_counter_model && !s->bootstrap_fixtures) {
        error_report("multi-io-counter-model requires bootstrap-fixtures=on");
        exit(1);
    }
    if (s->event1508_front_model && !s->bootstrap_fixtures) {
        error_report("event1508-front-model requires bootstrap-fixtures=on");
        exit(1);
    }
    if (s->event1508_aux_status_valid && !s->bootstrap_fixtures) {
        error_report("event1508-aux-status-input requires bootstrap-fixtures=on");
        exit(1);
    }
    if (s->event1508_aux1_model && !s->bootstrap_fixtures) {
        error_report("event1508-aux1-model requires bootstrap-fixtures=on");
        exit(1);
    }
    if (s->event1508_global0_bit26_model &&
        (!s->event1508_global0_model || !s->bootstrap_fixtures)) {
        error_report("event1508-global0-bit26-model requires bootstrap and global0 model");
        exit(1);
    }
    if (s->event1508_global0_bit10_model &&
        (!s->event1508_global0_model || !s->bootstrap_fixtures)) {
        error_report("event1508-global0-bit10-model requires bootstrap and global0 model");
        exit(1);
    }
    if (s->event1508_aux_model && !s->bootstrap_fixtures) {
        error_report("event1508-aux-model requires bootstrap-fixtures=on");
        exit(1);
    }
    if (s->event1508_aux_paired_boundary &&
        (!s->event1508_aux_model || !s->event1508_timing_model)) {
        error_report("event1508-aux-paired-boundary requires auxiliary and timing models");
        exit(1);
    }
    if (s->event1508_channel_model && !s->bootstrap_fixtures) {
        error_report("event1508-channel-model requires bootstrap-fixtures=on");
        exit(1);
    }
    if (s->event1508_global1_model && !s->bootstrap_fixtures) {
        error_report("event1508-global1-model requires bootstrap-fixtures=on");
        exit(1);
    }
    if (s->event1508_global0_model && !s->bootstrap_fixtures) {
        error_report("event1508-global0-model requires bootstrap-fixtures=on");
        exit(1);
    }
    if (s->event1508_global0_paired_boundary && !s->event1508_global0_model) {
        error_report("event1508-global0-paired-boundary requires event1508-global0-model");
        exit(1);
    }
    if (s->event1508_group_model && !s->bootstrap_fixtures) {
        error_report("event1508-group-model requires bootstrap-fixtures=on");
        exit(1);
    }
    if (s->event1508_command_model && !s->bootstrap_fixtures) {
        error_report("event1508-command-model requires bootstrap-fixtures=on");
        exit(1);
    }
    if (s->event1508_aux_config_model && !s->bootstrap_fixtures) {
        error_report("event1508-aux-config-model requires bootstrap-fixtures=on");
        exit(1);
    }
    if (s->event_output0_boundary_model &&
        (!s->event_front_global_end_model || !s->event1508_group_model)) {
        error_report("output0 boundary requires paired front end and group models");
        exit(1);
    }
    if (s->event_front_global_end_model &&
        (!s->event_front_boundary_model || !s->event1508_global0_model)) {
        error_report("front global end requires front boundary and global0 models");
        exit(1);
    }
    if (s->event_front_boundary_model && (!s->event1508_front_model ||
        !s->event1508_timing_model || !s->event1508_channel_model || !s->event_timing_period_ns)) {
        error_report("event1508-front-boundary-model requires front, channel and source timing models");
        exit(1);
    }
    if (s->event1508_timing_model && (!s->event1508_channel_model || !s->event1508_aux_model ||
                                    !s->event_timing_period_ns)) {
        error_report("event1508-timing-model requires channel and aux models and explicit timing period");
        exit(1);
    }
    if (s->raw_source_boundary_model && (!s->raw_pipeline_model ||
        !s->engine150c_stop_model || !s->event1508_timing_model)) {
        error_report("raw-source-boundary-model requires RAW pipeline, primary stop and source timing");
        exit(1);
    }
    if (s->event1508_stop_model && (!s->event1508_global0_model || !s->event1508_timing_model)) {
        error_report("event1508-stop-model requires primary global and timing models");
        exit(1);
    }
    if (s->engine150c_control_model && !s->bootstrap_fixtures) {
        error_report("engine150c-control-model requires bootstrap-fixtures=on");
        exit(1);
    }
    if (s->engine150c_stop_model && !s->engine150c_control_model) {
        error_report("engine150c-stop-model requires engine150c-control-model=on");
        exit(1);
    }
    if (s->engine150c_bit2_model && !s->engine150c_stop_model) {
        error_report("engine150c-bit2-model requires engine150c-stop-model=on");
        exit(1);
    }
    if (s->engine150c_bit6_model && !s->engine150c_stop_model) {
        error_report("engine150c-bit6-model requires engine150c-stop-model=on");
        exit(1);
    }
    if (s->stream154c_stop_model && !s->bootstrap_fixtures) {
        error_report("stream154c-stop-model requires bootstrap-fixtures=on");
        exit(1);
    }
    if (s->video_initial_reset_model && (!s->video_nr_reset_model || !s->video_processing_config_model)) {
        error_report("video-initial-reset-model requires explicit NR/reset and processing configuration models");
        exit(1);
    }
    if (s->video_processing_config_model && !s->video_nr_reset_model) {
        error_report("video processing configuration requires explicit NR/source/backend ownership");exit(1);
    }
    if (s->video_nr_reset_model &&
        (!s->bootstrap_fixtures || !s->video_raw_transport_model || !s->video_backend_drain_model)) {
        error_report("video NR reset requires explicit RAW/backend ownership");exit(1);
    }
    if (s->engine1543_capture_control_model &&
        (!s->bootstrap_fixtures || !s->engine1543_control_model)) {
        error_report("engine1543-capture-control-model requires bootstrap and1543 control"); exit(1);
    }
    if (s->engine153_deferred_input_model && !s->engine153_alternate_bank_model) {
        error_report("engine153 deferred input requires acknowledged alternating neutral RAW transport");exit(1);
    }
    if (s->engine153_alternate_bank_model && !s->engine153_inplace_identity_model) {
        error_report("engine153-alternate-bank-model requires the neutral in-place model");
        exit(1);
    }
    if (s->engine153_inplace_identity_model && s->engine153_frame_pass_model) {
        error_report("153 identity and speculative D8 copy are mutually exclusive"); exit(1);
    }
    if ((s->engine153_frame_pass_model || s->engine153_inplace_identity_model) &&
        (!s->engine153_config_model || !s->primary_d980_stream_model)) {
        error_report("engine153-frame-pass-model requires config and real D980 stream"); exit(1);
    }
    if (s->engine151_raw_output_model &&
        (!s->engine151_capture_pixels_model || !s->primary_d980_packed14_model)) {
        error_report("engine151-raw-output-model requires actual151 pixels and packed14 DMA"); exit(1);
    }
    if (s->engine151_average_result_model && !s->engine151_capture_pixels_model) {
        error_report("engine151-average-result-model requires actual151capture pixels"); exit(1);
    }
    if (s->engine151_capture_pixels_model &&
        (!s->engine151_control_model || !s->primary_d980_stream_model)) {
        error_report("engine151-capture-pixels-model requires151control and actual D980 stream"); exit(1);
    }
    if (s->capture_thumbnail_model && (!s->engine1542_ram_input_model || !s->capture_nv16_model)) {
        error_report("capture-thumbnail-nv16-model requires A2 input control and owned NV16 capture pipeline"); exit(1);
    }
    if (s->engine1542_ram_input_model && !s->bootstrap_fixtures) {
        error_report("engine1542-ram-input-control-model requires bootstrap fixtures"); exit(1);
    }
    if (s->capture_frame_pool_model && (!s->capture_nv16_model || !s->capture_stream_rearm_model)) {
        error_report("capture-frame-pool-model requires owned capture pipeline and receiver rearm");exit(1);
    }
    if (s->capture_stream_rearm_model && !s->capture_nv16_model) {
        error_report("capture-stream-rearm-model requires capture-nv16-pipeline-model");
        exit(1);
    }
    if (s->capture_nv16_model && (!s->raw_pipeline_model || !s->engine1543_control_model ||
        !s->engine1543_capture_control_model || !s->engine151_capture_pixels_model)) {
        error_report("capture-nv16-pipeline-model requires capture source/receiver models"); exit(1);
    }
    if (s->engine15e2_preflight_model && (!s->engine15e2_limit_disabled_model || !s->capture_thumbnail_model)) {
        error_report("engine15e2-preflight-model requires owned capture JPEG and thumbnail producers"); exit(1);
    }
    if (s->engine15e2_result474_model && !s->engine15e2_limit_disabled_model) {
        error_report("engine15e2-result474-model requires limit-disabled actual owned JPEG"); exit(1);
    }
    if (s->engine15e2_limit_disabled_model && (!s->engine15e2_jpeg_model || !s->capture_nv16_model)) {
        error_report("engine15e2-limit-disabled-model requires actual JPEG and owned NV16 capture pipeline"); exit(1);
    }
    if (s->engine15e2_deferred_input_model && !s->engine15e2_jpeg_model) {
        error_report("engine15e2-deferred-input-model requires original JPEG model"); exit(1);
    }
    if (s->engine15e2_alternate_bank_model && !s->engine15e2_jpeg_model) {
        error_report("engine15e2-alternate-bank-model requires engine15e2-jpeg-model");
        exit(1);
    }
    if (s->engine15e2_jpeg_model &&
        (!s->engine15e2_config_model || !s->engine151_capture_pixels_model)) {
        error_report("engine15e2-jpeg-model requires config and actual151 pixels"); exit(1);
    }
    if (s->engine15e2_config_model && !s->bootstrap_fixtures) {
        error_report("engine15e2-config-model requires bootstrap fixtures"); exit(1);
    }
    if (s->video_primary_input_boundary_model &&
        (!s->video_primary_boundaries_model || !s->video_raw_transport_model)) {
        error_report("independent input boundary requires owned RAW transport and primary boundaries");exit(1);
    }
    if (s->video_raw_transport_model && (!s->primary_d980_stream_model || !s->primary_d980_packed14_model ||
        !s->engine152c_stream_model || s->engine152c_stream_copy_model || !s->engine153_config_model ||
        !s->video_peripheral_control_model || !s->engine151_video_stream_model || !s->raw_pipeline_model)) {
        error_report("internal video RAW requires complete source/receiver/decoder/ISP and excludes opaque byte copy");exit(1);
    }
    if (s->engine152c_stream_model && (!s->engine152c_config_model || !s->engine152c_request_model || !s->image_bank_model)) {
        error_report("stream receiver requires original config/request and image RAM banks");exit(1);
    }
    if (s->engine152c_stream_copy_model && (!s->engine152c_stream_model || !s->event1508_timing_model)) {
        error_report("stream byte transport requires receiver and explicit source clock");exit(1);
    }
    if (s->engine152c_request_model && !s->engine152c_config_model) {
        error_report("engine152c-request-model requires engine152c-config-model"); exit(1);
    }
    if (s->primary_reset_parameter_retention_model &&
        (!s->bootstrap_fixtures || !s->primary_stopped_source_reset_model ||
         !s->engine150c_control_model || !s->primary_empty_end_model)) {
        error_report("primary-reset-parameter-retention-model requires original control, bounded stopped-source reset and empty-end model"); exit(1);
    }
    if (s->engine1540_alternate_bank_model && (!s->engine1540_frame_pass_model ||
        !s->engine1540_descriptors_model || !s->engine1540_parameters_model || !s->engine1540_control_model)) {
        error_report("engine1540-alternate-bank-model requires the complete RAW transport models");
        exit(1);
    }
    if (s->engine1540_lossless14_model && !s->engine1540_frame_pass_model) {
        error_report("F0 lossless14 requires original RAW request and actual151 output ownership");exit(1);
    }
    if (s->engine1540_frame_pass_model && (!s->engine1540_control_model || !s->engine151_raw_output_model)) {
        error_report("engine1540-frame-pass-model requires original control and actual151 RAW output"); exit(1);
    }
    if (s->engine1540_control_model && (!s->bootstrap_fixtures || !s->engine1540_parameters_model)) {
        error_report("engine1540-control-model requires bootstrap-fixtures and main parameter model"); exit(1);
    }
    if (s->engine1540_parameters_model && (!s->bootstrap_fixtures || !s->engine1540_descriptors_model)) {
        error_report("engine1540-parameters-model requires bootstrap-fixtures and descriptor model"); exit(1);
    }
    if (s->engine1540_descriptors_model && !s->bootstrap_fixtures) {
        error_report("engine1540-descriptors-model requires bootstrap-fixtures"); exit(1);
    }
    if (s->engine1544_neutral_copy_model && !s->engine1544_config_model) {
        error_report("engine1544-neutral-copy-model requires original1544 configuration"); exit(1);
    }
    if (s->engine1544_config_model && !s->bootstrap_fixtures) {
        error_report("engine1544-config-model requires bootstrap-fixtures"); exit(1);
    }
    if (s->engine152c_config_model && !s->bootstrap_fixtures) {
        error_report("engine152c-config-model requires explicit bootstrap fixtures"); exit(1);
    }
    if (s->engine153_config_model && !s->bootstrap_fixtures) {
        error_report("engine153-config-model requires bootstrap-fixtures=on"); exit(1);
    }
    if (s->engine1548_config_model && !s->bootstrap_fixtures) {
        error_report("engine1548-config-model requires bootstrap-fixtures=on");
        exit(1);
    }
    if (s->engine1548_control_model && !s->engine1548_config_model) {
        error_report("engine1548-control-model requires engine1548-config-model=on");
        exit(1);
    }
    if (s->i2c_fixture && !s->bootstrap_fixtures) {
        error_report("i2c-fixture requires bootstrap-fixtures=on");
        exit(1);
    }
    if (s->orientation_fixture && !s->i2c_fixture) {
        error_report("orientation-fixture requires i2c-fixture=on");
        exit(1);
    }
    if (s->zr_lcd_control_fixture && !s->i2c_fixture) {
        error_report("zr-lcd-control-fixture requires i2c-fixture=on");
        exit(1);
    }
    if (s->zr_secondary_resample_model && !s->graphics_image_model) {
        error_report("zr-secondary-resample-model requires graphics-image-model=on");
        exit(1);
    }
    if (s->zr_orientation_fixture && !s->i2c_fixture) {
        error_report("zr-orientation-fixture requires i2c-fixture=on");
        exit(1);
    }
    if (s->zr_primary_bank1_model &&
        !object_dynamic_cast(OBJECT(s), MACHINE_TYPE_NAME("nikon-zr-lab"))) {
        error_report("zr-primary-bank1-model requires ZR at machine creation");
        exit(1);
    }
    if (s->zr_primary_bank1_model && !s->engine150c_stop_model) {
        error_report("zr-primary-bank1-model requires engine150c-stop-model=on");
        exit(1);
    }
    s->orientation_regs[5] = 0x40; /* raw Z=1024, left-justified in 16 bits */
    if (s->pcie_link_diagnostic_mask && !s->pcie_empty_fixture) {
        error_report("pcie-link-diagnostic-mask requires the explicit PCIe status fixture");
        exit(1);
    }
    if (s->pcie_empty_fixture && !s->bootstrap_fixtures) {
        error_report("pcie-empty-fixture requires bootstrap-fixtures=on");
        exit(1);
    }
    if (s->serial_fixture && (!s->bootstrap_fixtures || !s->bus_window_fixture)) {
        error_report("serial-fixture requires bootstrap-fixtures and bus-window-fixture");
        exit(1);
    }
    if ((s->adc_fixture && !s->bootstrap_fixtures) ||
        (s->adc_input_valid && !s->adc_fixture)) {
        error_report("adc-input requires adc-fixture, which requires bootstrap-fixtures");
        exit(1);
    }

    memory_region_init_io(&s->unknown, OBJECT(s), &unknown_ops, s,
                          "z9.unmodeled", UINT64_C(1) << 40);
    memory_region_add_subregion_overlap(mem, 0, &s->unknown, -100);
    /* Original MAIN service code clears bytes at 0x08200000/0x08210000 and
     * uses 0x08210000 as a secondary-core stack/table base. This optional
     * backing window supplies RAM for those observed addresses; physical SRAM
     * topology and total capacity remain unverified. More specific captured
     * service/helper/mailbox regions below keep their existing priority. */
    if (s->low_service_ram_model) {
        memory_region_init_ram(&s->low_service_ram, NULL, "z9.low-service-ram",
                               0x20000, &error_fatal);
        memory_region_add_subregion_overlap(mem, 0x08200000,
                                            &s->low_service_ram, -1);
    }
    if (s->nor_model) {
        if (!s->bootstrap_fixtures) {
            error_report("nor-model requires bootstrap-fixtures=on");
            exit(1);
        }
        memory_region_init_rom_device_nomigrate(&s->image_ram, OBJECT(s),
            &nor_window_ops, s, "z9.main-image", 128 * MiB, &error_fatal);
        s->nor_flags = 0x80;
        s->nor_command_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, nor_command_complete, s);
        s->nor_media_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, nor_media_complete, s);
    } else {
        memory_region_init_ram(&s->image_ram, NULL, "z9.main-image",
                               128 * MiB, &error_fatal);
    }
    memory_region_add_subregion(mem, 0x40000000, &s->image_ram);
    memory_region_init_ram(&s->boot_mailbox, NULL, "z9.boot-mailbox",
                           4096, &error_fatal);
    memory_region_add_subregion(mem, 0x0821f000, &s->boot_mailbox);
    memory_region_init_ram(&s->service_sram, NULL, "z9.service-sram",
                           4096, &error_fatal);
    memory_region_add_subregion(mem, 0x08201000, &s->service_sram);
    memory_region_init_ram(&s->helper_sram, NULL, "z9.helper-sram",
                           4096, &error_fatal);
    memory_region_add_subregion(mem, 0x0821e000, &s->helper_sram);
    for (unsigned i = 0; i < ARRAY_SIZE(dsp_load_ram); i++) {
        g_autofree char *name = g_strdup_printf("z9.dsp-load-%u", i);
        memory_region_init_ram(&s->dsp_load_ram[i], NULL, name,
                               dsp_load_ram[i].bytes, &error_fatal);
        memory_region_add_subregion(mem, dsp_load_ram[i].base,
                                    &s->dsp_load_ram[i]);
    }
    memory_region_add_subregion(mem, UINT64_C(0xa00000000), machine->ram);
    if (s->image_bank_model) {
        unsigned count;
        const ImageBankRange *ranges = image_bank_layout(OBJECT(s), &count);
        for (unsigned i = 0; i < count; i++) {
            g_autofree char *name = g_strdup_printf("z9.image-bank-%u", i);
            memory_region_init_ram(&s->image_bank_ram[i], NULL, name,
                                   ranges[i].end - ranges[i].base,
                                   &error_fatal);
            memory_region_add_subregion(mem, ranges[i].base,
                                        &s->image_bank_ram[i]);
        }
    }
    memory_region_init_io(&s->boot_dma, OBJECT(s), &dma_ops, s,
                          "z9.boot-dma", 0x100);
    memory_region_add_subregion(mem, 0x155c0000, &s->boot_dma);

    for (unsigned i = 0; i < cpus; i++) {
        Object *cpu = object_new(machine->cpu_type);
        g_autofree char *name = g_strdup_printf("cpu%u", i);
        object_property_add_child(OBJECT(s), name, cpu);
        object_property_set_int(cpu, "mp-affinity", i, &error_fatal);
        object_property_set_int(cpu, "rvbar", 0x40160000, &error_fatal);
        object_property_set_bool(cpu, "start-powered-off", i != 0, &error_fatal);
        object_property_set_int(cpu, "cntfrq", 24000000, &error_fatal);
        object_property_set_link(cpu, "memory", OBJECT(mem), &error_fatal);
        object_property_set_link(cpu, "secure-memory", OBJECT(mem), &error_fatal);
        qdev_realize(DEVICE(cpu), NULL, &error_fatal);
        object_unref(cpu);
    }
    gic = qdev_new("arm-gicv3");
    qdev_prop_set_uint32(gic, "revision", 3);
    qdev_prop_set_uint32(gic, "num-cpu", cpus);
    qdev_prop_set_uint32(gic, "num-irq", num_irq);
    qdev_prop_set_bit(gic, "has-security-extensions", true);
    redists = qlist_new();
    qlist_append_int(redists, cpus);
    qdev_prop_set_array(gic, "redist-region-count", redists);
    object_property_set_link(OBJECT(gic), "sysmem", OBJECT(mem), &error_fatal);
    gicbus = SYS_BUS_DEVICE(gic);
    sysbus_realize_and_unref(gicbus, &error_fatal);
    z9_pcie_init(s, mem, gic);
    for (unsigned i = 0; i < 2; i++) {
        s->capture_gpio_irq[i] = qdev_get_gpio_in(gic, 59 + i - 32);
    }
    if (s->ccomp_gpio_model) {
        s->ccomp_gpio_irq = qdev_get_gpio_in(gic, 62 - 32);
        s->ccomp_gpio_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, ccomp_gpio_feedback, s);
    }
    sysbus_mmio_map(gicbus, 0, 0x0d000000);
    sysbus_mmio_map(gicbus, 1, 0x0d080000);
    /* Native driver registers INTID 0xe0 at 40c2f8ec; enable path
     * 4016b560 uses the ID directly. QEMU GPIO SPI index excludes 0..31.
     */
    for (unsigned ch = 0; ch < 6; ch++) {
        s->dma_irq[ch] = qdev_get_gpio_in(gic, 0x6c + ch - 32);
    }
    if (s->engine153_frame_pass_model || s->engine153_inplace_identity_model) {
        s->engine153_irq[0] = qdev_get_gpio_in(gic, 251 - 32);
        s->engine153_irq[1] = qdev_get_gpio_in(gic, 252 - 32);
    }
    if (s->engine15e2_jpeg_model) {
        /* Both originals register bank0 on INTID121 (Z940c0c470, ZR40e0caf0 prefix). */
        for (unsigned b = 0; b < 2; b++) {
            s->jpeg_ports[b].irq = qdev_get_gpio_in(gic, 121 + b - 32);
        }
    }
    s->clock_irq = qdev_get_gpio_in(gic, 0xe0 - 32);
    s->adc_irq = qdev_get_gpio_in(gic, 0xde - 32);
    for (unsigned ch = 0; ch < 10; ch++) {
        Z9MultiCounter *c = &s->multi_counter[ch];
        c->owner = s;
        c->channel = ch;
        s->multi_counter_irq[ch] = qdev_get_gpio_in(gic, 0x9b + ch - 32);
        c->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, multi_counter_expire, c);
    }
    /* 40c1f644 registers 106 through the same original OS path as ADC. */
    s->engine150c_irq = qdev_get_gpio_in(gic, 0x106 - 32);
    /* Original40c1345c registers INTID 0x134 for the IMPMVD ISR. */
    if (s->engine1524_mvd_model) {
        s->engine1524_irq = qdev_get_gpio_in(gic, ENGINE1524_INTID - 32);
    }
    /* Original40c0a8e8 registers these two source objects independently. */
    s->engine1518[0].irq = qdev_get_gpio_in(gic, 0xf9 - 32);
    s->engine1518[2].irq = qdev_get_gpio_in(gic, 0xf8 - 32);
    /* Original40c0d454: ID1cf/1d0 register INTID10d/10e. */
    /* Both original initializers register1540 INTID0x131. Logical device
     * manager identifiers181(Z9)/182(ZR) are separate from GIC INTID. */
    for (unsigned bank = 0; bank < 2; bank++) {
        s->raw_transport[bank].frame_irq = qdev_get_gpio_in(gic, 0x130 + bank - 32);
    }
    /* Original1544 initializers independently register INTIDfd on both
     * samples; logical manager IDs182/183 are not interrupt numbers. */
    s->engine1544_copy_irq = qdev_get_gpio_in(gic, 0xfd - 32);
    if (s->video_raw_transport_model) {
        s->video_raw_decoder_irq=qdev_get_gpio_in(gic,0x10c-32);
        s->video_raw_timer=timer_new_ns(QEMU_CLOCK_VIRTUAL,video_raw_tick,s);
        timer_mod(s->video_raw_timer,qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL)+33333333);
    }
    if (s->engine152c_stream_model) {
        /* Both original Z9/ZR factory bodies register INTID10b. */
        s->engine152c_stream_irq=qdev_get_gpio_in(gic,0x10b-32);
    }
    if (s->engine152c_stream_copy_model) {
        s->engine152c_stream_timer=timer_new_ns(QEMU_CLOCK_VIRTUAL,engine152c_stream_tick,s);
        timer_mod(s->engine152c_stream_timer,qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL)+33333333);
    }
    dsp_boot_init(s, gic);
    s->wave5_realized = true;
    if (s->wave5_model && s->wave5_irq_number) {
        if (s->wave5_irq_number < 32 || s->wave5_irq_number >= 512) {
            error_report("explicit Wave5 virtual SPI outside GIC range"); exit(1);
        }
        s->wave5->irq = qdev_get_gpio_in(gic, s->wave5_irq_number - 32);
    }
    s->engine151_irq[0] = qdev_get_gpio_in(gic, 0x10d - 32);
    s->engine151_irq[1] = qdev_get_gpio_in(gic, 0x10e - 32);
    if (s->zr_primary_bank1_model) {
        s->zr_primary_bank1_irq = qdev_get_gpio_in(gic, 0x107 - 32);
    }
    if (s->primary_empty_end_model) {
        if (!s->engine150c_control_model || !s->engine150c_stop_model) {
            error_report("primary-empty-end-model requires primary control/stop models");
            exit(1);
        }
        s->primary_empty_end_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, primary_empty_end_tick, s);
    }
    if (s->statistics_model) {
        if (!s->config150d_model || !s->engine150d_control_model ||
            !s->engine150c_stop_model || !s->engine150c_control_model) {
            error_report("statistics-model requires config150d, engine150d control and primary control/stop models");
            exit(1);
        }
        statistics_load(s);
    } else if (s->statistics_raw_path && *s->statistics_raw_path) {
        error_report("statistics-raw requires statistics-model=on");
        exit(1);
    }
    s->engine1548_irq = qdev_get_gpio_in(gic, 0x64 - 32);
    s->engine1542_irq = qdev_get_gpio_in(gic, 0x6a - 32);
    if (s->primary_capture_direct_stop_model &&
        (!s->primary_d980_single_model || !s->primary_d980_channel_boundary_model ||
         !s->engine150c_stop_model)) {
        error_report("primary-capture-direct-stop-model requires single frame, channel boundary and primary stop models");
        exit(1);
    }
    if (s->primary_d980_channel_boundary_model &&
        (!s->primary_d980_single_model || !s->event1508_channel_model)) {
        error_report("primary-d980-channel-boundary-model requires single frame and channel models");
        exit(1);
    }
    if (s->primary_d980_live_single_model &&
        (!s->primary_d980_single_model || !s->primary_d980_prepared_start_model)) {
        error_report("primary-d980-live-single-model requires single frame and prepared start models");
        exit(1);
    }
    if (s->primary_d980_prepared_start_model && !s->primary_d980_single_model) {
        error_report("primary-d980-prepared-start-model requires single frame model");
        exit(1);
    }
    if (s->primary_d980_source_notify_model &&
        (!s->primary_d980_single_model || !s->raw_source_boundary_model)) {
        error_report("primary-d980-source-notify-model requires single frame and source boundary models");
        exit(1);
    }
    if (s->primary_d980_single_model) {
        if (!s->primary_d980_stream_model || !s->event1508_front_model) {
            error_report("primary-d980-single-frame-model requires D980 stream and front configuration models");
            exit(1);
        }
        s->primary_d980_single_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, primary_d980_single_tick, s);
    }
    if (s->primary_reset_idle_stop_model && !s->primary_stopped_source_reset_model) {
        error_report("primary-reset-idle-stop-model requires stopped-source reset model");
        exit(1);
    }
    if (s->primary_d980_stream_model &&
        (!s->primary_d980_model || !s->raw_pipeline_model || !s->engine150c_stop_model ||
         !s->event1508_timing_model || !s->event1508_channel_model || !s->event1508_aux_model)) {
        error_report("primary-d980-stream-model requires D980 config, RAW, primary stop and source timing/aux/channel models");
        exit(1);
    }
    if (s->primary20_empty_reset_model && !s->bootstrap_fixtures) {
        error_report("primary20-empty-reset-model requires explicit bootstrap fixtures"); exit(1);
    }
    if (s->primary_d980_packed14_model && !s->primary_d980_stream_model) {
        error_report("primary-d980-packed14-model requires actual D980 stream"); exit(1);
    }
    if (s->primary_d980_model && (!s->bootstrap_fixtures || !s->engine150c_control_model)) {
        error_report("primary-d980-config-model requires bootstrap and primary control");
        exit(1);
    }
    if (s->primary_preview_reset_model && !s->primary_stopped_source_reset_model) {
        error_report("primary-preview-reset-model requires stopped-source reset model");
        exit(1);
    }
    if (s->primary_stopped_source_reset_model &&
        (!s->raw_pipeline_model || !s->primary_parameter_control_model ||
         !s->statistics_model || !s->primary_empty_end_model ||
         !s->event1508_timing_model || !s->event1508_channel_model ||
         !s->event1508_aux_model || !s->raw_source_boundary_model)) {
        error_report("primary-stopped-source-reset-model requires RAW, primary parameter, statistics, empty-end, source timing/aux/channel and boundary models");
        exit(1);
    }
    if (s->raw_pipeline_model) {
        s->raw_pipeline_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, raw_pipeline_tick, s);
        timer_mod(s->raw_pipeline_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 33333333);
    }
    s->engine1548_scanout_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, engine1548_scanout_tick, s);
    if (s->engine1548_scanout_model) {
        if (!s->bootstrap_fixtures || !s->engine1548_config_model || !s->engine1548_control_model) {
            error_report("engine1548-scanout-model requires bootstrap, config and control models");
            exit(1);
        }
        s->engine1548_console = graphic_console_init(NULL, 0, &engine1548_console_ops, s);
        qemu_console_resize(s->engine1548_console, 1, 1);
    }
    s->event_aux0_irq = qdev_get_gpio_in(gic, 0x102 - 32);
    s->event_aux1_irq = qdev_get_gpio_in(gic, 0x104 - 32);
    s->event_channel_irq = qdev_get_gpio_in(gic, 0xfe - 32);
    s->event_global1_irq = qdev_get_gpio_in(gic, 0x101 - 32);
    s->event_global0_irq = qdev_get_gpio_in(gic, 0xff - 32);
    s->event_timing_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, event_timing_expire, s);
    s->event_front_boundary_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, event_front_boundary_expire, s);
    s->event_secondary_timing_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, event_secondary_timing_expire, s);
    s->nand_irq = qdev_get_gpio_in(gic, 0x89 - 32);
    for (unsigned ch = 0; ch < 11; ch++) {
        /* Original descriptors a02808780 + ch*0x68, IRQ at +0x10/+0x14. */
        s->serial_irq[ch] = qdev_get_gpio_in(gic, 0xd3 + ch - 32);
    }
    for (unsigned ch = 0; ch < 4; ch++) {
        s->i2c_irq[ch] = qdev_get_gpio_in(gic, 0xa9 + ch - 32);
        s->i2c[ch][8] = 0x2ff;
    }
    for (unsigned ch = 0; ch < 24; ch++) {
        s->peripheral24_irq[ch] = qdev_get_gpio_in(gic, 0xb5 + ch - 32);
    }
    if (s->nand_fixture) {
        s->nand_pages = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);
        nand_reset(s);
        fprintf(stderr, "Z9_FIXTURE NAND geometry: 2048+64 bytes/page, 64 pages/block, 2048 blocks; no camera flash contents\n");
    }
    for (unsigned ch = 0; ch < 8; ch++) {
        unsigned intid = ch < 4 ? 0x22 + ch : 0x7d + ch - 4;
        s->general_dma_irq[ch] = qdev_get_gpio_in(gic, intid - 32);
    }
    /* Linux's cpu@3 uses 0x0d0e0000 = GICR base + 3 * 0x20000. */
    for (unsigned i = 0; i < cpus; i++) {
        DeviceState *cpu = DEVICE(qemu_get_cpu(i));
        unsigned ppi = num_irq - 32 + i * 32;
        static const int timer_irq[] = { 30, 27, 26, 29, 28, 20, 19 };
        for (unsigned j = 0; j < ARRAY_SIZE(timer_irq); j++) {
            qdev_connect_gpio_out(cpu, j, qdev_get_gpio_in(gic, ppi + timer_irq[j]));
        }
        qdev_connect_gpio_out_named(cpu, "gicv3-maintenance-interrupt", 0,
                                    qdev_get_gpio_in(gic, ppi + 25));
        qdev_connect_gpio_out_named(cpu, "pmu-interrupt", 0,
                                    qdev_get_gpio_in(gic, ppi + 23));
        sysbus_connect_irq(gicbus, i, qdev_get_gpio_in(cpu, ARM_CPU_IRQ));
        sysbus_connect_irq(gicbus, i + cpus, qdev_get_gpio_in(cpu, ARM_CPU_FIQ));
        sysbus_connect_irq(gicbus, i + 2 * cpus, qdev_get_gpio_in(cpu, ARM_CPU_VIRQ));
        sysbus_connect_irq(gicbus, i + 3 * cpus, qdev_get_gpio_in(cpu, ARM_CPU_VFIQ));
    }
    if (!machine->kernel_filename ||
        load_image_targphys(machine->kernel_filename, 0x40160000,
                            128 * MiB - 0x160000, &error_fatal) < 0) {
        error_report("nikon-z9-lab requires the verified eg1990 payload via -kernel");
        exit(1);
    }
}


bool get_fixtures(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->bootstrap_fixtures;
}


bool get_multi_counter_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->multi_io_counter_model;
}


void set_multi_counter_model(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->multi_io_counter_model = value;
}


void set_fixtures(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->bootstrap_fixtures = value;
}


bool get_dsp_ram_aperture_fixture(Object *obj, Error **errp)
{ return NIKON_Z9_LAB(obj)->dsp_ram_aperture_fixture; }

void set_dsp_ram_aperture_fixture(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "DSP RAM aperture is immutable after realization"); return;
    }
    s->dsp_ram_aperture_fixture = value;
}

char *get_dsp_ram_aperture_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"enabled\":%s,\"work_ram_bytes\":%" PRIu64
        ",\"physical_bootloader_mapping_verified\":false,\"dsp_arithmetic_executed\":false}",
        s->dsp_ram_aperture_fixture ? "true" : "false", s->ram_size);
}


bool get_bus_fixture(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->bus_window_fixture;
}


void set_bus_fixture(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->bus_window_fixture = value;
}


bool get_nand_fixture(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->nand_fixture;
}


bool get_zr_sd_empty_fixture(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->zr_sd_empty_fixture;
}


void set_zr_sd_empty_fixture(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (!object_dynamic_cast(obj, MACHINE_TYPE_NAME("nikon-zr-lab")) ||
        s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "zr-sd-empty-fixture requires ZR at machine creation");
        return;
    }
    s->zr_sd_empty_fixture = value;
}


void set_nand_fixture(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->nand_fixture = value;
}


bool get_nor_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->nor_model;
}


void set_nor_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "nor-model must be chosen at machine creation");
        return;
    }
    s->nor_model = value;
}


bool get_image_bank_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->image_bank_model;
}


void set_image_bank_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "image-bank-model must be chosen at machine creation");
        return;
    }
    s->image_bank_model = value;
}


char *get_image_bank_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    GString *text = g_string_new(NULL);
    g_string_append_printf(text, "{\"enabled\":%s,\"software_extents_only\":true,\"ranges\":[",
                           s->image_bank_model ? "true" : "false");
    unsigned count;
    const ImageBankRange *ranges = image_bank_layout(obj, &count);
    for (unsigned i = 0; i < count; i++) {
        g_string_append_printf(text, "%s{\"base\":\"0x%" PRIx64 "\",\"end\":\"0x%" PRIx64 "\"}",
                               i ? "," : "", ranges[i].base,
                               ranges[i].end);
    }
    g_string_append(text, "]}");
    return g_string_free(text, false);
}


bool get_serial_fixture(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->serial_fixture;
}


void set_serial_fixture(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->serial_fixture = value;
}


bool get_i2c_fixture(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->i2c_fixture;
}


void set_i2c_fixture(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->i2c_fixture = value;
}


bool get_orientation_fixture(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->orientation_fixture;
}


void set_orientation_fixture(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->orientation_fixture = value;
}


char *get_orientation_state(Object *obj, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    return g_strdup_printf("{\"fixture\":%s,\"monitors\":%u,\"writes\":%u,"
                           "\"reads\":%u,\"pointer\":%u,\"control_2a\":%u,"
                           "\"sample_hex\":\"000000004000\"}",
                           s->orientation_fixture ? "true" : "false",
                           s->orientation_monitors, s->orientation_writes,
                           s->orientation_reads, s->orientation_pointer,
                           s->orientation_regs[0x2a]);
}


bool get_zr_secondary_resample_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->zr_secondary_resample_model;
}


void set_zr_secondary_resample_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (!object_dynamic_cast(obj, MACHINE_TYPE_NAME("nikon-zr-lab")) ||
        s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "zr-secondary-resample-model requires ZR at machine creation");
        return;
    }
    s->zr_secondary_resample_model = value;
}


bool get_zr_orientation_fixture(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->zr_orientation_fixture;
}


void set_zr_orientation_fixture(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (!object_dynamic_cast(obj, MACHINE_TYPE_NAME("nikon-zr-lab")) ||
        s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "zr-orientation-fixture requires ZR at machine creation");
        return;
    }
    s->zr_orientation_fixture = value;
}


char *get_pcie_link_diagnostic_mask(Object *obj, Error **errp)
{
    return g_strdup_printf("%u", NIKON_Z9_LAB(obj)->pcie_link_diagnostic_mask);
}


void set_pcie_link_diagnostic_mask(Object *obj, const char *value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    uint64_t mask;
    if (s->image_ram.ram || s->image_ram.rom_device || !value || !*value ||
        strlen(value) > 2 || (value[0] == '0' && value[1]) ||
        strspn(value, "0123456789") != strlen(value) ||
        qemu_strtou64(value, NULL, 10, &mask) || mask > 15) {
        error_setg(errp, "pcie-link-diagnostic-mask requires pre-realization canonical decimal 0..15");
        return;
    }
    s->pcie_link_diagnostic_mask = mask;
}


bool get_pcie_empty_fixture(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->pcie_empty_fixture;
}


void set_pcie_empty_fixture(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->pcie_empty_fixture = value;
}


bool get_graphics_image_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->graphics_image_model;
}


bool get_adc_fixture(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->adc_fixture;
}


void set_adc_fixture(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->adc_fixture = value;
}


void set_graphics_image_model(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->graphics_image_model = value;
}


bool get_graphics_path_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->graphics_path_model;
}


void set_graphics_path_model(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->graphics_path_model = value;
}


bool get_graphics_clear_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->graphics_clear_model;
}


void set_graphics_clear_model(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->graphics_clear_model = value;
}


bool get_engine150c_control_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->engine150c_control_model;
}


bool get_event1508_front_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->event1508_front_model;
}


bool get_event1508_front_address_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->event1508_front_address_model;
}


void set_event1508_front_address_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "event1508-front-address-model is immutable after creation");
        return;
    }
    s->event1508_front_address_model = value;
}


void set_event1508_front_model(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->event1508_front_model = value;
}


void set_engine150c_control_model(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->engine150c_control_model = value;
}


bool get_engine150c_stop_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->engine150c_stop_model;
}


bool get_engine150c_bit6_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->engine150c_bit6_model;
}


void set_engine150c_bit6_model(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->engine150c_bit6_model = value;
}


bool get_zr_primary_bank1_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->zr_primary_bank1_model;
}


void set_zr_primary_bank1_model(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->zr_primary_bank1_model = value;
}


bool get_engine150c_bit2_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->engine150c_bit2_model;
}


void set_engine150c_bit2_model(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->engine150c_bit2_model = value;
}


bool get_stream154c_stop_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->stream154c_stop_model;
}


bool get_event1508_stop_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->event1508_stop_model;
}


void set_event1508_stop_model(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->event1508_stop_model = value;
}


void set_stream154c_stop_model(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->stream154c_stop_model = value;
}


void set_engine150c_stop_model(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->engine150c_stop_model = value;
}


bool get_zr_dsi_command_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->zr_dsi_command_model;
}


bool get_zr_lcd_control_fixture(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->zr_lcd_control_fixture;
}


void set_zr_lcd_control_fixture(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (!object_dynamic_cast(obj, MACHINE_TYPE_NAME("nikon-zr-lab")) ||
        s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "zr-lcd-control-fixture requires ZR at machine creation");
        return;
    }
    s->zr_lcd_control_fixture = value;
}


void set_zr_dsi_command_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (!object_dynamic_cast(obj, MACHINE_TYPE_NAME("nikon-zr-lab")) ||
        s->image_ram.ram || s->image_ram.rom_device) {
        error_setg(errp, "zr-dsi-command-model requires ZR at machine creation");
        return;
    }
    s->zr_dsi_command_model = value;
}


bool get_engine1548_config_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->engine1548_config_model;
}


void set_engine1548_config_model(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->engine1548_config_model = value;
}


bool get_engine1548_control_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->engine1548_control_model;
}


void set_engine1548_control_model(Object *obj, bool value, Error **errp)
{
    NIKON_Z9_LAB(obj)->engine1548_control_model = value;
}


bool get_engine1548_scanout_model(Object *obj, Error **errp)
{
    return NIKON_Z9_LAB(obj)->engine1548_scanout_model;
}


void set_engine1548_scanout_model(Object *obj, bool value, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    if (value && s->engine1548_scanout_timer && !s->engine1548_console) {
        error_setg(errp, "initialize engine1548-scanout-model at machine creation");
        return;
    }
    s->engine1548_scanout_model = value;
    engine1548_scanout_update(s);
}


void nikon_z9_class_init(ObjectClass *oc, const void *data)
{
    object_class_property_add_str(oc, "runtime-clock-state", get_runtime_clock_state, NULL);
    object_class_property_add_bool(oc, "service-core-event-model", get_service_core_event_model, set_service_core_event_model);
    object_class_property_add_bool(oc, "bootstrap-fixtures", get_fixtures, set_fixtures);
    object_class_property_add_bool(oc, "image-bank-model", get_image_bank_model, set_image_bank_model);
    object_class_property_add_str(oc, "image-bank-state", get_image_bank_state, NULL);
    object_class_property_add_bool(oc, "multi-io-counter-model", get_multi_counter_model, set_multi_counter_model);
    object_class_property_add_str(oc, "multi-io-counter-state", get_multi_counter_state, NULL);
    object_class_property_add_bool(oc, "bus-window-fixture", get_bus_fixture, set_bus_fixture);
    object_class_property_add_bool(oc, "dsp-ram-aperture-fixture", get_dsp_ram_aperture_fixture, set_dsp_ram_aperture_fixture);
    object_class_property_add_str(oc, "dsp-ram-aperture-state", get_dsp_ram_aperture_state, NULL);
    object_class_property_add_bool(oc, "control1380-model", get_control1380_model, set_control1380_model);
    object_class_property_add_str(oc, "control1380-busy-input", NULL, set_control1380_busy_input);
    object_class_property_add_str(oc, "control1380-state", get_control1380_state, NULL);
    object_class_property_add_bool(oc, "config150d-model", get_config150d_model, set_config150d_model);
    object_class_property_add_str(oc, "config150d-state", get_config150d_state, NULL);
    object_class_property_add_bool(oc, "secondary150d-submit-model", get_secondary150d_submit_model, set_secondary150d_submit_model);
    object_class_property_add_str(oc, "secondary150d-submit-state", get_secondary150d_submit_state, NULL);
    object_class_property_add_bool(oc, "engine150d-control-model", get_engine150d_control_model, set_engine150d_control_model);
    object_class_property_add_str(oc, "config150d-latched", get_config150d_latched, NULL);
    object_class_property_add_str(oc, "engine150d-readback-input", NULL, set_engine150d_readback_input);
    object_class_property_add_str(oc, "engine150d-readback-state", get_engine150d_readback_state, NULL);
    object_class_property_add_bool(oc, "nand-fixture", get_nand_fixture, set_nand_fixture);
    object_class_property_add_bool(oc, "zr-sd-empty-fixture", get_zr_sd_empty_fixture, set_zr_sd_empty_fixture);
    object_class_property_add_bool(oc, "zr-dsi-command-model", get_zr_dsi_command_model, set_zr_dsi_command_model);
    object_class_property_add_str(oc, "zr-dsi-state", get_zr_dsi_state, NULL);
    object_class_property_add_bool(oc, "zr-lcd-control-fixture", get_zr_lcd_control_fixture, set_zr_lcd_control_fixture);
    object_class_property_add_str(oc, "zr-lcd-control-state", get_zr_lcd_control_state, NULL);
    object_class_property_add_bool(oc, "nor-model", get_nor_model, set_nor_model);
    object_class_property_add_str(oc, "nor-state", get_nor_state, NULL);
    object_class_property_add_bool(oc, "serial-fixture", get_serial_fixture, set_serial_fixture);
    object_class_property_add_bool(oc, "i2c-fixture", get_i2c_fixture, set_i2c_fixture);
    object_class_property_add_bool(oc, "orientation-fixture", get_orientation_fixture, set_orientation_fixture);
    object_class_property_add_str(oc, "orientation-state", get_orientation_state, NULL);
    object_class_property_add_bool(oc, "zr-orientation-fixture", get_zr_orientation_fixture, set_zr_orientation_fixture);
    object_class_property_add_str(oc, "zr-orientation-state", get_zr_orientation_state, NULL);
    object_class_property_add_str(oc, "zr-orientation-input", get_zr_orientation_input, set_zr_orientation_input);
    object_class_property_add_bool(oc, "zr-secondary-resample-model", get_zr_secondary_resample_model, set_zr_secondary_resample_model);
    object_class_property_add_str(oc, "zr-secondary-state", get_zr_secondary_state, NULL);
    object_class_property_add_bool(oc, "pcie-empty-fixture", get_pcie_empty_fixture, set_pcie_empty_fixture);
    object_class_property_add_str(oc, "pcie-link-diagnostic-mask", get_pcie_link_diagnostic_mask, set_pcie_link_diagnostic_mask);
    object_class_property_add_bool(oc, "pcie-dbi-model", get_pcie_dbi_model, set_pcie_dbi_model);
    object_class_property_add_str(oc, "pcie-dbi-state", get_pcie_dbi_state, NULL);
    object_class_property_add_bool(oc, "pcie-ram-dma-input", get_pcie_ram_dma_input, set_pcie_ram_dma_input);
    object_class_property_add_bool(oc, "pcie-image-ram-dma-input", get_pcie_image_ram_dma_input, set_pcie_image_ram_dma_input);
    object_class_property_add_bool(oc, "pcie-intx-model", get_pcie_intx_model, set_pcie_intx_model);
    object_class_property_add_bool(oc, "capture-gpio-model", get_capture_gpio_model, set_capture_gpio_model);
    object_class_property_add_str(oc, "capture-gpio-input", NULL, set_capture_gpio_input);
    object_class_property_add_str(oc, "capture-gpio-state", get_capture_gpio_state, NULL);
    object_class_property_add_bool(oc, "ccomp-gpio-model", get_ccomp_gpio_model, set_ccomp_gpio_model);
    object_class_property_add_str(oc, "ccomp-gpio-state", get_ccomp_gpio_state, NULL);
    object_class_property_add_bool(oc, "graphics-image-model", get_graphics_image_model, set_graphics_image_model);
    object_class_property_add_bool(oc, "graphics-path-model", get_graphics_path_model, set_graphics_path_model);
    object_class_property_add_bool(oc, "graphics-clear-model", get_graphics_clear_model, set_graphics_clear_model);
    object_class_property_add_bool(oc, "engine150c-control-model", get_engine150c_control_model, set_engine150c_control_model);
    object_class_property_add_bool(oc, "event1508-front-model", get_event1508_front_model, set_event1508_front_model);
    object_class_property_add_bool(oc, "event1508-front-address-model", get_event1508_front_address_model, set_event1508_front_address_model);
    object_class_property_add_str(oc, "event1508-front-state", get_event1508_front_state, NULL);
    object_class_property_add_bool(oc, "event1508-aux-model", get_event1508_aux_model, set_event1508_aux_model);
    object_class_property_add_bool(oc, "event1508-aux-paired-boundary", get_event1508_aux_paired_boundary, set_event1508_aux_paired_boundary);
    object_class_property_add_str(oc, "event1508-aux0-input", NULL, set_event_aux0_input);
    object_class_property_add_str(oc, "event1508-aux0-state", get_event_aux0_state, NULL);
    object_class_property_add_bool(oc, "event1508-aux1-model", get_event1508_aux1_model, set_event1508_aux1_model);
    object_class_property_add_str(oc, "event1508-aux1-input", NULL, set_event_aux1_input);
    object_class_property_add_str(oc, "event1508-aux1-state", get_event_aux1_state, NULL);
    object_class_property_add_str(oc, "event1508-aux-status-input", NULL, set_event_aux_status_input);
    object_class_property_add_str(oc, "event1508-aux-status-state", get_event_aux_status_state, NULL);
    object_class_property_add_bool(oc, "event1508-channel-model", get_event1508_channel_model, set_event1508_channel_model);
    object_class_property_add_str(oc, "event1508-channel-input", NULL, set_event_channel_input);
    object_class_property_add_str(oc, "event1508-channel-state", get_event_channel_state, NULL);
    object_class_property_add_bool(oc, "event1508-global1-model", get_event1508_global1_model, set_event1508_global1_model);
    object_class_property_add_str(oc, "event1508-global1-input", NULL, set_event_global1_input);
    object_class_property_add_str(oc, "event1508-global1-state", get_event_global1_state, NULL);
    object_class_property_add_bool(oc, "event1508-global0-model", get_event1508_global0_model, set_event1508_global0_model);
    object_class_property_add_bool(oc, "event1508-global0-bit26-model", get_event1508_global0_bit26_model, set_event1508_global0_bit26_model);
    object_class_property_add_bool(oc, "event1508-global0-bit10-model", get_event1508_global0_bit10_model, set_event1508_global0_bit10_model);
    object_class_property_add_str(oc, "event1508-global0-bit10-input", NULL, set_event_global0_bit10_input);
    object_class_property_add_str(oc, "event1508-global0-input", NULL, set_event_global0_input);
    object_class_property_add_str(oc, "event1508-global0-state", get_event_global0_state, NULL);
    object_class_property_add_bool(oc, "event1508-global0-paired-boundary", get_event1508_global0_paired_boundary, set_event1508_global0_paired_boundary);
    object_class_property_add_bool(oc, "event1508-group-model", get_event1508_group_model, set_event1508_group_model);
    object_class_property_add_str(oc, "event1508-group-state", get_event1508_group_state, NULL);
    object_class_property_add_str(oc, "setup1524-state", get_setup1524_state, NULL);
    object_class_property_add_bool(oc, "config1524-model", get_config1524_model, set_config1524_model);
    object_class_property_add_str(oc, "config1524-state", get_config1524_state, NULL);
    object_class_property_add_str(oc, "config1524-control100-input", NULL, set_config1524_control100_input);
    object_class_property_add_bool(oc, "engine1524-control-model", get_engine1524_control_model, set_engine1524_control_model);
    object_class_property_add_bool(oc, "engine1524-mvd-model", get_engine1524_mvd_model, set_engine1524_mvd_model);
    object_class_property_add_bool(oc, "low-service-ram-model", get_low_service_ram_model, set_low_service_ram_model);
    object_class_property_add_str(oc, "low-service-status-input", NULL, set_low_service_status_input);
    object_class_property_add_str(oc, "low-service-status-state", get_low_service_status_state, NULL);
    object_class_property_add_bool(oc, "service-controller-model", get_service_controller_model, set_service_controller_model);
    object_class_property_add_str(oc, "service-controller-status-input", NULL, set_service_controller_status_input);
    object_class_property_add_str(oc, "service-controller-state", get_service_controller_state, NULL);
    object_class_property_add_str(oc, "service-cluster-inputs", NULL, set_service_cluster_inputs);
    object_class_property_add_str(oc, "service-cluster-state", get_service_cluster_state, NULL);
    object_class_property_add_str(oc, "engine1524-state", get_engine1524_state, NULL);
    object_class_property_add_bool(oc, "event1508-command-model", get_event1508_command_model, set_event1508_command_model);
    object_class_property_add_str(oc, "event1508-command-state", get_event1508_command_state, NULL);
    object_class_property_add_bool(oc, "event1508-aux-config-model", get_event1508_aux_config_model, set_event1508_aux_config_model);
    object_class_property_add_str(oc, "event1508-aux-config-state", get_event1508_aux_config_state, NULL);
    object_class_property_add_bool(oc, "event1508-timing-model", get_event1508_timing_model, set_event1508_timing_model);
    object_class_property_add_bool(oc, "event1508-output0-boundary-model", get_event_output0_boundary_model, set_event_output0_boundary_model);
    object_class_property_add_bool(oc, "event1508-front-global-end-model", get_event_front_global_end_model, set_event_front_global_end_model);
    object_class_property_add_bool(oc, "event1508-front-boundary-model", get_event_front_boundary_model, set_event_front_boundary_model);
    object_class_property_add_str(oc, "event1508-front-boundary-state", get_event_front_boundary_state, NULL);
    object_class_property_add_bool(oc, "event1508-secondary-timing-model", get_event_secondary_timing_model, set_event_secondary_timing_model);
    object_class_property_add_str(oc, "event1508-secondary-timing-state", get_event_secondary_timing_state, NULL);
    object_class_property_add_bool(oc, "event1508-stop-model", get_event1508_stop_model, set_event1508_stop_model);
    object_class_property_add_str(oc, "event1508-timing-period-ns", NULL, set_event_timing_period);
    object_class_property_add_bool(oc, "engine150c-stop-model", get_engine150c_stop_model, set_engine150c_stop_model);
    object_class_property_add_bool(oc, "statistics-model", get_statistics_model, set_statistics_model);
    object_class_property_add_bool(oc, "primary-empty-end-model", get_primary_empty_end_model, set_primary_empty_end_model);
    object_class_property_add_str(oc, "primary-empty-end-state", get_primary_empty_end_state, NULL);
    object_class_property_add_bool(oc, "primary-preview-reset-model", get_primary_preview_reset_model, set_primary_preview_reset_model);
    object_class_property_add_str(oc, "primary-preview-reset-state", get_primary_preview_reset_state, NULL);
    object_class_property_add_bool(oc, "primary-stopped-source-reset-model", get_primary_stopped_source_reset_model, set_primary_stopped_source_reset_model);
    object_class_property_add_bool(oc, "primary-d980-config-model", get_primary_d980_model, set_primary_d980_model);
    object_class_property_add_bool(oc, "primary-d980-stream-model", get_primary_d980_stream_model, set_primary_d980_stream_model);
    object_class_property_add_bool(oc, "primary-d980-packed14-model", get_primary_d980_packed14_model, set_primary_d980_packed14_model);
    object_class_property_add_bool(oc, "primary20-empty-reset-model", get_primary20_empty_reset_model, set_primary20_empty_reset_model);
    object_class_property_add_str(oc, "primary20-reset-state", get_primary20_reset_state, NULL);
    object_class_property_add_str(oc, "primary-routing-reset-state", get_primary_routing_reset_state, NULL);
    object_class_property_add_str(oc, "yuvcmp-empty-reset-state", get_yuvcmp_empty_reset_state, NULL);
    object_class_property_add_bool(oc, "yuvcmp-config-model", get_yuvcmp_config_model, set_yuvcmp_config_model);
    object_class_property_add_str(oc, "yuvcmp-config-state", get_yuvcmp_config_state, NULL);
    object_class_property_add_bool(oc, "yuvcmp-channels-model", get_yuvcmp_channels_model, set_yuvcmp_channels_model);
    object_class_property_add_bool(oc, "primary-d980-single-frame-model", get_primary_d980_single_model, set_primary_d980_single_model);
    object_class_property_add_str(oc, "primary-d980-single-frame-state", get_primary_d980_single_state, NULL);
    object_class_property_add_bool(oc, "primary-d980-source-notify-model", get_primary_d980_source_notify_model, set_primary_d980_source_notify_model);
    object_class_property_add_str(oc, "primary-d980-source-notify-state", get_primary_d980_source_notify_state, NULL);
    object_class_property_add_bool(oc, "primary-d980-live-single-model", get_primary_d980_live_single_model, set_primary_d980_live_single_model);
    object_class_property_add_bool(oc, "primary-d980-prepared-start-model", get_primary_d980_prepared_start_model, set_primary_d980_prepared_start_model);
    object_class_property_add_str(oc, "primary-d980-prepared-start-state", get_primary_d980_prepared_start_state, NULL);
    object_class_property_add_bool(oc, "primary-d980-channel-boundary-model", get_primary_d980_channel_boundary_model, set_primary_d980_channel_boundary_model);
    object_class_property_add_str(oc, "primary-d980-channel-boundary-state", get_primary_d980_channel_boundary_state, NULL);
    object_class_property_add_bool(oc, "engine15e2-config-model", get_engine15e2_config_model, set_engine15e2_config_model);
    object_class_property_add_str(oc, "engine15e2-config-state", get_engine15e2_config_state, NULL);
    object_class_property_add_bool(oc, "engine15e2-jpeg-model", get_engine15e2_jpeg_model, set_engine15e2_jpeg_model);
    object_class_property_add_bool(oc, "engine15e2-alternate-bank-model", get_engine15e2_alternate_bank_model, set_engine15e2_alternate_bank_model);
    object_class_property_add_str(oc, "engine15e2-alternate-bank-state", get_engine15e2_alternate_bank_state, NULL);
    object_class_property_add_str(oc, "engine15e2-jpeg-state", get_engine15e2_jpeg_state, NULL);
    object_class_property_add_bool(oc, "engine15e2-preflight-model", get_engine15e2_preflight_model, set_engine15e2_preflight_model);
    object_class_property_add_str(oc, "engine15e2-preflight-state", get_engine15e2_preflight_state, NULL);
    object_class_property_add_bool(oc, "engine15e2-result474-model", get_engine15e2_result474_model, set_engine15e2_result474_model);
    object_class_property_add_bool(oc, "engine15e2-limit-disabled-model", get_engine15e2_limit_disabled_model, set_engine15e2_limit_disabled_model);
    object_class_property_add_str(oc, "engine15e2-limit-disabled-state", get_engine15e2_limit_disabled_state, NULL);
    object_class_property_add_bool(oc, "engine15e2-deferred-input-model", get_engine15e2_deferred_input_model, set_engine15e2_deferred_input_model);
    object_class_property_add_str(oc, "engine15e2-deferred-input-state", get_engine15e2_deferred_input_state, NULL);
    object_class_property_add_bool(oc, "engine152c-config-model", get_engine152c_config_model, set_engine152c_config_model);
    object_class_property_add_bool(oc, "engine152c-request-model", get_engine152c_request_model, set_engine152c_request_model);
    object_class_property_add_str(oc, "engine152c-request-state", get_engine152c_request_state, NULL);
    object_class_property_add_str(oc, "engine152c-config-state", get_engine152c_config_state, NULL);
    object_class_property_add_bool(oc,"engine152c-stream-receiver-model",get_engine152c_stream_model,set_engine152c_stream_model);
    object_class_property_add_bool(oc,"engine152c-stream-copy-model",get_engine152c_stream_copy_model,set_engine152c_stream_copy_model);
    object_class_property_add_str(oc,"engine152c-stream-receiver-state",get_engine152c_stream_state,NULL);
    object_class_property_add_bool(oc,"video-raw-transport-model",get_video_raw_transport_model,set_video_raw_transport_model);
    object_class_property_add_bool(oc,"video-raw-he-codec-model",get_video_raw_he_codec_model,set_video_raw_he_codec_model);
    object_class_property_add_str(oc,"video-raw-transport-state",get_video_raw_transport_state,NULL);
    object_class_property_add_bool(oc,"video-raw-queued-input-model",get_video_raw_queued_input_model,set_video_raw_queued_input_model);
    object_class_property_add_bool(oc,"video-forced-stop-model",get_video_forced_stop_model,set_video_forced_stop_model);
    object_class_property_add_str(oc,"video-forced-stop-state",get_video_forced_stop_state,NULL);
    object_class_property_add_bool(oc,"video-backend-drain-model",get_video_backend_drain_model,set_video_backend_drain_model);
    object_class_property_add_str(oc,"video-backend-drain-state",get_video_backend_drain_state,NULL);
    object_class_property_add_bool(oc,"backend-program-epoch-model",get_backend_program_epoch_model,set_backend_program_epoch_model);
    object_class_property_add_str(oc,"backend-program-epoch-state",get_backend_program_epoch_state,NULL);
    object_class_property_add_bool(oc,"video-nr-reset-model",get_video_nr_reset_model,set_video_nr_reset_model);
    object_class_property_add_bool(oc,"video-initial-reset-model",get_video_initial_reset_model,set_video_initial_reset_model);
    object_class_property_add_str(oc,"video-initial-reset-state",get_video_initial_reset_state,NULL);
    object_class_property_add_str(oc,"video-nr-reset-state",get_video_nr_reset_state,NULL);
    object_class_property_add_bool(oc, "wave5-vpu-model", get_wave5_model, set_wave5_model);
    object_class_property_add_bool(oc, "wave5-lossless", get_wave5_lossless, set_wave5_lossless);
    object_class_property_add_bool(oc, "dsp-boot-mailbox-model", get_dsp_boot_mailbox_model, set_dsp_boot_mailbox_model);
    object_class_property_add_str(oc, "dsp-boot-mailbox-state", get_dsp_boot_mailbox_state, NULL);
    object_class_property_add_bool(oc, "dsp-session-init-model", get_dsp_session_init_model, set_dsp_session_init_model);
    object_class_property_add_bool(oc, "dsp-motion-functional-model", get_dsp_motion_functional_model, set_dsp_motion_functional_model);
    object_class_property_add_str(oc, "dsp-motion-state", get_dsp_motion_state, NULL);
    object_class_property_add_bool(oc, "dsp-correction-init-model", get_dsp_correction_init_model, set_dsp_correction_init_model);
    object_class_property_add_str(oc, "dsp-correction-state", get_dsp_correction_state, NULL);
    object_class_property_add_bool(oc, "wave5-host-codec-diagnostic", get_wave5_diagnostic, set_wave5_diagnostic);
    object_class_property_add_str(oc, "wave5-vpu-state", get_wave5_state, NULL);
    object_class_property_add_str(oc, "wave5-irq", get_wave5_irq, set_wave5_irq);
    object_class_property_add_bool(oc,"video-processing-config-model",get_video_processing_config_model,set_video_processing_config_model);
    object_class_property_add_str(oc,"video-processing-config-state",get_video_processing_config_state,NULL);
    object_class_property_add_bool(oc,"task1500-global-pulse-model",get_task1500_global_pulse_model,set_task1500_global_pulse_model);
    object_class_property_add_str(oc,"task1500-global-pulse-state",get_task1500_global_pulse_state,NULL);
    object_class_property_add_bool(oc, "engine1544-config-model", get_engine1544_config_model, set_engine1544_config_model);
    object_class_property_add_str(oc, "engine1544-config-state", get_engine1544_config_state, NULL);
    object_class_property_add_bool(oc, "engine1544-neutral-copy-model", get_engine1544_neutral_copy_model, set_engine1544_neutral_copy_model);
    object_class_property_add_str(oc, "engine1544-neutral-copy-state", get_engine1544_neutral_copy_state, NULL);
    object_class_property_add_bool(oc, "engine1540-descriptors-model", get_engine1540_descriptors_model, set_engine1540_descriptors_model);
    object_class_property_add_str(oc, "engine1540-descriptors-state", get_engine1540_descriptors_state, NULL);
    object_class_property_add_bool(oc, "engine1540-parameters-model", get_engine1540_parameters_model, set_engine1540_parameters_model);
    object_class_property_add_str(oc, "engine1540-parameters-state", get_engine1540_parameters_state, NULL);
    object_class_property_add_bool(oc, "engine1540-control-model", get_engine1540_control_model, set_engine1540_control_model);
    object_class_property_add_str(oc, "engine1540-control-state", get_engine1540_control_state, NULL);
    object_class_property_add_bool(oc, "engine1540-frame-pass-model", get_engine1540_frame_pass_model, set_engine1540_frame_pass_model);
    object_class_property_add_bool(oc,"engine1540-lossless14-model",get_engine1540_lossless14,set_engine1540_lossless14);
    object_class_property_add_bool(oc, "engine1540-alternate-bank-model", get_engine1540_alternate_bank_model, set_engine1540_alternate_bank_model);
    object_class_property_add_str(oc, "engine1540-alternate-bank-state", get_engine1540_alternate_bank_state, NULL);
    object_class_property_add_str(oc, "engine1540-frame-pass-state", get_engine1540_frame_pass_state, NULL);
    object_class_property_add_str(oc, "engine1540-conversion-state", get_engine1540_conversion_state, NULL);
    object_class_property_add_str(oc, "engine1540-reencode-state", get_engine1540_reencode_state, NULL);
    object_class_property_add_bool(oc, "engine153-config-model", get_engine153_config_model, set_engine153_config_model);
    object_class_property_add_str(oc, "engine153-config-state", get_engine153_config_state, NULL);
    object_class_property_add_str(oc, "engine1530-config-state", get_engine1530_config_state, NULL);
    object_class_property_add_bool(oc,"video-peripheral-control-model",get_video_peripheral_control_model,set_video_peripheral_control_model);
    object_class_property_add_str(oc,"video-peripheral-control-state",get_video_peripheral_control_state,NULL);
    object_class_property_add_bool(oc,"engine153-deferred-input-model",get_engine153_deferred_input,set_engine153_deferred_input);
    object_class_property_add_str(oc,"engine153-deferred-input-state",get_engine153_deferred_state,NULL);
    object_class_property_add_str(oc,"engine151-capture-wait-state",get_engine151_capture_wait_state,NULL);
    object_class_property_add_str(oc,"engine1540-wait-state",get_engine1540_wait_state,NULL);
    object_class_property_add_bool(oc, "engine153-frame-pass-model", get_engine153_frame_pass_model, set_engine153_frame_pass_model);
    object_class_property_add_str(oc, "engine153-frame-pass-state", get_engine153_frame_pass_state, NULL);
    object_class_property_add_bool(oc, "engine153-alternate-bank-model",
        get_engine153_alternate_bank_model, set_engine153_alternate_bank_model);
    object_class_property_add_str(oc, "engine153-alternate-bank-state",
        get_engine153_alternate_bank_state, NULL);
    object_class_property_add_bool(oc, "engine153-inplace-identity-model", get_engine153_inplace_identity_model, set_engine153_inplace_identity_model);
    object_class_property_add_str(oc, "engine153-inplace-identity-state", get_engine153_inplace_identity_state, NULL);
    object_class_property_add_bool(oc, "primary-capture-direct-stop-model", get_primary_capture_direct_stop_model, set_primary_capture_direct_stop_model);
    object_class_property_add_str(oc, "primary-capture-direct-stop-state", get_primary_capture_direct_stop_state, NULL);
    object_class_property_add_str(oc, "primary-d980-state", get_primary_d980_state, NULL);
    object_class_property_add_bool(oc, "primary-reset-idle-stop-model", get_primary_reset_idle_stop_model, set_primary_reset_idle_stop_model);
    object_class_property_add_str(oc, "primary-reset-state", get_primary_reset_state, NULL);
    object_class_property_add_bool(oc,"primary-reset-queued-start-model",get_primary_reset_queued_start_model,set_primary_reset_queued_start_model);
    object_class_property_add_str(oc,"primary-reset-queued-start-state",get_primary_reset_queued_start_state,NULL);
    object_class_property_add_bool(oc, "primary-reset-parameter-retention-model", get_primary_reset_parameter_retention_model, set_primary_reset_parameter_retention_model);
    object_class_property_add_str(oc, "primary-reset-parameter-retention-state", get_primary_reset_parameter_retention_state, NULL);
    object_class_property_add_str(oc, "primary-metadata14c-input", NULL, set_primary_metadata14c_input);
    object_class_property_add_str(oc, "primary-metadata14c-state", get_primary_metadata14c_state, NULL);
    object_class_property_add_bool(oc, "primary19d-config-model", get_primary19d_config_model, set_primary19d_config_model);
    object_class_property_add_str(oc, "primary19d-config-state", get_primary19d_config_state, NULL);
    object_class_property_add_bool(oc, "primary19d-submit-model", get_primary19d_submit_model, set_primary19d_submit_model);
    object_class_property_add_str(oc, "primary19d-submit-state", get_primary19d_submit_state, NULL);
    object_class_property_add_bool(oc, "primary19bc-config-model", get_primary19bc_config_model, set_primary19bc_config_model);
    object_class_property_add_str(oc, "primary19bc-config-state", get_primary19bc_config_state, NULL);
    object_class_property_add_bool(oc, "primary19bc-submit-model", get_primary19bc_submit_model, set_primary19bc_submit_model);
    object_class_property_add_str(oc, "primary19bc-submit-state", get_primary19bc_submit_state, NULL);
    object_class_property_add_bool(oc, "primary194-config-model", get_primary194_config_model, set_primary194_config_model);
    object_class_property_add_str(oc, "primary194-config-state", get_primary194_config_state, NULL);
    object_class_property_add_bool(oc, "primary194-submit-model", get_primary194_submit_model, set_primary194_submit_model);
    object_class_property_add_str(oc, "primary194-submit-state", get_primary194_submit_state, NULL);
    object_class_property_add_bool(oc, "primary-parameter-control-model", get_primary_parameter_control_model, set_primary_parameter_control_model);
    object_class_property_add_str(oc, "primary-parameter-control-state", get_primary_parameter_control_state, NULL);
    object_class_property_add_str(oc, "statistics-raw", get_statistics_raw, set_statistics_raw);
    object_class_property_add_str(oc, "statistics-state", get_statistics_state, NULL);
    object_class_property_add_bool(oc, "zr-primary-bank1-model", get_zr_primary_bank1_model, set_zr_primary_bank1_model);
    object_class_property_add_str(oc, "zr-primary-bank1-input", NULL, set_zr_primary_bank1_input);
    object_class_property_add_str(oc, "zr-primary-bank1-state", get_zr_primary_bank1_state, NULL);
    object_class_property_add_bool(oc, "engine150c-bit2-model", get_engine150c_bit2_model, set_engine150c_bit2_model);
    object_class_property_add_str(oc, "engine150c-bit2-input", NULL, set_engine150c_bit2_input);
    object_class_property_add_bool(oc, "engine150c-bit6-model", get_engine150c_bit6_model, set_engine150c_bit6_model);
    object_class_property_add_str(oc, "engine150c-bit6-input", NULL, set_engine150c_bit6_input);
    object_class_property_add_str(oc, "engine150c-state", get_engine150c_state, NULL);
    object_class_property_add_bool(oc, "task1500-control-model", get_task1500_control_model, set_task1500_control_model);
    object_class_property_add_str(oc, "task1500-control-state", get_task1500_control_state, NULL);
    object_class_property_add_str(oc, "engine1518-state", get_engine1518_state, NULL);
    object_class_property_add_str(oc, "engine152-state", get_engine152_state, NULL);
    object_class_property_add_bool(oc, "engine152-control-model", get_engine152_control_model, set_engine152_control_model);
    object_class_property_add_bool(oc, "primary19bc-zero-results-input", get_primary19bc_zero_results_input, set_primary19bc_zero_results_input);
    object_class_property_add_str(oc, "primary19bc-result-state", get_primary19bc_result_state, NULL);
    object_class_property_add_bool(oc, "pipeline-aux-zero-input", get_pipeline_aux_zero_input, set_pipeline_aux_zero_input);
    object_class_property_add_str(oc, "engine151-state", get_engine151_state, NULL);
    object_class_property_add_bool(oc, "engine151-control-model", get_engine151_control_model, set_engine151_control_model);
    object_class_property_add_str(oc, "engine151-control-state", get_engine151_control_state, NULL);
    object_class_property_add_bool(oc, "engine151-capture-pixels-model", get_engine151_capture_pixels_model, set_engine151_capture_pixels_model);
    object_class_property_add_bool(oc,"engine151-video-stream-model",get_engine151_video_stream_model,set_engine151_video_stream_model);
    object_class_property_add_bool(oc,"video-yuv-output-events-model",get_video_yuv_output_events_model,set_video_yuv_output_events_model);
    object_class_property_add_bool(oc,"video-source-end-model",get_video_source_end_model,set_video_source_end_model);
    object_class_property_add_bool(oc,"video-secondary-isp-model",get_video_secondary_isp_model,set_video_secondary_isp_model);
    object_class_property_add_str(oc,"video-secondary-isp-state",get_video_secondary_isp_state,NULL);
    object_class_property_add_bool(oc,"video-secondary-sensor-model",get_video_secondary_sensor_model,set_video_secondary_sensor_model);
    object_class_property_add_bool(oc,"video-secondary-parallel-model",get_video_secondary_parallel_model,set_video_secondary_parallel_model);
    object_class_property_add_bool(oc,"video-source-ram-model",get_video_source_ram_model,set_video_source_ram_model);
    object_class_property_add_str(oc,"video-source-ram-state",get_video_source_ram_state,NULL);
    object_class_property_add_bool(oc,"video-main-output-model",get_video_main_model,set_video_main_model);
    object_class_property_add_str(oc,"video-main-output-state",get_video_main_state,NULL);
    object_class_property_add_bool(oc,"event1508-programmed-clock-model",get_event_programmed_clock_model,set_event_programmed_clock_model);
    object_class_property_add_str(oc,"event1508-programmed-clock-state",get_event_programmed_clock_state,NULL);
    object_class_property_add_str(oc,"video-secondary-sensor-state",get_video_secondary_sensor_state,NULL);
    object_class_property_add_bool(oc,"video-secondary-source-end-model",get_video_secondary_source_end_model,set_video_secondary_source_end_model);
    object_class_property_add_bool(oc,"video-receiver-before-supplier-model",get_video_receiver_before_supplier_model,set_video_receiver_before_supplier_model);
    object_class_property_add_bool(oc,"video-primary-boundaries-model",get_video_primary_boundaries_model,set_video_primary_boundaries_model);
    object_class_property_add_str(oc,"video-primary-boundaries-state",get_video_primary_boundaries_state,NULL);
    object_class_property_add_bool(oc,"video-primary-input-boundary-model",get_video_primary_input_boundary_model,set_video_primary_input_boundary_model);
    object_class_property_add_bool(oc,"video-raw-packet-ring-model",get_video_raw_packet_ring_model,set_video_raw_packet_ring_model);
    object_class_property_add_bool(oc,"video-raw-receiver-banks-model",get_video_raw_receiver_banks_model,set_video_raw_receiver_banks_model);
    object_class_property_add_str(oc,"video-raw-packet-ring-state",get_video_raw_packet_ring_state,NULL);

    object_class_property_add_bool(oc,"engine151-active-program-model",get_engine151_active_program_model,set_engine151_active_program_model);
    object_class_property_add_str(oc,"engine151-active-program-state",get_engine151_active_program_state,NULL);
    object_class_property_add_str(oc,"video-secondary-source-end-state",get_video_secondary_source_end_state,NULL);
    object_class_property_add_str(oc,"video-source-end-state",get_video_source_end_state,NULL);
    object_class_property_add_str(oc,"video-yuv-output-state",get_video_yuv_output_state,NULL);
    object_class_property_add_str(oc, "engine151-capture-pixels-state", get_engine151_capture_pixels_state, NULL);
    object_class_property_add_bool(oc, "engine151-raw-output-model", get_engine151_raw_output_model, set_engine151_raw_output_model);
    object_class_property_add_str(oc, "engine151-raw-output-state", get_engine151_raw_output_state, NULL);
    object_class_property_add_bool(oc, "engine151-average-result-model", get_engine151_average_result_model, set_engine151_average_result_model);
    object_class_property_add_str(oc, "engine151-average-result-state", get_engine151_average_result_state, NULL);
    object_class_property_add_str(oc, "engine1542-state", get_engine1542_state, NULL);
    object_class_property_add_bool(oc, "engine1542-ram-input-control-model", get_engine1542_ram_input_model, set_engine1542_ram_input_model);
    object_class_property_add_str(oc, "engine1542-ram-input-control-state", get_engine1542_ram_input_state, NULL);
    object_class_property_add_bool(oc, "capture-thumbnail-nv16-model", get_capture_thumbnail_model, set_capture_thumbnail_model);
    object_class_property_add_bool(oc,"video-preview-ram-model",get_video_preview_model,set_video_preview_model);
    object_class_property_add_str(oc,"video-preview-ram-state",get_video_preview_state,NULL);
    object_class_property_add_str(oc, "capture-thumbnail-nv16-state", get_capture_thumbnail_state, NULL);
    object_class_property_add_bool(oc, "capture-nv16-pipeline-model", get_capture_nv16_model, set_capture_nv16_model);
    object_class_property_add_str(oc, "capture-nv16-pipeline-state", get_capture_nv16_state, NULL);
    object_class_property_add_bool(oc,"capture-frame-pool-model",get_capture_frame_pool,set_capture_frame_pool);
    object_class_property_add_str(oc,"capture-frame-pool-state",get_capture_frame_pool_state,NULL);
    object_class_property_add_bool(oc, "raw-pipeline-model", get_raw_pipeline_model, set_raw_pipeline_model);
    object_class_property_add_str(oc, "raw-pipeline-state", get_raw_pipeline_state, NULL);
    object_class_property_add_bool(oc, "raw-pipeline-1514-completion-model",
        get_raw_pipeline_1514_completion_model, set_raw_pipeline_1514_completion_model);
    object_class_property_add_str(oc, "raw-pipeline-1514-completion-state",
        get_raw_pipeline_1514_completion_state, NULL);
    object_class_property_add_bool(oc, "raw-pipeline-151c-completion-model",
        get_raw_pipeline_151c_completion_model, set_raw_pipeline_151c_completion_model);
    object_class_property_add_str(oc, "raw-pipeline-151c-completion-state",
        get_raw_pipeline_151c_completion_state, NULL);
    object_class_property_add_bool(oc, "raw-pipeline-input-pair-model",
        get_raw_pipeline_input_pair_model, set_raw_pipeline_input_pair_model);
    object_class_property_add_str(oc, "raw-pipeline-input-pair-state",
        get_raw_pipeline_input_pair_state, NULL);
    object_class_property_add_bool(oc, "raw-source-boundary-model", get_raw_source_boundary_model, set_raw_source_boundary_model);
    object_class_property_add_str(oc, "raw-source-boundary-state", get_raw_source_boundary_state, NULL);
    object_class_property_add_bool(oc, "capture-stream-rearm-model", get_capture_stream_rearm_model, set_capture_stream_rearm_model);
    object_class_property_add_str(oc, "capture-stream-rearm-state", get_capture_stream_rearm_state, NULL);
    object_class_property_add_bool(oc, "engine1543-control-model", get_engine1543_control_model, set_engine1543_control_model);
    object_class_property_add_str(oc, "engine1543-control-state", get_engine1543_control_state, NULL);
    object_class_property_add_bool(oc, "engine1543-capture-control-model", get_engine1543_capture_control_model, set_engine1543_capture_control_model);
    object_class_property_add_bool(oc,"engine1543-video-control-model",get_engine1543_video_control_model,set_engine1543_video_control_model);
    object_class_property_add_bool(oc,"engine1543-retained-start-model",get_engine1543_retained_start_model,set_engine1543_retained_start_model);
    object_class_property_add_bool(oc, "stream154c-stop-model", get_stream154c_stop_model, set_stream154c_stop_model);
    object_class_property_add_str(oc, "stream154c-state", get_stream154c_state, NULL);
    object_class_property_add_bool(oc, "engine1548-config-model", get_engine1548_config_model, set_engine1548_config_model);
    object_class_property_add_bool(oc, "engine1548-control-model", get_engine1548_control_model, set_engine1548_control_model);
    object_class_property_add_str(oc, "engine1548-state", get_engine1548_state, NULL);
    object_class_property_add_str(oc, "engine1548-source-state", get_engine1548_source_state, NULL);
    object_class_property_add_bool(oc, "engine1548-scanout-model", get_engine1548_scanout_model, set_engine1548_scanout_model);
    object_class_property_add_str(oc, "engine1548-scanout-state", get_engine1548_scanout_state, NULL);
    object_class_property_add_bool(oc, "adc-fixture", get_adc_fixture, set_adc_fixture);
    object_class_property_add_str(oc, "adc-input", NULL, set_adc_input);
    object_class_property_add_str(oc, "adc-state", get_adc_state, NULL);
    object_class_property_add_str(oc, "serial-clock", NULL, set_serial_clock);
    object_class_property_add_str(oc, "serial-last-tx", get_serial_last_tx, NULL);
    object_class_property_add_str(oc, "serial-state", get_serial_state, NULL);
    object_class_property_add_str(oc, "serial-write-clock-peer", NULL, set_serial_write_peer);
    object_class_property_add_str(oc, "serial-write-clock-state", get_serial_write_peer_state, NULL);
    object_class_property_add_str(oc, "serial8-write-clock-peer", NULL, set_serial8_write_peer);
    object_class_property_add_str(oc, "serial8-write-clock-state", get_serial8_write_peer_state, NULL);
    object_class_property_add_bool(oc,"serial-audio-register-retention",get_audio_register_retention,set_audio_register_retention);
    object_class_property_add_str(oc,"serial-audio-register-state",get_audio_register_state,NULL);
    object_class_property_add_bool(oc,"serial5-audio-config-model",get_serial5_audio_config_model,set_serial5_audio_config_model);
    object_class_property_add_str(oc,"serial5-audio-config-state",get_serial5_audio_config_state,NULL);
    object_class_property_add_bool(oc,"serial5-audio-idle-drain-model",get_serial5_audio_idle_drain_model,set_serial5_audio_idle_drain_model);
    object_class_property_add_str(oc,"serial5-audio-idle-drain-state",get_serial5_audio_idle_drain_state,NULL);
    object_class_property_add_str(oc,"serial5-audio-sample-input",NULL,set_serial5_audio_sample_input);
    object_class_property_add_str(oc,"serial5-audio-sample-state",get_serial5_audio_sample_state,NULL);
    object_class_property_add_str(oc,"serial5-pcm-input",NULL,set_serial5_pcm_input);
    object_class_property_add_str(oc,"serial5-pcm-state",get_serial5_pcm_state,NULL);
    object_class_property_add_str(oc, "graphics-state", get_graphics_state, NULL);
};


void nikon_z9_finalize(Object *obj)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    g_clear_pointer(&s->nand_pages, g_hash_table_unref);
    g_clear_pointer(&s->serial_last_tx, g_free);
    if (s->serial_write_peer_timer) { timer_free(s->serial_write_peer_timer); }
    if (s->audio_register_map) { g_hash_table_destroy(s->audio_register_map); }
    if (s->serial_write_peer_source_hash) { g_checksum_free(s->serial_write_peer_source_hash); }
    if (s->serial_write_peer_wire_hash) { g_checksum_free(s->serial_write_peer_wire_hash); }
    g_free(s->statistics_raw_path);
    nikon_raw_pixels_free(s->raw_pixels);
    g_free(s->primary_d980_cache);
    g_free(s->video_raw_packet_extra);
    if (s->primary_d980_single_timer) { timer_free(s->primary_d980_single_timer); }
    if (s->raw_pipeline_timer) {
        timer_free(s->raw_pipeline_timer);
    }
    for (unsigned i = 0; i < 3; i++) {
        g_free(s->raw_pipeline_cache[i]);
    }
    if (s->video_main) {
        g_free(s->video_main->cache);
        for (unsigned p=0;p<2;p++) { g_free(s->video_main->packed_packet[p]); }
        g_free(s->video_main);
    }
    if (s->primary_empty_end_timer) {
        timer_free(s->primary_empty_end_timer);
    }
    g_free(s->statistics_raw_sha256);
    g_free(s->engine1524_input_sha256);
    g_free(s->engine1524_previous_luma);
    if (s->statistics_timer) {
        timer_free(s->statistics_timer);
    }
    if (s->nor_command_timer) {
        timer_free(s->nor_command_timer);
        timer_free(s->nor_media_timer);
    }
    if (s->event_timing_timer) {
        timer_free(s->event_timing_timer);
    }
    if (s->event_front_boundary_timer) {
        timer_free(s->event_front_boundary_timer);
    }
    if (s->event_secondary_timing_timer) {
        timer_free(s->event_secondary_timing_timer);
    }
}


const TypeInfo nikon_z9_type = {
    .name = TYPE_NIKON_Z9_LAB,
    .parent = TYPE_OBJECT,
    .instance_size = sizeof(NikonZ9State),
    .instance_finalize = nikon_z9_finalize,
    .class_init = nikon_z9_class_init,
};


void nikon_z9_register_types(void)
{
    type_register_static(&nikon_z9_type);
}

type_init(nikon_z9_register_types)


/* ------------------------------------------------------------------ */
/* Nikon Z 6III attachment (appended by z63-tools/import_z9lab.py).    */
/* ------------------------------------------------------------------ */

/*
 * Everything above is ../z9-qemu's board. This replaces its machine init for
 * use inside nikon-z63, which owns the CPUs, the GIC, RAM and every mapping:
 * here there is only the object, its switches, and the capture interrupts
 * and timers, on the board's GIC. The INTIDs are the Z 9 model's; each was
 * checked against this image's own interrupt-name table
 * (hw/arm/nikon-z63-spi.h) and none is driven by anything else on the board:
 *
 *   0x106 PPC_0   engine150c          0xf9/0xf8 FRECT/FRECT_LV  engine1518
 *   0x10d MIPU    engine151[0]        0x10e MIPU_LV  engine151[1]
 *   0x6a  RSZ     engine1542 (RAW pipeline output)
 *   0xfe/0xff/0x101/0x102/0x104 SIF_0/1/3/4/6  the 0x1508 event block
 *   0x134 MVD     engine1524 MVD
 *   0x9b..0xa4 TIMER_0..9  the multi-IO timer block (multi-io-counter-model)
 *   0x107 PPC_1   engine150c's second status bank (zr-primary-bank1-model)
 *
 * Switches the Z 9 profile has that belong to blocks this board models
 * itself are refused: the display (engine1548-*), graphics, NOR, NAND,
 * serial, I2C, ADC, bus windows, the low service RAM/controller,
 * the 0x13807d00 control block (nikon-z63.c's 0x138xxxxx window), and the
 * CPU-patch event model.
 */
const char *const z63_z9lab_refused[] = {
    "service-core-event-model", "nor-model", "nand-fixture",
    "serial-fixture", "i2c-fixture", "bus-window-fixture",
    "pcie-empty-fixture", "pcie-image-ram-dma-input",
    "adc-fixture", "adc-input",
    "graphics-image-model", "graphics-path-model", "graphics-clear-model",
    "engine1548-config-model", "engine1548-control-model",
    "engine1548-scanout-model", "orientation-fixture",
    "low-service-ram-model",
    "low-service-status-input", "service-controller-model",
    "service-controller-status-input", "service-cluster-inputs",
    "control1380-model", "control1380-busy-input",
};


/*
 * The CFexpress slot: PCIe port 2. This image's PCIe is ../z9-qemu's: four
 * DesignWare root ports with DBI windows at 0x1a000000 + 0x400000 * n,
 * unrolled iATU at DBI + 0x300000 (nikon-z63-usb.h, "two things that are
 * not part of this complex"), link wrappers at 0x17b00000/0x17b80000, and
 * the CFexpress card on port 2 -- its detect is index 2 * 2 + 13 of the
 * EXS offset table, +0x044 (sub_4028C1CC) -- the port ../z9-qemu's adapter
 * models: DBI 0x1a800000, its CPU aperture 0x600000000, the port's
 * legacy-interrupt wrapper and INTID 0x95 (EXS_PCIE10_PCIE_MISC, SPI 117,
 * in this image's interrupt-name table). z9_pcie_init puts QEMU's
 * DesignWare host behind those windows; an NVMe device on its bus
 * (-device nvme,bus=dw-pcie,addr=0) is the card.
 *
 * DMA. The adapter shows the device the board's DRAM at 0xa00000000
 * (pcie-ram-dma-input, through z63_dram) and, where ../z9-qemu aliases its
 * two image-bank RAM objects, this board has one BUFFER_EXT region at
 * 0x840000000; it is aliased here instead (pcie-image-ram-dma-input is
 * refused). DECLARED, as there: inbound addresses are identity.
 */
void z63_z9lab_pcie_init(NikonZ9State *s, DeviceState *gic,
                                MemoryRegion *buffer_ext)
{
    DesignwarePCIEHost *host;
    MemoryRegion *alias;

    z9_pcie_init(s, get_system_memory(), gic);
    host = DESIGNWARE_PCIE_HOST(s->pcie_dbi_host);
    if (buffer_ext) {
        alias = g_new0(MemoryRegion, 1);
        memory_region_init_alias(alias, OBJECT(s), "z63.pcie-buffer-ext",
                                 buffer_ext, 0,
                                 memory_region_size(buffer_ext));
        memory_region_add_subregion_overlap(&host->pci.address_space_root,
                                            UINT64_C(0x840000000), alias, -2);
    }
}


/*
 * Engine 0x150c's primary-path frame end, on its own. The engine reports a
 * finished frame on its upper paths as +0x210 bit 29 (engine bit 1) and
 * bit 30 (engine bit 16), INTID 0x106; this image subscribes exactly those
 * two (0xA03052C9C = 0x60000000), and the 0x150c module (sub_410AB2F8)
 * turns them into flags 0x400000 / 0x800000 of 0xA04AEA658, which each
 * channel's next job waits for, up to 3 s (sub_410AC18C / sub_410AC2EC,
 * error 0x12/0x13 on timeout). ../z9-qemu raises the same two bits, but
 * only from its combined RAW -> output ISP (nikon-z9-pixels.h,
 * raw_pipeline_tick), after the output writes, which needs engines 0x1543,
 * 0x151 and 0x1518 configured. This image runs the primary path alone
 * first: the sensor module submits a channel-0 job at live-view start
 * (sub_4116C0xx -> sub_410AC18C) long before anything downstream exists,
 * and waits for it to end before its next one. So, at each frame boundary
 * while the combined ISP is not engaged, an active primary path (and not
 * one being stopped) ends its frame: the same bits, the same mask (+0x20c)
 * and the same W1C as ../z9-qemu's. Once the combined ISP is engaged it
 * owns the completion, as written there. No pixels move here; the period
 * is the boundary's (z63-boundary-ms), not a measured readout time.
 */
void z63_z9lab_150c_frame_end(Z63Z9Boundary *b)
{
    NikonZ9State *s = b->s;
    uint32_t live = s->engine150c_active & ~s->engine150c_stop_requested;
    uint32_t bits = ((live & 2) ? 0x20000000 : 0) |
                    ((live & 0x10000) ? 0x40000000 : 0);

    bits &= s->engine_150c_init[0x20c / 4] & ~s->raw_primary_pending;
    if (!b->frame_end || !bits) {
        return;
    }
    s->raw_primary_pending |= bits;
    s->raw_primary_events++;
    engine150c_stop_irq_update(s);
    if (b->frame_ends++ == 0) {
        fprintf(stderr, "Z63_150C: primary path frame end (+0x210 0x%x) at the "
                "frame boundary -- see z9lab_attach.c.in\n", bits);
    }
}


/*
 * Engine 0x150c's +0x210 bit 31, for the engine-bit-2 path. Live view runs
 * the engine with bits 1 and 2 active (engine150c_active 6), and the
 * firmware enables +0x210 bits 29, 30 and 31 (+0x20c = 0xe0240048, from
 * boot, sub_40C202DC). Bits 29 and 30 are the frame ends of engine bits 1
 * and 16 (above, and ../z9-qemu's own analysis); nothing here raised bit
 * 31. Its reader: the 0x106 ISR sub_40C1F978 passes +0x204/+0x210/+0x21c
 * as event 0x41110001 through sub_40CAE2EC to the front end's
 * sub_410AB2F8, which forwards +0x210 bit 31 as 0x41d0013 (0x410abc00 ->
 * 0x410abc3c) to its type-0x12 consumers. One of them is the live-view
 * module's sub_40E69B78, which sets flag 0x80000 of 0xa03d22008 in mode 5;
 * lane 2 of every live-view frame job but the first (sub_40E789CC, mode 5)
 * waits for that flag with no timeout, so the second frame never
 * completed.
 *
 * z63-150c-path2-end (default on) raises bit 31 at each frame boundary
 * while engine bit 2 is live (active, not being stopped) and the
 * firmware's +0x20c enables it, through the same pending word, mask and
 * W1C as bits 29/30 (the import admits bit 31 to +0x210's W1C when this is
 * on). DECLARED: that bit 31 belongs to engine bit 2 is an inference -- it
 * is the only enabled +0x210 boundary bit left, and engine bit 2 the only
 * live path without one -- and its timing is the boundary's, not
 * measured.
 */
void z63_z9lab_150c_path2_end(Z63Z9Boundary *b)
{
    NikonZ9State *s = b->s;
    uint32_t live = s->engine150c_active & ~s->engine150c_stop_requested;
    uint32_t bit = 0x80000000u & s->engine_150c_init[0x20c / 4] &
                   ~s->raw_primary_pending;

    if (!b->path2_end || !(live & 4) || !bit) {
        return;
    }
    s->raw_primary_pending |= bit;
    s->raw_primary_events++;
    engine150c_stop_irq_update(s);
    if (b->path2_ends++ == 0) {
        fprintf(stderr, "Z63_150C: engine bit 2 path frame end (+0x210 bit "
                "31) at the frame boundary -- see z9lab_attach.c.in\n");
    }
}


void z63_z9lab_boundary_tick(void *opaque)
{
    Z63Z9Boundary *b = opaque;
    NikonZ9State *s = b->s;
    unsigned mask = s->event_capture_config_1508[0][0x10c / 4] & 3;
    unsigned mask1 = s->event_capture_config_1508[1][0x10c / 4] & 3;

    s->event_global1_pending |= 0x80;
    s->event_global1_inputs++;
    event_global1_update_irq(s);
    if (s->event1508_aux_model && mask) {
        s->event_aux0_pending |= mask;
        s->event_aux0_inputs++;
        event_aux0_update_irq(s);
        b->aux_deliveries++;
    }
    if (s->event1508_aux1_model && mask1) {
        s->event_aux1_pending |= mask1;
        s->event_aux1_inputs++;
        event_aux1_update_irq(s);
    }
    if (s->event1508_global0_model && s->event1508_global0_bit26_model) {
        s->event_global0_pending |= 0x04000000;
        s->event_global0_inputs++;
        event_global0_update_irq(s);
    }
    z63_z9lab_150c_frame_end(b);
    z63_z9lab_150c_path2_end(b);
    /* Deliver the standby header's frame boundary through RSZ INTID 0x6a.
     * The driver's read/W1C at 0x40c26a2c owns the pending bit. */
    if (s->engine1543_active[1] && !s->engine1543_held[1] &&
        z63_engine1543_standby_ready(s, 1)) {
        s->engine1542_pending[11] = 1;
        raw_pipeline_irq_update(s);
    }
    b->deliveries++;
    timer_mod(b->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + b->period_ns);
}


/*
 * Engine 0x150c's start acknowledgement. ../z9-qemu models the engine's
 * second status bank -- +0x24c, mask +0x248, W1C, on INTID 0x107 -- for its
 * Zr profile only, fed from outside (zr-primary-bank1-input). This image
 * uses the same bank the same way: its 0x107 handler sub_40C1FAD4 reads and
 * acknowledges +0x24c/+0x258/+0x264, and the callback sub_40CAE850
 * accumulates +0x24c bits 5 and 6 and, once both have been seen, sets flag
 * 0x10 of the engine's event object 0xA03051B60. The job thread
 * (sub_40CADFD0) starts the engine (sub_40CAF2E4: +0x64, then +0x08) and,
 * when the job enables engine bit 1, waits for that flag before it calls
 * the start callback (0xA03051B88 = sub_410AC0E8, 0x422D0001), which tells
 * FrontEnd 0x41D0001; FrontEnd sets 0xA04072F10 bit 2, which its mode-1
 * start (sub_41031258) waits 400 ms for before it reports the front end
 * ready to CaptureSequence (CSEQEV10 bit 3).
 *
 * What the two bits are is read from where the firmware needs them, not
 * from a register description: CaptureSequence only starts the sensor
 * streaming (sub_41166E50 -> the SDES channel start sub_40C29DF8, which
 * sets the sensor interface's +0x10) after that ready report, so the bits
 * cannot be frame events from the sensor. They are treated as the engine
 * acknowledging the start of its primary path: raised once each time
 * engine bit 1 becomes active (z9 model state engine150c_active), through
 * the Zr model's own pending/mask/W1C, which then behaves as ../z9-qemu
 * wrote it. The firmware programs +0x248 = 0x70 before the first start.
 */
void z63_z9lab_150c_started(NikonZ9State *s)
{
    static bool named;

    s->zr_primary_bank1_pending |= 0x60;
    s->zr_primary_bank1_inputs++;
    zr_primary_bank1_irq_update(s);
    if (!named) {
        named = true;
        fprintf(stderr, "Z63_150C: primary path started; start acknowledged "
                "(+0x24c bits 5,6, mask 0x%x, INTID 0x107) -- see "
                "z9lab_attach.c.in\n", s->engine_150c_init[0x248 / 4]);
    }
}


/*
 * The sensor interface's lane-0 request and its acknowledgement. The
 * sensor module stops the stream two ways, and they differ in exactly one
 * request:
 *
 *   sub_41166770: group-1 strobe (sub_4116F4A8(0x3049): +0x3418, +0x341c),
 *     group-0 control off (sub_4116E6A8(0): +0x14 = 1), then waits up to
 *     150 ticks for flag 0x40 of 0xA04CE0DA0 -- global0 status bit 18,
 *     which ../z9-qemu's event1508-stop-model raises as the source drains.
 *   sub_41168A0C (bit 0 of its argument set; CaptureSequence's stop before
 *     a live-view restart, sub_40F3AD88 at 0x40f3bca4): the same two, then
 *     sub_4116E6BC(0) -> sub_40C29E50 -> sub_40C2BAB4(0x8000), which writes
 *     +0x38 = 1, and waits up to 150 ticks for flag 0x80 instead.
 *
 * Flag 0x80 is set in one place, the global0 (INTID 0xff) callback
 * sub_4115C8A4, from status bit 10 (+0x54 bit 0x400). On timeout the stop
 * returns 0x100, sub_40F422E8 turns that into CaptureSequence result 9,
 * and sub_40F2FA70 posts camera error 0x40: "Error. Turn the camera off and
 * on again" over the live view. The +0x38/+0x3c/+0x40 words are what
 * ../z9-qemu's event1508-command-model records as "write-only request,
 * physical effect unknown", and its event1508-global0-bit10-model notes
 * the same bit-10 -> flag-0x80 route in the ZR firmware, fed only from
 * outside.
 *
 * So the request on lane 0 is read as asking for the acknowledgement on
 * global0 bit 10, and z63-1508-lane0-ack (default on) raises it when the
 * firmware writes +0x38 = 1, through the z9 model's own global0 pending,
 * mask (+0x50) and W1C (event1508-global0-bit10-model). Immediate, as the
 * z9 stop model's drain is; nothing about the stream itself changes, and
 * lanes 1 and 2 (+0x3c, +0x40) are left without an acknowledgement until
 * something is seen waiting for one.
 */
bool z63_z9lab_lane0_ack_on;


/*
 * A live-view frame's other completions. In this image a frame is a job
 * of several lanes (stage table 0xa02bde320), and it completes only when
 * every lane's stages have run (0x40d1aac0 polls them); each stage waits
 * on an event a device's interrupt posts. ../z9-qemu's combined pipeline
 * raises the RSZ's A0 bits 0/4 and C0 bits 0/3 after a frame's writes,
 * which serves the RSZ's own lane, and live view ran one frame, then
 * stopped: the job pool ran dry and CaptureSequence's frame watchdog
 * ended it with error 0x40. What the other lanes wait for:
 *
 *   - lane 2, sub_40E789CC: an output writer's frame end, B0..B2 status
 *     bit 12 (the RSZ ISR sub_40C25CE8 reports B to sub_40CB8700 under
 *     the subscription 0x1000 the live-view set-up leaves at 0xa02dc48a4;
 *     the client callback sub_40E6F56C turns it into flag 0x200000);
 *   - lane 1, sub_40E75790: FRECT_LV (device 0x1ce, 0x151c0000, INTID
 *     0xf8; this model's engine1518[2]) status bit 27 once a frame, and
 *     bit 29 when a bank of four rows is done -- sub_40E69FB8 counts bit
 *     27 modulo 4 at 0xa03d26eb0 and, when the count reaches 3, waits for
 *     bit 29 (flag 0x800000) before flipping banks (sub_40E5F9B4). The
 *     firmware enables both in +0x08 (0x39f00000) and clears them through
 *     +0x0c, as for the stop bits 21/22 above;
 *   - lane 3, sub_40E76A60: after enabling the RSZ's one-shot E unit
 *     (0x11 to +0x10150, sub_40C26234), its status bit 0 (+0x10154,
 *     event 0x41160002);
 *   - lane 0, sub_40E76080 (second stage): flag 0x200 of 0xa03d22008,
 *     which sub_40E6DEC8 sets on event 0x410b0002 when the status it is
 *     given has bit 3. That event is MIPU_LV's (device 0x1d0, 0x15140000,
 *     INTID 0x10e; this model's engine151[1]): its handler sub_40C0D7C4
 *     reads +0x44, writes it back and passes it as the event's argument.
 *     ../z9-qemu's later revision (deb3a75, raw-pipeline-1514-completion-
 *     model) found the same bit 3 completion after the RAW-derived writes
 *     in the ZR image; its raw-pipeline-1514-completion-model is on here.
 *
 * z63-lv-frame-done (default on) raises the others with the frame's
 * bits: B0..B2 bit 12; FRECT_LV, while its gate is open, bit 27 and, on
 * the third frame since the gate opened and every fourth after, bit 29;
 * E bit 0 at the first frame after it is enabled or started. E is the
 * live view's histogram: the second DISP press configures it through
 * sub_40C2767C (+0x04..+0x44 of 0x15430100, admitted as storage with the
 * bits each store can set) and starts it each frame (+0x00 = 1 at
 * 0x40c27670, from 0x40e65368), and on bit 0 sub_40C2662C reads its bins
 * from 0x15c00000 (the board's RSZ-HIST window). And it makes its frames
 * on the capture tick of the sensor's frame timing -- the tick that also
 * delivers the frame's statistics and engine 0x150c's bit 2 -- instead of
 * on a 33.3 ms clock of its own: the sensor-mode cycle below turns capture
 * group 0 off and on every frame or two in a long exposure, and a RAW
 * frame made outside a capture tick had no statistics and no exposure-
 * module frame end, so its job's lane 1 (sub_40E7383C) waited for ever.
 * A tick whose frame cannot be made yet -- the last one not acknowledged
 * -- owes it (up to two), and it is made as soon as it can be.
 * ../z9-qemu's later revision likewise gates its new DMA on that timing.
 * DECLARED: these meanings are
 * read from what the firmware subscribes and waits for, not measured, and
 * bit 29's phase is the one the firmware's own counter expects. Never A
 * bits 8/12 or B bit 8: sub_40CB8700 takes those as errors and ends the
 * run (sub_40CBA3FC).
 */
bool z63_z9lab_lv_frame_done_on = true;


/*
 * Statistics per frame. ../z9-qemu's statistics model delivers a frame of
 * statistics 33.3 ms after the firmware acknowledged the last one, on a
 * clock of its own, so the deliveries drift against the sensor's frames.
 * This image pairs them: each live-view frame job's lane 1 (sub_40E7383C)
 * waits, with no timeout, for the exposure module's end of that frame --
 * bit (frame id % 31) of 0xa03d22020, posted from event 0x40f0008
 * (sub_41020C74 / sub_4102F2B0 -> sub_40F57A70 -> sub_40E80BE4) -- and a
 * frame that had no statistics never gets one. z63-vd-statistics (default
 * on) delivers one frame of statistics on each capture tick of the sensor's
 * frame timing (event_timing_expire), the tick that also makes the RAW
 * frame (z63-lv-frame-done), and, when the last delivery is still
 * unacknowledged then, as soon as it is. DECLARED: one statistics frame per
 * captured sensor frame, which is what the firmware's per-frame bookkeeping
 * assumes; the content is the model's, as before.
 */
bool z63_z9lab_vd_statistics_on = true;

bool z63_z9lab_miss_log_on;




void z63_z9lab_lane0_ack(NikonZ9State *s)
{
    static uint64_t acks;

    s->event_global0_pending |= 0x400;
    s->event_global0_inputs++;
    event_global0_update_irq(s);
    if (acks++ == 0) {
        fprintf(stderr, "Z63_1508: lane-0 request (+0x38) acknowledged on "
                "global0 bit 10 (mask 0x%x, INTID 0xff) -- see "
                "z9lab_attach.c.in\n", s->event_extended_1508[0x50 / 4]);
    }
}


/* props: "name=value" items separated by ';'. */
Object *z63_z9lab_new(Object *owner, DeviceState *gic, uint64_t ram_size,
                      MemoryRegion *dram, MemoryRegion *buffer_ext,
                      const char *props, Error **errp)
{
    NikonZ9State *s = NIKON_Z9_LAB(object_new(TYPE_NIKON_Z9_LAB));
    g_auto(GStrv) items = g_strsplit(props ? props : "", ";", -1);
    uint64_t boundary_ms = 0;
    bool frame_end = false;
    bool path2_end = false;
    bool sensor_vd = false;
    bool lane0_ack = false;
    bool still = false;
    bool jpeg_decode = false;
    bool playback_resize = false;

    s->compat = true;
    s->ram_size = ram_size;
    s->z63_dram = dram;
    for (char **item = items; *item; item++) {
        g_auto(GStrv) kv = g_strsplit(g_strstrip(*item), "=", 2);

        if (!kv[0] || !*kv[0]) {
            continue;
        }
        if (!kv[1]) {
            error_setg(errp, "z9-capture: '%s' is not name=value", *item);
            goto fail;
        }
        if (!strcmp(kv[0], "z63-boundary-ms")) {
            if (qemu_strtou64(kv[1], NULL, 0, &boundary_ms) ||
                boundary_ms > 1000 || (boundary_ms && boundary_ms < 10)) {
                error_setg(errp, "z9-capture: z63-boundary-ms wants 0 or "
                           "10..1000");
                goto fail;
            }
            continue;
        }
        if (!strcmp(kv[0], "z63-miss-log")) {
            if (strcmp(kv[1], "on") && strcmp(kv[1], "off")) {
                error_setg(errp, "z9-capture: z63-miss-log wants on or off");
                goto fail;
            }
            z63_z9lab_miss_log_on = !strcmp(kv[1], "on");
            continue;
        }
        if (!strcmp(kv[0], "z63-vd-statistics")) {
            if (strcmp(kv[1], "on") && strcmp(kv[1], "off")) {
                error_setg(errp, "z9-capture: z63-vd-statistics wants on "
                           "or off");
                goto fail;
            }
            z63_z9lab_vd_statistics_on = !strcmp(kv[1], "on");
            continue;
        }
        if (!strcmp(kv[0], "z63-lv-frame-done")) {
            if (strcmp(kv[1], "on") && strcmp(kv[1], "off")) {
                error_setg(errp, "z9-capture: z63-lv-frame-done wants on "
                           "or off");
                goto fail;
            }
            z63_z9lab_lv_frame_done_on = !strcmp(kv[1], "on");
            continue;
        }
        if (!strcmp(kv[0], "z63-still-capture")) {
            if (strcmp(kv[1], "on") && strcmp(kv[1], "off")) {
                error_setg(errp, "z9-capture: z63-still-capture wants on "
                           "or off");
                goto fail;
            }
            still = !strcmp(kv[1], "on");
            continue;
        }
        if (!strcmp(kv[0], "z63-jpeg-decode")) {
            if (strcmp(kv[1], "on") && strcmp(kv[1], "off")) {
                error_setg(errp, "z9-capture: z63-jpeg-decode wants on or off");
                goto fail;
            }
            jpeg_decode = !strcmp(kv[1], "on");
            continue;
        }
        if (!strcmp(kv[0], "z63-playback-resize")) {
            if (strcmp(kv[1], "on") && strcmp(kv[1], "off")) {
                error_setg(errp, "z9-capture: z63-playback-resize wants on "
                           "or off");
                goto fail;
            }
            playback_resize = !strcmp(kv[1], "on");
            continue;
        }
        if (!strcmp(kv[0], "z63-sensor-vd")) {
            if (strcmp(kv[1], "on") && strcmp(kv[1], "off")) {
                error_setg(errp, "z9-capture: z63-sensor-vd wants on or off");
                goto fail;
            }
            sensor_vd = !strcmp(kv[1], "on");
            continue;
        }
        if (!strcmp(kv[0], "z63-150c-path2-end")) {
            if (strcmp(kv[1], "on") && strcmp(kv[1], "off")) {
                error_setg(errp, "z9-capture: z63-150c-path2-end wants on "
                           "or off");
                goto fail;
            }
            path2_end = !strcmp(kv[1], "on");
            continue;
        }
        if (!strcmp(kv[0], "z63-1508-lane0-ack")) {
            if (strcmp(kv[1], "on") && strcmp(kv[1], "off")) {
                error_setg(errp, "z9-capture: z63-1508-lane0-ack wants on "
                           "or off");
                goto fail;
            }
            lane0_ack = !strcmp(kv[1], "on");
            continue;
        }
        if (!strcmp(kv[0], "z63-150c-frame-end")) {
            if (strcmp(kv[1], "on") && strcmp(kv[1], "off")) {
                error_setg(errp, "z9-capture: z63-150c-frame-end wants on "
                           "or off");
                goto fail;
            }
            frame_end = !strcmp(kv[1], "on");
            continue;
        }
        for (unsigned i = 0; i < ARRAY_SIZE(z63_z9lab_refused); i++) {
            if (!strcmp(kv[0], z63_z9lab_refused[i])) {
                error_setg(errp, "z9-capture: '%s' belongs to a block the "
                           "Z 6III board models itself", kv[0]);
                goto fail;
            }
        }
        if (!object_property_parse(OBJECT(s), kv[0], kv[1], errp)) {
            goto fail;
        }
    }

    s->engine150c_irq = qdev_get_gpio_in(gic, 0x106 - 32);
    if (s->engine1524_mvd_model) {
        s->engine1524_irq = qdev_get_gpio_in(gic, ENGINE1524_INTID - 32);
    }
    s->engine1518[0].irq = qdev_get_gpio_in(gic, 0xf9 - 32);
    s->engine1518[2].irq = qdev_get_gpio_in(gic, 0xf8 - 32);
    s->engine151_irq[0] = qdev_get_gpio_in(gic, 0x10d - 32);
    s->engine151_irq[1] = qdev_get_gpio_in(gic, 0x10e - 32);
    if (s->primary_empty_end_model) {
        s->primary_empty_end_timer =
            timer_new_ns(QEMU_CLOCK_VIRTUAL, primary_empty_end_tick, s);
    }
    if (s->statistics_model) {
        statistics_load(s);
    }
    s->engine1542_irq = qdev_get_gpio_in(gic, 0x6a - 32);
    if (s->raw_pipeline_model) {
        s->raw_pipeline_timer =
            timer_new_ns(QEMU_CLOCK_VIRTUAL, raw_pipeline_tick, s);
        timer_mod(s->raw_pipeline_timer,
                  qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 33333333);
    }
    if (s->zr_primary_bank1_model) {
        if (!s->engine150c_stop_model) {
            error_setg(errp, "z9-capture: zr-primary-bank1-model needs "
                       "engine150c-stop-model");
            goto fail;
        }
        s->zr_primary_bank1_irq = qdev_get_gpio_in(gic, 0x107 - 32);
    }
    s->event_aux0_irq = qdev_get_gpio_in(gic, 0x102 - 32);
    s->event_aux1_irq = qdev_get_gpio_in(gic, 0x104 - 32);
    s->event_channel_irq = qdev_get_gpio_in(gic, 0xfe - 32);
    s->event_global1_irq = qdev_get_gpio_in(gic, 0x101 - 32);
    s->event_global0_irq = qdev_get_gpio_in(gic, 0xff - 32);
    if (s->pcie_dbi_model) {
        z63_z9lab_pcie_init(s, gic, buffer_ext);
    }
    s->event_timing_timer =
        timer_new_ns(QEMU_CLOCK_VIRTUAL, event_timing_expire, s);
    /*
     * The still pipeline's engines and timers, created where ../z9-qemu's
     * machine init creates them. Each INTID is this image's own name for
     * the block (hw/arm/nikon-z63-spi.h), and none is driven by anything
     * else on the board: 0x130/0x131 RAW0/RAW1 (engine 0x1540's frame
     * cause, one per transport bank), 0xfd RAWRS (engine 0x1544's copy),
     * 251/252 SFLT0/SFLT1 (engine 0x153), 121/122 JPEG_0/JPEG_1 (engine
     * 0x15e2's two cores). The timers are the secondary-source timing and
     * the D980 single-frame input: without them the first still that
     * armed one dereferenced a null timer (timer_mod from a front write).
     */
    /* Engine 0x1540's frame cause is per transport bank now (bank 0 on
     * 0x130 RAW0, bank 1 on 0x131 RAW1, as ../z9-qemu's own init wires
     * them); it was one line on 0x131 when this attachment was written. */
    for (unsigned bank = 0; bank < 2; bank++) {
        s->raw_transport[bank].frame_irq = qdev_get_gpio_in(gic, 0x130 + bank - 32);
    }
    s->engine1544_copy_irq = qdev_get_gpio_in(gic, 0xfd - 32);
    /*
     * The movie chain's backends, its clocks and the encoder, created where
     * ../zr-qemu's machine init creates them. The INTIDs are the same on
     * this image: 0x10b is TENC (engine 0x152c, handler sub_40C30BC8) and
     * 0x10c is TDEC (engine 0x1530, handler sub_40C30400), and the ZR
     * profile's Wave5 120 is SPI 88, W521C (hw/arm/nikon-z63-spi.h). The
     * 30 Hz video_raw_tick is also what completes a backend drain: without
     * it the firmware's drain of both backends at the movie live-view
     * restart was requested and never finished.
     */
    if (s->video_raw_transport_model) {
        s->video_raw_decoder_irq = qdev_get_gpio_in(gic, 0x10c - 32);
        s->video_raw_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, video_raw_tick, s);
        timer_mod(s->video_raw_timer,
                  qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 33333333);
    }
    if (s->engine152c_stream_model) {
        s->engine152c_stream_irq = qdev_get_gpio_in(gic, 0x10b - 32);
    }
    if (s->engine152c_stream_copy_model) {
        s->engine152c_stream_timer =
            timer_new_ns(QEMU_CLOCK_VIRTUAL, engine152c_stream_tick, s);
        timer_mod(s->engine152c_stream_timer,
                  qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 33333333);
    }
    s->wave5_realized = true;
    if (s->wave5_model && s->wave5_irq_number) {
        if (s->wave5_irq_number < 32 || s->wave5_irq_number >= 512) {
            error_setg(errp, "z9-capture: wave5-irq outside the GIC's SPIs");
            goto fail;
        }
        s->wave5->irq = qdev_get_gpio_in(gic, s->wave5_irq_number - 32);
    }
    s->event_front_boundary_timer =
        timer_new_ns(QEMU_CLOCK_VIRTUAL, event_front_boundary_expire, s);
    if (s->engine153_frame_pass_model || s->engine153_inplace_identity_model) {
        s->engine153_irq[0] = qdev_get_gpio_in(gic, 251 - 32);
        s->engine153_irq[1] = qdev_get_gpio_in(gic, 252 - 32);
    }
    if (s->engine15e2_jpeg_model) {
        /* Both JPEG ports: core 0 on INTID 121 (JPEG_0) and core 1 on 122
         * (JPEG_1), which z63-still-capture admits below. */
        for (unsigned b = 0; b < 2; b++) {
            s->jpeg_ports[b].irq = qdev_get_gpio_in(gic, 121 + b - 32);
        }
    }
    s->event_secondary_timing_timer =
        timer_new_ns(QEMU_CLOCK_VIRTUAL, event_secondary_timing_expire, s);
    if (s->primary_d980_single_model) {
        s->primary_d980_single_timer =
            timer_new_ns(QEMU_CLOCK_VIRTUAL, primary_d980_single_tick, s);
    }
    /* The multi-IO timer block (0x0e000000/0x0e001000), wired as
     * ../z9-qemu's machine init wires it: channel n on INTID 0x9b + n. This
     * image's own driver init (sub_40C19A7C) enables exactly 155..167, and
     * its per-channel handlers (sub_40C19634 ...) acknowledge the status at
     * 0x0e000110 + n * 0x100, the layout the model implements. */
    if (s->multi_io_counter_model) {
        for (unsigned ch = 0; ch < 10; ch++) {
            Z9MultiCounter *c = &s->multi_counter[ch];

            c->owner = s;
            c->channel = ch;
            s->multi_counter_irq[ch] = qdev_get_gpio_in(gic, 0x9b + ch - 32);
            c->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, multi_counter_expire,
                                    c);
        }
    }
    if (lane0_ack && (!s->event1508_global0_model ||
                      !s->event1508_global0_bit10_model)) {
        error_setg(errp, "z9-capture: z63-1508-lane0-ack needs "
                   "event1508-global0-model and "
                   "event1508-global0-bit10-model");
        goto fail;
    }
    z63_z9lab_lane0_ack_on = lane0_ack;
    s->raw_pipeline_output_done = z63_z9lab_lv_frame_done_on;
    s->z63_vd_statistics = z63_z9lab_vd_statistics_on;
    if (frame_end && !boundary_ms) {
        error_setg(errp, "z9-capture: z63-150c-frame-end needs "
                   "z63-boundary-ms");
        goto fail;
    }
    if (path2_end && (!boundary_ms || !s->raw_pipeline_model)) {
        error_setg(errp, "z9-capture: z63-150c-path2-end needs "
                   "z63-boundary-ms and raw-pipeline-model");
        goto fail;
    }
    s->z63_path2_end = path2_end;
    if (sensor_vd && (!s->event1508_timing_model ||
                      !s->event1508_channel_model)) {
        error_setg(errp, "z9-capture: z63-sensor-vd needs "
                   "event1508-timing-model and event1508-channel-model");
        goto fail;
    }
    s->z63_sensor_vd = sensor_vd;
    if (still && (!boundary_ms || !s->engine150c_stop_model ||
                  !s->engine15e2_jpeg_model || !s->primary_d980_single_model ||
                  !s->primary_d980_prepared_start_model)) {
        error_setg(errp, "z9-capture: z63-still-capture needs "
                   "z63-boundary-ms, engine150c-stop-model, "
                   "engine15e2-jpeg-model, primary-d980-single-frame-model "
                   "and primary-d980-prepared-start-model");
        goto fail;
    }
    s->z63_still = still;
    if (still) {
        /* Two of this switch's parts are ../z9-qemu's own models now, so
         * the switch sets them rather than editing the source: the second
         * JPEG core (engine15e2-alternate-bank-model, whose ports are
         * wired above), and the single still frame made while the frame
         * timing runs, with the periodic D980 path standing aside for it
         * (primary-d980-live-single-model, which wants the single-frame
         * and prepared-start models checked above). */
        s->engine15e2_alternate_bank_model = true;
        s->primary_d980_live_single_model = true;
    }
    if (jpeg_decode && (!s->engine15e2_jpeg_model || !s->engine15e2_config_model)) {
        error_setg(errp, "z9-capture: z63-jpeg-decode needs "
                   "engine15e2-jpeg-model and engine15e2-config-model");
        goto fail;
    }
    s->z63_jdec_on = jpeg_decode;
    if (playback_resize && !jpeg_decode) {
        error_setg(errp, "z9-capture: z63-playback-resize needs "
                   "z63-jpeg-decode");
        goto fail;
    }
    s->z63_playback_resize_model = playback_resize;
    if (boundary_ms) {
        Z63Z9Boundary *b = g_new0(Z63Z9Boundary, 1);

        if (!s->event1508_global1_model || !s->bootstrap_fixtures) {
            error_setg(errp, "z9-capture: z63-boundary-ms needs "
                       "event1508-global1-model and bootstrap-fixtures");
            g_free(b);
            goto fail;
        }
        b->s = s;
        b->frame_end = frame_end;
        b->path2_end = path2_end;
        b->period_ns = boundary_ms * 1000000;
        b->timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, z63_z9lab_boundary_tick, b);
        timer_mod(b->timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
    }

    object_property_add_child(owner, "z9lab", OBJECT(s));
    object_unref(OBJECT(s));
    return OBJECT(s);

fail:
    object_unref(OBJECT(s));
    return NULL;
}


bool z63_z9lab_read(Object *obj, hwaddr addr, unsigned size, uint64_t *value)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);

    s->compat_miss = false;
    *value = unknown_read(s, addr, size);
    return !s->compat_miss;
}


/*
 * z63-miss-log=on: name the writes the models decline. A declined write
 * falls through to the board's own window, which stores it and says
 * nothing -- so a model refusing a start (its admission rules) and a
 * register no model covers look the same from outside. Each address is
 * named for its first four distinct values, the PC with it; a declined
 * write to engine 0x150c's control words also prints the model's admission
 * state (active/latched/stop/reset), which is what decides. A debugging
 * aid; off by default.
 */
GHashTable * z63_z9lab_missed;


void z63_z9lab_log_miss(hwaddr addr, uint64_t value, unsigned size)
{
    uint64_t key = addr ^ (value << 32);
    unsigned n;

    if (!z63_z9lab_missed) {
        z63_z9lab_missed = g_hash_table_new(g_int64_hash, g_int64_equal);
    }
    n = GPOINTER_TO_UINT(g_hash_table_lookup(z63_z9lab_missed, &addr));
    if (n >= 4 || g_hash_table_contains(z63_z9lab_missed, &key)) {
        return;
    }
    g_hash_table_insert(z63_z9lab_missed, g_memdup2(&addr, sizeof(addr)),
                        GUINT_TO_POINTER(n + 1));
    g_hash_table_insert(z63_z9lab_missed, g_memdup2(&key, sizeof(key)),
                        GUINT_TO_POINTER(1));
    fprintf(stderr, "Z63_Z9LAB_MISS write 0x%" HWADDR_PRIx " = 0x%" PRIx64
            " (%u) pc=0x%" PRIx64 "\n", addr, value, size,
            current_cpu ? ARM_CPU(current_cpu)->env.pc : 0);
}


bool z63_z9lab_write(Object *obj, hwaddr addr, uint64_t value, unsigned size)
{
    NikonZ9State *s = NIKON_Z9_LAB(obj);
    uint32_t was = s->engine150c_active;

    s->compat_miss = false;
    unknown_write(s, addr, value, size);
    if (s->compat_miss && z63_z9lab_miss_log_on) {
        z63_z9lab_log_miss(addr, value, size);
        if ((addr & ~0x7cull) == 0x150c0000 || addr == 0x150c0064) {
            fprintf(stderr, "Z63_Z9LAB_MISS 150c state: active=%x latched=%x "
                    "configured=%x req=%x done=%x dstop_done=%x idle_done=%x "
                    "empty_end=%x reset_stage=%u resets=%" PRIu64
                    " prev=%x timing=%d d980_submits=%" PRIu64 " d980_ready=%d\n",
                    s->engine150c_active, s->engine150c_latched,
                    s->engine150c_configured,
                    s->engine150c_stop_requested, s->engine150c_stop_done,
                    s->engine150c_direct_stop_done, s->primary_idle_direct_done,
                    s->primary_empty_end_pending, s->primary_reset_stage,
                    (uint64_t)s->primary_reset_count,
                    s->primary_reset_previous_units, s->event_timing_active,
                    (uint64_t)s->primary_d980_submits, primary_d980_ready(s));
        }
    }
    if (addr == 0x150c0008 && s->zr_primary_bank1_model &&
        (s->engine150c_active & ~was & 2)) {
        z63_z9lab_150c_started(s);
    }
    if (addr == 0x15080038 && size == 4 && value == 1 &&
        z63_z9lab_lane0_ack_on) {
        z63_z9lab_lane0_ack(s);
    }
    return !s->compat_miss;
}


uint64_t z63_z9lab_misses(Object *obj)
{
    return NIKON_Z9_LAB(obj)->compat_misses;
}
