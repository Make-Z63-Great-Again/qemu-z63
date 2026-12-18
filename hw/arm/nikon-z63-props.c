// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"


void z63_init(MachineState *machine)
{
    NikonZ63State *s = (NikonZ63State *)machine;
    MemoryRegion *sysmem = get_system_memory();
    int num_cpu = machine->smp.cpus;

    /* CPUs: Cortex-A53, TCG only. Only CPU0 executes from reset -- the RTOS
     * releases cores 1..3 through the mailbox/release handshake, which is
     * how it gets its own entry address per core. All of them share the
     * image entry as rvbar, and the counter runs at 24 MHz (the image writes
     * exactly that to CNTFRQ_EL0 early on). */
    /* They are CPU cluster 0, as the body MCU's M4 is cluster 1
     * (nikon-z63-stm32.h): once any cluster exists QEMU's gdbstub makes one
     * inferior per cluster and puts unclustered CPUs in a last, unattached
     * one -- so without this a debugger attaching to the board would get the
     * M4 and not the A53s. The cluster is realized before the CPUs, as
     * zynqmp does for its APUs, so their translations are tagged with it. */
    object_initialize_child(OBJECT(machine), "a53-cluster", &s->a53_cluster,
                            TYPE_CPU_CLUSTER);
    qdev_prop_set_uint32(DEVICE(&s->a53_cluster), "cluster-id", 0);
    for (int i = 0; i < num_cpu; i++) {
        Object *cpuobj = object_new(machine->cpu_type);
        CPUState *cs = CPU(cpuobj);

        object_property_add_child(OBJECT(&s->a53_cluster), "cpu[*]", cpuobj);
        object_unref(cpuobj);
        cs->start_powered_off = (i != 0);
        object_property_set_uint(cpuobj, "rvbar", Z63_IMAGE_ENTRY, &error_fatal);
        object_property_set_int(cpuobj, "mp-affinity", i, &error_fatal);
        object_property_set_int(cpuobj, "cntfrq", 24000000, &error_fatal);
        s->cpu[i] = ARM_CPU(cpuobj);
    }
    qdev_realize(DEVICE(&s->a53_cluster), NULL, &error_fatal);
    for (int i = 0; i < num_cpu; i++) {
        qdev_realize(DEVICE(s->cpu[i]), NULL, &error_fatal);
    }
    /* -machine service-core-events=on: ../zr-qemu's target/arm patch
     * (arm-service-events.patch), wired as its board wires it -- every A53
     * signals with SEV, and CPU3, the core the LI payload runs on, halts in
     * WFE until one arrives. Upstream QEMU's WFE only yields; under -icount
     * a core polling its mailbox around WFE then spends the instruction
     * clock while the others wait, and this board never reached a live
     * view (docs/zr-port.md). */
    for (int i = 0; s->service_core_events && i < num_cpu; i++) {
        s->cpu[i]->wl_event_peer = true;
        s->cpu[i]->wl_event_block = i == 3;
    }

    z63_create_gic(s, num_cpu);

    /* Catch-all trap at the lowest priority */
    memory_region_init_io(&s->unmapped, OBJECT(machine), &z63_unmapped_ops, s,
                          "z63-unmapped", UINT64_C(0x1000000000));
    memory_region_add_subregion_overlap(sysmem, 0, &s->unmapped, -1000);

    /* Real RAM */
    memory_region_init_ram(&s->dram, NULL, "z63-dram", Z63_DRAM_SIZE,
                           &error_fatal);
    memory_region_add_subregion(sysmem, Z63_DRAM_BASE, &s->dram);

    /* Place the LI payload, if one was named. This only fills the Linux
     * window; the cores that will run it are still held. See z63_load_li. */
    z63_load_li(s);

    /* When the LI payload is in place and -machine cpu3-entry=0xADDR names
     * where CPU3 should start, that core is handed to the LI payload. The
     * actual register writes and the stub load happen in z63_cpu3_handoff,
     * which runs from the machine's reset callback: the machine-level cold
     * reset follows z63_init and would otherwise wipe both the stub's RAM
     * page and the CPU state (cpu_reset would put CPU3's PC back at the
     * image's rvbar and re-halt it). */

    /* The boot ROM's service page, only when explicitly asked for. Without
     * it, reaching the page stops the VM and says where from. */
    /*
     * WorkSRAM, 0x08200000-0x08400000 in the SoC's own region table.
     *
     * This used to be unmapped except for one refusing page at 0x08201000,
     * on the premise that the boot ROM's service page is mask ROM that no
     * firmware component contains. That premise is wrong, and the firmware
     * says so: sub_40D710DC copies 0x1000 bytes from **0x40195000 in the eg
     * image** to 0x08201000 and then uses the page. The page's code ships in
     * the package; what was missing was somewhere to put it.
     *
     * So WorkSRAM is RAM here and the firmware installs its own service
     * page. The rom-page-stub option still pre-fills the six known entries
     * with `ret`, because they are called before that copy runs, but it is
     * now a pre-fill of RAM the firmware is free to overwrite rather than a
     * region that refuses to be written.
     *
     * The boot mailbox at 0x0821f000 is a page of this same WorkSRAM, so
     * it keeps its own region and priority and this one goes underneath.
     */
    memory_region_init_ram(&s->buffer_ext, NULL, "z63-buffer-ext",
                           Z63_BUFFER_EXT_SIZE, &error_fatal);
    memory_region_add_subregion(sysmem, Z63_BUFFER_EXT_BASE, &s->buffer_ext);

    memory_region_init_ram(&s->work_sram, NULL, "z63-work-sram",
                           Z63_WORK_SRAM_SIZE, &error_fatal);
    memory_region_add_subregion_overlap(sysmem, Z63_WORK_SRAM_BASE,
                                       &s->work_sram, -1);

    if (s->rom_page_stub) {
        /*
         * Pre-fill the six known service entries with `ret` in WorkSRAM.
         *
         * These are called before sub_40D710DC installs the real page from
         * 0x40195000, so something has to be there first; the real boot ROM
         * presumably leaves its own copy. This writes four bytes per entry
         * into ordinary RAM and nothing else, so the firmware's own copy
         * overwrites it in full. It is a pre-fill, not a device: a service
         * whose return value matters will get 0 from x0 and that is not a
         * model of anything.
         */
        void *sram = memory_region_get_ram_ptr(&s->work_sram);
        hwaddr page = Z63_ROMPAGE_BASE - Z63_WORK_SRAM_BASE;

        for (size_t i = 0; i < ARRAY_SIZE(z63_rom_entries); i++) {
            uint32_t ret = cpu_to_le32(0xd65f03c0);

            memcpy((char *)sram + page + z63_rom_entries[i].offset,
                   &ret, sizeof(ret));
        }
        memory_region_init_io(&s->rom_page, OBJECT(machine),
                              &z63_rompage_keep_ops, s, "z63-boot-rom-page",
                              Z63_ROMPAGE_SIZE);
        memory_region_add_subregion_overlap(sysmem, Z63_ROMPAGE_BASE,
                                            &s->rom_page, 1);
        error_report("Z63: the %zu boot-ROM service entries at 0x%08" PRIx64
                     " answer `ret`; the rest of the page is whatever the "
                     "firmware copies there. This stands in for the loader "
                     "at 0x40000000, which is in no input -- see "
                     "docs/serial-nor-resources.md. A service whose return "
                     "value matters is not modelled.",
                     ARRAY_SIZE(z63_rom_entries), (uint64_t)Z63_ROMPAGE_BASE);
    }

    /* Boot mailbox: 4 KiB of RAM the CPU-release handshake reads back. The
     * RTOS posts a 0x0400a151 block plus each secondary's entry address
     * here before ringing the release controller. */
    memory_region_init_ram(&s->mailbox, NULL, "z63-boot-mailbox",
                           Z63_MAILBOX_SIZE, &error_fatal);
    memory_region_add_subregion(sysmem, Z63_MAILBOX_BASE, &s->mailbox);

    /* The RTOS image window is RAM on the real camera (and the header
     * declares it 128 MiB). Model it as RAM: self-modifying code, the
     * runtime log area and the boot ROM's patched tables all live here. */
    memory_region_init_rom_device(&s->rom, NULL, &z63_image_window_ops, s,
                                  "z63-image-window", Z63_ROM_SIZE,
                           &error_fatal);
    memory_region_add_subregion(sysmem, Z63_IMAGE_WINDOW_BASE, &s->rom);

    /* SNOR_USER on top of the image window: same zeros, but now the board
     * reports who reads it. See the comment above z63_snor_user_read. */
    if (s->snor_user_file) {
        gsize len = 0;
        g_autofree char *buf = NULL;
        GError *gerr = NULL;

        if (!g_file_get_contents(s->snor_user_file, &buf, &len, &gerr)) {
            error_report("Z63_SNOR_USER: %s", gerr->message);
            exit(1);
        }
        if (len != Z63_SNOR_USER_SIZE) {
            error_report("Z63_SNOR_USER: %s is %" G_GSIZE_FORMAT " bytes; "
                         "this region is 0x%x. Nothing is padded or "
                         "truncated here -- build the file with "
                         "z63-tools/snor_user_input.py.",
                         s->snor_user_file, len, Z63_SNOR_USER_SIZE);
            exit(1);
        }
        s->snor_data = g_memdup2(buf, len);
        /* The board cannot tell a real body dump from synthetic framing, so
         * it states the file and says nothing about which it is. The tool
         * that produced it records that, and docs/serial-nor-resources.md
         * says why it matters. */
        error_report("Z63_SNOR_USER: loaded %s (%#x bytes) -- see "
                     "docs/serial-nor-resources.md for what this region is "
                     "and how the file was produced.",
                     s->snor_user_file, Z63_SNOR_USER_SIZE);
    }
    memory_region_init_io(&s->snor_user, OBJECT(machine), &z63_snor_user_ops,
                          s, "z63-snor-user", Z63_SNOR_USER_SIZE);
    memory_region_add_subregion_overlap(sysmem, Z63_SNOR_USER_BASE,
                                        &s->snor_user, 1);
    /* The controller that erases and programs it (nikon-z63-nor.h). */
    z63_nor_init(OBJECT(machine), sysmem, &s->nor, &s->snor_data,
                 Z63_SNOR_USER_BASE - Z63_NOR_FLASH_VA, Z63_SNOR_USER_SIZE);
    /* -machine snor-user-save=on: the body file also receives the finished
     * erases and programs, so custom settings survive a reboot. Off by
     * default: the input file is then never modified, as before. */
    if (s->snor_user_save) {
        if (!s->snor_user_file) {
            error_report("Z63: snor-user-save=on needs -machine snor-user=<file>");
            exit(1);
        }
        s->nor.fd = qemu_open_old(s->snor_user_file, O_RDWR | O_BINARY);
        if (s->nor.fd < 0) {
            error_report("Z63: cannot open '%s' for write-back: %s",
                         s->snor_user_file, strerror(errno));
            exit(1);
        }
        error_report("Z63_SNOR_USER: erases and programs go back to %s",
                     s->snor_user_file);
    }

    /* A small scratch page around the boot header in case the boot ROM
     * re-reads it from an SRAM alias; harmless if never touched. */
    memory_region_init_ram(&s->boot_header_ram, NULL, "z63-boot-header",
                           0x1000, &error_fatal);

    /* UART sink: plain MemoryRegion overlay plus one wired IRQ line.
     * No SysBusDevice needed for an anonymous trap region. */
    if (!qemu_chr_fe_init(&s->serial, serial_hd(0), &error_abort)) {
        /* no serial requested; keep a null backend */
    }
    qemu_chr_fe_set_handlers(&s->serial, z63_uart_can_receive,
                             z63_uart_receive, z63_uart_event, NULL, s, NULL,
                             true);
    memory_region_init_io(&s->uart_region, OBJECT(machine), &z63_uart_ops, s,
                          "z63-uart", Z63_UART_SIZE);
    memory_region_add_subregion(sysmem, Z63_UART_BASE, &s->uart_region);
    /* Both of the port's interrupts, in the driver's order: index 0 is the
     * rx irq (SPI 173) and index 1 is tx_irq (SPI 176). */
    for (unsigned port = 0; port < Z63_UART_PORTS; port++) {
        s->uart_irq[port] = qdev_get_gpio_in(
            s->gic, Z63_GIC_SPI(Z63_UART_IRQ_SPI + port));
        s->uart_tx_irq[port] = qdev_get_gpio_in(
            s->gic, Z63_GIC_SPI(Z63_UART_TX_IRQ_SPI + port));
    }

    z63_create_dma(s);

    /* CPU release controller: read +0x44 for status, write 1<<cpu to +0x244
     * to start one. Anything else stops the VM (see z63_release_write). */
    memory_region_init_io(&s->cpu_release, OBJECT(machine), &z63_release_ops, s,
                          "z63-cpu-release", Z63_RELEASE_SIZE);
    memory_region_add_subregion(sysmem, Z63_RELEASE_BASE, &s->cpu_release);
    memory_region_init_io(&s->cpustat, OBJECT(machine), &z63_cpustat_ops, s,
                          "z63-cpustat", Z63_CPUSTAT_SIZE);
    memory_region_add_subregion(sysmem, Z63_CPUSTAT_BASE, &s->cpustat);

    /* Bootstrap latches (see the note by z63_int_latch_write). */
    memory_region_init_io(&s->int_latch, OBJECT(machine), &z63_int_latch_ops,
                          &s->int_latch_value, "z63-int-latch", 4);
    memory_region_add_subregion(sysmem, Z63_INT_LATCH_BASE, &s->int_latch);
    memory_region_init_io(&s->counter, OBJECT(machine), &z63_counter_ops,
                          &s->counter_value, "z63-counter-enable", 4);
    memory_region_add_subregion(sysmem, Z63_COUNTER_BASE, &s->counter);

    /* Pin configuration ("gpio-top", see z63_gpio_write). */
    memory_region_init_io(&s->gpio_top, OBJECT(machine), &z63_gpio_ops, s,
                          "z63-gpio-top", 0x1000);
    memory_region_add_subregion(sysmem, Z63_GPIO_TOP_BASE, &s->gpio_top);

    /* TOP block: identity word plus configuration words (see z63_top_read). */
    memory_region_init_io(&s->top, OBJECT(machine), &z63_top_ops, s,
                          "z63-top", Z63_TOP_SIZE);
    memory_region_add_subregion(sysmem, Z63_TOP_BASE, &s->top);

    /* Clock/power configuration bank (see z63_cgn_write). */
    memory_region_init_io(&s->cgn, OBJECT(machine), &z63_cgn_ops, s,
                          "z63-cgn", Z63_CGN_SIZE);
    memory_region_add_subregion(sysmem, Z63_CGN_BASE, &s->cgn);

    /* One more TOP word, past the peripheral control words: selector modes
     * packed by sub_40C2EFD0 (mode 1 writes 0x8000 | n, mode 2 0xc000 |
     * fields, else 0), reached once the MCU-driven start runs. ../z9-qemu
     * retains the same word for its 40c2ebd0. Storage only. */
    {
        static const uint16_t top_sel[] = { 0x000 };
        z63_regwindow_init(OBJECT(machine), sysmem, &s->top_sel, "TOP-SEL",
                           0x0D150500ULL, 4, top_sel, ARRAY_SIZE(top_sel));
    }

    /* Peripheral control words (see z63_pctl_write). */
    memory_region_init_io(&s->pctl, OBJECT(machine), &z63_pctl_ops, s,
                          "z63-peripheral-control", Z63_PCTL_WORDS * 4);
    memory_region_add_subregion(sysmem, Z63_PCTL_BASE, &s->pctl);

    /* Configuration sequencer (see z63_seq_read). */
    memory_region_init_io(&s->seq, OBJECT(machine), &z63_seq_ops, s,
                          "z63-sequencer", Z63_SEQ_SIZE);
    memory_region_add_subregion(sysmem, Z63_SEQ_BASE, &s->seq);

    /* Identification/diagnostic block (see z63_id_read). */
    memory_region_init_io(&s->id, OBJECT(machine), &z63_id_ops, s,
                          "z63-id-block", Z63_ID_SIZE);
    memory_region_add_subregion(sysmem, Z63_ID_BASE, &s->id);

    /* Configuration bank (see z63_cfg7_read). */
    memory_region_init_io(&s->cfg7, OBJECT(machine), &z63_cfg7_ops, s,
                          "z63-cfg7", Z63_CFG7_SIZE);
    memory_region_add_subregion(sysmem, Z63_CFG7_BASE, &s->cfg7);

    /* Serial-bus controllers: twelve instances 0x100 apart, the register
     * set taken from the driver rather than from what had been seen. The
     * evidence, including the one offset that rests on the Linux device
     * tree instead of on the firmware, is in nikon-z63-spibus.h. */
    z63_sio_init(OBJECT(machine), sysmem, s->gic, &s->sio);

    /* SD host controllers (see docs/storage-registers.md). */
    /* Two blocks whose register sets were read out of the firmware; see
     * nikon-z63-regwindow.h for the contract and each header for the
     * evidence behind its offset set. */
    {
        /* The harvested set plus device 0x190's two pages (the comment
         * above z63_sensorif_dev190_offsets). */
        size_t n0 = ARRAY_SIZE(z63_sensorif_offsets);
        size_t n1 = ARRAY_SIZE(z63_sensorif_dev190_offsets);
        size_t n2 = ARRAY_SIZE(z63_sensorif_dev190_bank1_offsets);
        size_t n3 = ARRAY_SIZE(z63_sensorif_dev190_bank34_offsets);
        size_t n4 = ARRAY_SIZE(z63_sensorif_dev18e_ack_offsets);
        g_autofree uint16_t *offs = g_new(uint16_t,
                                          n0 + n1 + n2 + 2 * n3 + n4);

        memcpy(offs, z63_sensorif_offsets, sizeof(z63_sensorif_offsets));
        for (size_t i = 0; i < n1; i++) {
            offs[n0 + i] = 0x1000 + z63_sensorif_dev190_offsets[i];
        }
        for (size_t i = 0; i < n2; i++) {
            offs[n0 + n1 + i] = 0x4000 + z63_sensorif_dev190_bank1_offsets[i];
        }
        for (size_t i = 0; i < n3; i++) {
            offs[n0 + n1 + n2 + i] =
                0x5000 + z63_sensorif_dev190_bank34_offsets[i];
            offs[n0 + n1 + n2 + n3 + i] =
                0x5400 + z63_sensorif_dev190_bank34_offsets[i];
        }
        memcpy(offs + n0 + n1 + n2 + 2 * n3, z63_sensorif_dev18e_ack_offsets,
               sizeof(z63_sensorif_dev18e_ack_offsets));
        z63_regwindow_init(OBJECT(machine), sysmem, &s->sensorif,
                           "SENSOR-IF", Z63_SENSORIF_BASE, Z63_SENSORIF_SIZE,
                           offs, n0 + n1 + n2 + 2 * n3 + n4);
    }
    {
        /* The harvested family set plus device 0x1a0's acknowledge
         * words (the comment above z63_isp_apb_1a0_ack_offsets). */
        size_t n0 = ARRAY_SIZE(z63_isp_apb_offsets);
        size_t n1 = ARRAY_SIZE(z63_isp_apb_1a0_ack_offsets);
        g_autofree uint16_t *offs = g_new(uint16_t, n0 + n1);

        memcpy(offs, z63_isp_apb_offsets, sizeof(z63_isp_apb_offsets));
        memcpy(offs + n0, z63_isp_apb_1a0_ack_offsets,
               sizeof(z63_isp_apb_1a0_ack_offsets));
        z63_regwindow_init(OBJECT(machine), sysmem, &s->isp_apb_1a0,
                           "ISP-APB-DEV-0x1A0", Z63_ISP_APB_1A0_BASE,
                           Z63_ISP_APB_DEV_SIZE, offs, n0 + n1);
    }

    /* The two windows docs/storage-registers.md section 8 separates from the
     * SD HAL. They were left unmapped on purpose until the crank reached
     * them, at 0x17800118 from pc 0x40c5dfd0. The first is the NAND flash
     * controller, whose COMP bit a register file could never set; see
     * nikon-z63-nand.h. */
    z63_nand_init(OBJECT(machine), sysmem, s->gic, &s->nand, s->nand_file);
    {
        /* The generated set plus z63_exs1784_more_offsets. */
        size_t n0 = ARRAY_SIZE(z63_exs1784_offsets);
        size_t n1 = ARRAY_SIZE(z63_exs1784_more_offsets);
        g_autofree uint16_t *offs = g_new(uint16_t, n0 + n1);

        memcpy(offs, z63_exs1784_offsets, sizeof(z63_exs1784_offsets));
        memcpy(offs + n0, z63_exs1784_more_offsets,
               sizeof(z63_exs1784_more_offsets));
        z63_regwindow_init(OBJECT(machine), sysmem, &s->exs1784, "EXS1784",
                           Z63_EXS1784_BASE, Z63_EXS1784_SIZE, offs,
                           n0 + n1);
    }
    z63_regwindow_init(OBJECT(machine), sysmem, &s->blk15d8, "BLK-0x15D8",
                       Z63_BLK15D8_BASE, Z63_BLK15D8_SIZE,
                       z63_exs15d8_offsets,
                       ARRAY_SIZE(z63_exs15d8_offsets));
    memory_region_init_ram(&s->dspmem, NULL, "z63-dsp-mem",
                           Z63_DSPMEM_SIZE, &error_fatal);
    memory_region_add_subregion(sysmem, Z63_DSPMEM_BASE, &s->dspmem);
    for (unsigned i = 0; i < ARRAY_SIZE(z63_dspmem_more); i++) {
        g_autofree char *name = g_strdup_printf("z63-dsp-mem-%x",
                                                (unsigned)(z63_dspmem_more[i] >> 20));

        memory_region_init_ram(&s->dspmem_more[i], NULL, name,
                               Z63_DSPMEM_SIZE, &error_fatal);
        memory_region_add_subregion(sysmem, z63_dspmem_more[i],
                                    &s->dspmem_more[i]);
    }

    z63_regwindow_init(OBJECT(machine), sysmem, &s->dsp1b80, "DSP-0x1B800000",
                       Z63_DSP1B80_BASE, Z63_DSP1B80_SIZE,
                       z63_dsp1b80_offsets,
                       ARRAY_SIZE(z63_dsp1b80_offsets));
    for (size_t i = 0; i < ARRAY_SIZE(z63_dsp1c80); i++) {
        z63_regwindow_init(OBJECT(machine), sysmem, &s->dsp1c80[i],
                           z63_dsp1c80[i].name, z63_dsp1c80[i].base,
                           Z63_DSP1C80_SIZE, z63_dsp1c80_offsets,
                           ARRAY_SIZE(z63_dsp1c80_offsets));
    }
    /* Their mailboxes, and a boot message from each (nikon-z63-dspipc.h). */
    QEMU_BUILD_BUG_ON(ARRAY_SIZE(z63_dspipc) != ARRAY_SIZE(s->dsp1c80));
    z63_dspipc_init(OBJECT(machine), sysmem, s->gic, s->dsp1c80);

    s->storage.caps_stub = s->storage_caps_stub;
    z63_create_storage(&s->storage, OBJECT(machine), sysmem);
    z63_wlsd_init(OBJECT(machine), sysmem, s->gic, &s->wlsd_vendor);
    z63_regwindow_init(OBJECT(machine), sysmem, &s->dev199,
                       "ISP-APB-DEV-0x199", Z63_DEV199_BASE, Z63_DEV199_SIZE,
                       z63_dev199_offsets, ARRAY_SIZE(z63_dev199_offsets));
    QEMU_BUILD_BUG_ON(ARRAY_SIZE(z63_ispfam_devs) != ARRAY_SIZE(s->ispfam));
    z63_ispfam_init(OBJECT(machine), sysmem, s->ispfam);
    z63_regwindow_init_strided(OBJECT(machine), sysmem, &s->stream154c,
                               "STREAM154C", Z63_STRM_BASE, Z63_STRM_SIZE,
                               Z63_STRM_STRIDE, z63_strm_offsets,
                               ARRAY_SIZE(z63_strm_offsets));
    z63_regwindow_init(OBJECT(machine), sysmem, &s->tenc, "TENC",
                       Z63_TENC_BASE, Z63_TENC_SIZE, z63_tenc_offsets,
                       ARRAY_SIZE(z63_tenc_offsets));
    z63_regwindow_init(OBJECT(machine), sysmem, &s->tenc2, "TENC-2",
                       Z63_TENC2_BASE, Z63_TENC2_SIZE, z63_tenc2_offsets,
                       ARRAY_SIZE(z63_tenc2_offsets));
    z63_regwindow_init(OBJECT(machine), sysmem, &s->tdec, "TDEC",
                       Z63_TDEC_BASE, Z63_TDEC_SIZE, z63_tdec_offsets,
                       ARRAY_SIZE(z63_tdec_offsets));
    z63_regwindow_init(OBJECT(machine), sysmem, &s->tdec2, "TDEC-2",
                       Z63_TDEC2_BASE, Z63_TDEC2_SIZE, z63_tdec2_offsets,
                       ARRAY_SIZE(z63_tdec2_offsets));
    {
        /* One layout for both blocks; +0x58 is read as one 64-bit load
         * (0x40c74ef4), hence the 64-bit-capable ops. */
        uint16_t offs[Z63_YUVCOMP_NOFFS];
        size_t n = z63_yuvcomp_offsets(offs, ARRAY_SIZE(offs));

        z63_regwindow_init_ops(OBJECT(machine), sysmem, &s->yuvcomp,
                               "YUV-COMP", Z63_YUVCOMP_BASE,
                               Z63_YUVCOMP_SIZE, 0, offs, n,
                               &z63_regwindow_ops64);
        z63_regwindow_init_ops(OBJECT(machine), sysmem, &s->codecdec,
                               "CODEC-DECOMP", Z63_CODECDEC_BASE,
                               Z63_YUVCOMP_SIZE, 0, offs, n,
                               &z63_regwindow_ops64);
    }

    /* Display complex (see docs/display-registers.md). */
    z63_display_init(OBJECT(machine), sysmem, s->gic, &s->display);
    /* The consumer for that register file: see nikon-z63-scanout.h for the
     * register meanings and for what it refuses to do. */
    z63_scanout_init(&s->display, &s->scanout, s->scanout_dump,
                     s->scanout_live);

    /* HDMI transmitter: DDC/E-DDC master, packet slots, PHY page.
     * See docs/hdmi-registers.md. */
    z63_hdmi_init(OBJECT(machine), sysmem, &s->hdmi);

    /* DWC3 USB in device mode plus its EXS and PHY glue.
     * See docs/usb-registers.md. */
    z63_usb_init(OBJECT(machine), sysmem, &s->usb);
    /* The other end of the camera's USB port: a host, with -machine
     * usbip= in front. See nikon-z63-usbhost.h and nikon-z63-dwc3.h. */
    s->usbhost = g_new0(Z63UsbHost, 1);
    z63_usbhost_init(s->usbhost, s->usb.ctl, s->usbip, &error_fatal);
    if (!s->usb_cable_set && s->usbip) {
        s->usb_cable = true;
    }
    if (s->usb_cable) {
        error_report("Z63_USB: a USB cable is in (GPIO port 14 bit 10)");
    }
    /* EXS_USB3_TYPE_C_ASSIST, the 0x17a40000 block's line. */
    s->usb.assist_irq = qdev_get_gpio_in(s->gic, Z63_GIC_SPI(109));
    s->usb.ctl->trace = getenv("Z63_DWC3_TRACE") != NULL;
    /* EXS_USB3_TYPE_C_CONTROLLER, the DWC3's event interrupt. */
    s->usb.ctl->irq = qdev_get_gpio_in(s->gic, Z63_GIC_SPI(108));
    if (s->cfexpress && !s->z9_capture) {
        error_report("cfexpress=on needs z9-capture=on: the slot's PCIe port "
                     "is ../z9-qemu's adapter (nikon-z63-z9lab.h)");
        exit(1);
    }
    s->usb.cfexpress = s->cfexpress;

    /* The auxiliary pair, register set taken from the driver rather than
     * from the accesses that happened to have been seen. See
     * nikon-z63-aux.h, including why that set is wider than this block. */
    z63_regwindow_init_strided(OBJECT(machine), sysmem, &s->aux, "AUX",
                               Z63_AUX_BASE, Z63_AUX_SIZE, Z63_AUX_STRIDE,
                               z63_aux_offsets, ARRAY_SIZE(z63_aux_offsets));
    /* Its first words in each bank are the EXT_INT edge detector, which
     * is behaviour; see nikon-z63-extint.h. Then the MCU on top of it and
     * of the serial bus. */
    z63_extint_init(OBJECT(machine), sysmem, s->gic, &s->extint);
    z63_touch_init(&s->touch, &s->extint);
    /* The peer on the other end of instances 0/1: either the synthetic one
     * that answers at the transport level (nikon-z63-mcu.h), or the MCU's
     * own image, run on a Cortex-M4 beside the A53s (nikon-z63-stm32.h).
     * mcu-image= names the latter and replaces the former. */
    if (s->mcu_image) {
        z63_stm32_init(&s->real_mcu, OBJECT(machine), s->mcu_image, NULL,
                       &error_fatal);
        s->real_mcu_built = true;
        /* Its clock: running and set, by default (nikon-z63-stm32.h). */
        if (!z63_stm32_rtc_option(&s->real_mcu, s->mcu_rtc, &error_fatal)) {
            return;
        }
        /* The real MCU replaces the synthetic peer, and mcu-peer=on is only
         * a default: until this line the GPIO block's peer overlay answered
         * the EXPEED's port reads from an object nothing had initialised,
         * which is why mcu-image= on its own left the handshake pins
         * reading 0 no matter what the MCU was doing. */
        s->mcu_peer = false;
        /* Its buttons, released, and any held from the command line
         * (nikon-z63-mcukeys.h). */
        z63_mcukeys_init(&s->real_mcu);
        if (s->mcu_keys && *s->mcu_keys) {
            z63_mcukeys_set(&s->real_mcu, s->mcu_keys, &error_fatal);
        }
        /* mcu-pins=G7=1,C5=0 drives the MCU's own inputs, standing in for
         * the wires the EXPEED holds. Without it the MCU's floating inputs
         * read 0 and the handshake never starts. nikon-z63-stm32.h. */
        if (s->mcu_pins) {
            z63_stm32_pins(&s->real_mcu, s->mcu_pins, &error_fatal);
        }
        /* The link, if the wiring is declared: nikon-z63-stm32.h's SPI on
         * one side, this board's serial instances on the other. */
        if (s->mcu_spi_peer) {
            s->mcu_spi_link = g_new0(struct Z63McuSpiLink, Z63_STM32_SPI_N);
            z63_mcu_spi_peer_setup(s, s->mcu_spi_peer);
        }
        if (s->mcu_f1r3_keepalive_s && s->mcu_spi_link) {
            s->mcu_f1r3_timer =
                timer_new_ns(QEMU_CLOCK_VIRTUAL,
                             z63_mcu_f1r3_keepalive_tick, s);
            s->mcu_f1r3_due_ns = 0;   /* set once the real 0x0A has gone out */
            timer_mod(s->mcu_f1r3_timer,
                      qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                      (uint64_t)s->mcu_f1r3_keepalive_s *
                      NANOSECONDS_PER_SECOND);
            error_report("Z63_MCU_F1R3: mcu-f1r3-keepalive=%u s (DECLARED, "
                         "device_model=synthetic): the model feeds a family 1 "
                         "route 3 kind 0x0A frame on SPI1 every %u s, at the "
                         "first moment the MCU is waiting for one",
                         s->mcu_f1r3_keepalive_s, s->mcu_f1r3_keepalive_s);
        }
        /* The wires' other half: an MCU output pin changing level is an
         * edge into the EXPEED's EXT_INT block, which is what wakes that
         * side's tasks (z63_wires_pin_out). A wire that only moved the
         * readable bit would be a wire the firmware never notices. */
        s->real_mcu.pin_out = z63_wires_pin_out;
        s->real_mcu.pin_out_opaque = s;
        /* The top LCD: SPI2's data, and some of those pins
         * (nikon-z63-toplcd.h). */
        z63_toplcd_init(&s->toplcd, s->toplcd_live,
                        &s->real_mcu.gpio[Z63_TOPLCD_READY_PORT],
                        Z63_TOPLCD_READY_PIN);
        z63_stm32_spi_sink(&s->real_mcu, 1, z63_toplcd_byte, &s->toplcd);
    } else if (s->mcu_peer) {
        z63_mcu_init(&s->mcu, &s->sio, &s->extint);
    }
    if (s->mcu_image || s->mcu_peer) {
        qemu_input_handler_activate(
            qemu_input_handler_register(NULL, &z63_kbd_handler));
    }
    z63_audio_init(&s->audio, &s->sio, s->audio_codec);
    z63_sio_sinks(&s->sio, s->sio_sink);
    /* A synthetic lens on serial instance 3 and pins 41/58, powered and
     * detected through the real MCU when there is one (nikon-z63-lens.h). */
    if (s->lens_on) {
        if (s->sio.kick[Z63_LENS_SIO]) {
            error_report("lens=on: serial instance %u already has a peer",
                         Z63_LENS_SIO);
            exit(1);
        }
        z63_lens_init(&s->lens, &s->sio, &s->extint,
                      s->real_mcu_built ? &s->real_mcu : NULL);
        if (s->lens_replies) {
            z63_lens_set_replies(&s->lens, s->lens_replies, &error_fatal);
        }
    }

    /* The block named by the single runtime pointer at 0xa02e7b0c0. See
     * nikon-z63-vpipe-ctl.h. */
    z63_regwindow_init(OBJECT(machine), sysmem, &s->vpipe_ctl, "VPIPE-CTL",
                       Z63_VPCTL_BASE, Z63_VPCTL_SIZE, z63_vpipe_ctl_offsets,
                       ARRAY_SIZE(z63_vpipe_ctl_offsets));

    /* One five-instance family on a 0x40000 stride, bounded below by the
     * firmware's device table and above by the display controller. See
     * nikon-z63-blkfam.h. */
    z63_regwindow_init_strided(OBJECT(machine), sysmem, &s->blkfam, "BLK-FAM",
                               Z63_BLKFAM_BASE, Z63_BLKFAM_SIZE,
                               Z63_BLKFAM_STRIDE, z63_blkfam_offsets,
                               ARRAY_SIZE(z63_blkfam_offsets));

    /* The instances behind the runtime pointer array at 0xa02dc47xx. The
     * list is in nikon-z63-ispband.h and grows by one line per stop,
     * because the array is in BSS and cannot be enumerated statically. */
    for (size_t i = 0; i < ARRAY_SIZE(z63_ispband); i++) {
        z63_regwindow_init(OBJECT(machine), sysmem, &s->ispband[i],
                           z63_ispband[i].name, z63_ispband[i].base,
                           Z63_ISPBAND_SIZE, z63_ispband_offsets,
                           ARRAY_SIZE(z63_ispband_offsets));
        /* Dense: these two are register files the firmware fills with a
         * loop whose extent is an argument -- 0x40c23974 onward writes
         * base + 0x284 + 0x10k for k < W1. An enumerated set has a hole at
         * every k the immediates do not reach, and each hole is a false
         * stop. See the dense note in nikon-z63-regwindow.h. */
        s->ispband[i].dense = true;
    }

    /* The block behind the pointer slot at 0xa02dc3d88, same driver as the
     * AUX pair. See nikon-z63-blk1524.h. */
    z63_regwindow_init(OBJECT(machine), sysmem, &s->blk1524, "BLK-0x15240000",
                       Z63_BLK1524_BASE, Z63_BLK1524_SIZE,
                       z63_blk1524_offsets, ARRAY_SIZE(z63_blk1524_offsets));

    /* Devices 0x1cf and 0x1d0, a pair the firmware's device table names
     * together. See nikon-z63-dev1cf.h. */
    z63_regwindow_init_strided(OBJECT(machine), sysmem, &s->dev1cf,
                               "DEV-0x1CF", Z63_DEV1CF_BASE, Z63_DEV1CF_SIZE,
                               Z63_DEV1CF_STRIDE, z63_dev1cf_offsets,
                               ARRAY_SIZE(z63_dev1cf_offsets));

    /* The CODEC block, offsets read off the call sites of its generic
     * accessor pair. See nikon-z63-codec.h. */
    z63_regwindow_init(OBJECT(machine), sysmem, &s->codec, "CODEC",
                       Z63_CODEC_BASE, Z63_CODEC_SIZE, z63_codec_offsets,
                       ARRAY_SIZE(z63_codec_offsets));

    /* Devices 0x1cc, 0x1cd and 0x1ce, one table group with one register
     * set. See nikon-z63-dev1cc.h. */
    {
        /* The harvested set plus the eight channels' registers (the
         * comment above z63_dev1cc_chan_offsets). */
        size_t n0 = ARRAY_SIZE(z63_dev1cc_offsets);
        size_t n1 = ARRAY_SIZE(z63_dev1cc_chan_offsets);
        g_autofree uint16_t *offs = g_new(uint16_t, n0 + 8 * n1);

        memcpy(offs, z63_dev1cc_offsets, sizeof(z63_dev1cc_offsets));
        for (size_t ch = 0; ch < 8; ch++) {
            for (size_t k = 0; k < n1; k++) {
                offs[n0 + ch * n1 + k] = 0x1000 * (ch / 4) +
                                         0x400 * (ch % 4) +
                                         z63_dev1cc_chan_offsets[k];
            }
        }
        for (size_t i = 0; i < ARRAY_SIZE(z63_dev1cc); i++) {
            z63_regwindow_init(OBJECT(machine), sysmem, &s->dev1cc[i],
                               z63_dev1cc[i].name, z63_dev1cc[i].base,
                               Z63_DEV1CC_SIZE, offs, n0 + 8 * n1);
        }
    }

    /* Device 0x184's four channels. See nikon-z63-dev184.h. */
    {
        GArray *offs = g_array_new(false, false, sizeof(uint16_t));

        g_array_append_vals(offs, z63_dev184_offsets,
                            ARRAY_SIZE(z63_dev184_offsets));
        for (unsigned ch = 0; ch < Z63_DEV184_CHANNELS; ch++) {
            for (size_t r = 0; r < ARRAY_SIZE(z63_dev184_chan_ranges); r++) {
                for (unsigned o = z63_dev184_chan_ranges[r][0];
                     o <= z63_dev184_chan_ranges[r][1]; o += 4) {
                    uint16_t off = ch * Z63_DEV184_CHAN_STRIDE + o;

                    g_array_append_val(offs, off);
                }
            }
        }
        z63_regwindow_init(OBJECT(machine), sysmem, &s->dev184,
                           "DEV-0x184", Z63_DEV184_BASE, Z63_DEV184_SIZE,
                           (const uint16_t *)offs->data, offs->len);
        g_array_free(offs, true);
    }

    /*
     * The histogram RAM of device 0x1f9 (the resizer): sub_40C25C7C puts
     * 0x15420000 at descriptor +8 and 0x15c00000 at +16 (0xa02dc4888), and
     * sub_40C2662C copies the bins out of +16 -- 256 words, or three runs
     * of 256 at +0x000/+0x400/+0x800, each masked to 24 bits -- after the
     * RSZ E unit's frame end (nikon-z63-z9lab.h, z63-lv-frame-done). The
     * firmware only reads it. A RAM the unit fills, so the whole 0xc00 is
     * storage (dense, see nikon-z63-regwindow.h). DECLARED: nothing
     * computes the bins, so they read 0, an empty histogram.
     */
    z63_regwindow_init(OBJECT(machine), sysmem, &s->rszhist, "RSZ-HIST",
                       0x15c00000ULL, 0xc00, NULL, 0);
    s->rszhist.dense = true;

    /* ../z9-qemu's capture models, asked before the windows above where
     * they cover the same addresses. Opt-in; see nikon-z63-z9lab.h. */
    if (s->z9_capture &&
        !z63_z9lab_init(OBJECT(machine), s->gic, Z63_DRAM_SIZE, &s->dram,
                        &s->buffer_ext, s->cfexpress,
                        s->z9_capture_props, s->z9_capture_raw,
                        &error_fatal)) {
        return;
    }

    /* Register windows in 0x0e000000..0x0e210000 (see z63_win_read). The
     * gaps between them are deliberately left unmapped so an address in a
     * gap stops as unmapped rather than being absorbed into a bank. */
    {
        Z63Win *w = s->emio;
        unsigned i;

        w[0].name = "EMIO-E0"; w[0].base = Z63_EMIO_E0_BASE;
        w[0].size = Z63_EMIO_E0_SIZE; w[0].words = s->emio_e0_words;
        w[1].name = "EMIO-E1"; w[1].base = Z63_EMIO_E1_BASE;
        w[1].size = Z63_EMIO_E1_SIZE; w[1].words = s->emio_e1_words;
        w[2].name = "EMIO-E2"; w[2].base = Z63_EMIO_E2_BASE;
        w[2].size = Z63_EMIO_E2_SIZE; w[2].words = s->emio_e2_words;
        for (i = 0; i < 3; i++) {
            if (i == 1) {
                /* E1 is the HDMAC now: nikon-z63-hdmac.h, same storage. */
                continue;
            }
            memory_region_init_io(&w[i].region, OBJECT(machine), &z63_win_ops,
                                  &w[i], w[i].name, w[i].size);
            memory_region_add_subregion(sysmem, w[i].base, &w[i].region);
        }
    }
    z63_hdmac_init(OBJECT(machine), sysmem, s->gic, &s->hdmac,
                   s->emio_e1_words, &s->noc);
    z63_imu_init(&s->imu);
    z63_i2c_init(OBJECT(machine), sysmem, s->gic, &s->i2c, &z63_bus_endpoint,
                 s);
    s->sio.hdmac = &s->hdmac;

    /*
     * The 0x0c850000 and 0x16807000 banks are the two XDMAC controllers.
     * They used to be plain storage called PAIR-A and PAIR-B; the firmware's
     * own descriptors at 0xa0280d388 name their channels, register bases and
     * interrupts, and nikon-z63-xdmac.h has the evidence and the limits.
     */
    z63_xdmac_init(OBJECT(machine), sysmem, s->gic, &s->xdmac[0],
                   "XDMAC-PERI", Z63_PAIR_A_BASE, Z63_PAIR_A_SIZE, 0x10,
                   Z63_GIC_SPI(Z63_SPI_PERI_XDMAC_0), s->pair_a_words,
                   &s->noc, 1);
    z63_xdmac_init(OBJECT(machine), sysmem, s->gic, &s->xdmac[1],
                   "XDMAC-EXS", Z63_PAIR_B_BASE, Z63_PAIR_B_SIZE, 0x1010,
                   Z63_GIC_SPI(Z63_SPI_EXS_XDMAC_0), s->pair_b_words,
                   &s->noc, 2);

    /* Video pipeline register array (see z63_vpipe_read). */
    memory_region_init_io(&s->vpipe_region, OBJECT(machine), &z63_vpipe_ops, s,
                          "z63-video-pipeline", Z63_VPIPE_SIZE);
    memory_region_add_subregion(sysmem, Z63_VPIPE_BASE, &s->vpipe_region);
    /* Its NoC windows, and the graphics engine that reaches DRAM through
     * them; nikon-z63-noc.h has why the windows are provisioned here. */
    s->noc.words = s->vpipe;
    s->noc.base = Z63_VPIPE_BASE;
    s->noc.size = Z63_VPIPE_SIZE;
    if (s->noc_windows) {
        z63_noc_provision(&s->noc);
        error_report("Z63: NoC bus windows provisioned (../z9-qemu's "
                     "hypothesis: 128 MiB, 512 MiB for groups 1/2/15, 1 GiB "
                     "for 16) -- a declared choice standing in for the "
                     "loader's unmeasured setup; -machine noc-windows=off "
                     "disables it");
    }
    z63_gfx_init(OBJECT(machine), sysmem, &s->gfx, &s->noc);
    s->gfx.skip_unmodelled = s->gfx_skip_unmodelled;

    /* Five sibling blocks, one subregion per instance (see z63_sib_read).
     * The region spans the whole family so an access between instances
     * reaches the model and stops with a PC, rather than landing in the
     * unassigned pool where the address would still be reported but the
     * block would not. */
    memory_region_init_io(&s->sib_region, OBJECT(machine), &z63_sib_ops, s,
                          "z63-sibling-blocks",
                          (uint64_t)Z63_BLK_INST * Z63_BLK_STRIDE);
    memory_region_add_subregion(sysmem, Z63_BLK_BASE, &s->sib_region);

    /* Driver upload window (see z63_upk_read). */
    memory_region_init_io(&s->upk_region, OBJECT(machine), &z63_upk_ops, s,
                          "z63-upload-window", Z63_UPK_SIZE);
    memory_region_add_subregion(sysmem, Z63_UPK_BASE, &s->upk_region);

    /* Load the decrypted factory eg image. The file starts with the EL3
     * reset code; on the real camera it lands at 0x40160000 (the boot ROM
     * writes the 0x40000000 header itself). The copy is done by hand into
     * the RAM window -- see the note by z63_boot_header -- so that the
     * header and the per-CPU redistributor table the boot ROM patches in
     * afterwards are not undone by the ROM loader's reset. */
    if (machine->firmware) {
        gchar *buf = NULL;
        gsize len = 0;
        GError *err = NULL;
        uint8_t *ram = memory_region_get_ram_ptr(&s->rom);

        if (!g_file_get_contents(machine->firmware, &buf, &len, &err)) {
            error_report("Z63: cannot read RTOS image '%s': %s",
                         machine->firmware, err->message);
            exit(1);
        }
        if (len > Z63_ROM_SIZE - (Z63_IMAGE_LOAD_BASE - Z63_IMAGE_WINDOW_BASE)) {
            error_report("Z63: image '%s' (%zu bytes) does not fit the window",
                         machine->firmware, (size_t)len);
            exit(1);
        }
        error_report("Z63: virtual SoC identity at 0x%08" PRIx64 ": "
                     "revision=%u chip-id=%u (declared board choice, "
                     "not measured -- override with -machine soc-revision=N)",
                     (uint64_t)Z63_TOP_BASE, s->soc_revision, s->soc_chip_id);

        memcpy(ram + (Z63_IMAGE_LOAD_BASE - Z63_IMAGE_WINDOW_BASE), buf, len);
        error_report("Z63: loaded %zu bytes at 0x%08" PRIx64
                     ", entry rvbar=0x%08" PRIx64,
                     (size_t)len, (uint64_t)Z63_IMAGE_LOAD_BASE,
                     (uint64_t)Z63_IMAGE_ENTRY);

        /*
         * The loader band, 0x40000000-0x40160000.
         *
         * With -machine loader=<file> this is the body's own content and the
         * boot header comes with it. Without it the band is zeros and only
         * the synthesised 0x40-byte header stands in -- which is enough to
         * boot the image but not enough to call into the band, because the
         * image's boot-ROM service page does exactly that.
         */
        if (s->loader_file) {
            gchar *lbuf = NULL;
            gsize llen = 0;
            GError *lerr = NULL;
            const size_t want = Z63_IMAGE_LOAD_BASE - Z63_IMAGE_WINDOW_BASE;

            if (!g_file_get_contents(s->loader_file, &lbuf, &llen, &lerr)) {
                error_report("Z63: cannot read loader '%s': %s",
                             s->loader_file, lerr->message);
                exit(1);
            }
            if (llen != want && llen < want) {
                error_report("Z63: loader '%s' is %zu bytes; needs either "
                             "exactly 0x%zx or a dump of the window from "
                             "0x40000000 that is at least that long",
                             s->loader_file, (size_t)llen, want);
                exit(1);
            }
            if (memcmp(lbuf, z63_boot_header, sizeof(z63_boot_header)) != 0) {
                error_report("Z63: loader '%s' disagrees with the boot header "
                             "this board synthesises; the file is from a "
                             "different build or is not a dump of "
                             "0x40000000. Refusing to guess which is right.",
                             s->loader_file);
                exit(1);
            }
            memcpy(ram, lbuf, want);
            g_free(lbuf);
            error_report("Z63: loaded the loader band 0x%08" PRIx64
                         "-0x%08" PRIx64 " from '%s' (header matches)",
                         (uint64_t)Z63_IMAGE_WINDOW_BASE,
                         (uint64_t)Z63_IMAGE_LOAD_BASE, s->loader_file);
        } else {
            /* Boot ROM patches, applied after the copy (see above). */
            memcpy(ram, z63_boot_header, sizeof(z63_boot_header));
            error_report("Z63: no -machine loader=<file>: 0x%08" PRIx64
                         "-0x%08" PRIx64 " reads as zeros and only the "
                         "0x%zx-byte boot header stands in",
                         (uint64_t)Z63_IMAGE_WINDOW_BASE,
                         (uint64_t)Z63_IMAGE_LOAD_BASE,
                         sizeof(z63_boot_header));
        }

        /* The loader's "Program Load" step -- see z63_image_in_dram. */
        if (s->image_in_dram) {
            uint8_t *dram = memory_region_get_ram_ptr(&s->dram);

            for (size_t i = 0; i < ARRAY_SIZE(z63_image_in_dram); i++) {
                const Z63ImagePlacement *w = &z63_image_in_dram[i];
                uint64_t img_off = w->va - Z63_IMAGE_LOAD_BASE;
                uint64_t n = w->len;

                if (w->va < Z63_IMAGE_LOAD_BASE || img_off >= len) {
                    error_report("Z63: image window 0x%08" PRIx64 " is not "
                                 "inside this image -- not placed",
                                 w->va);
                    continue;
                }
                if (img_off + n > len) {
                    n = len - img_off;
                }
                if (w->pa < Z63_DRAM_BASE ||
                    w->pa + n > Z63_DRAM_BASE + Z63_DRAM_SIZE) {
                    error_report("Z63: DRAM destination 0x%09" PRIx64
                                 " is outside the modelled window -- "
                                 "not placed", w->pa);
                    continue;
                }
                memcpy(dram + (w->pa - Z63_DRAM_BASE), buf + img_off, n);
                error_report("Z63: placed image VA 0x%08" PRIx64 "+0x%" PRIx64
                             " at PA 0x%09" PRIx64 " (the loader's job; the "
                             "firmware's initial page tables map it there)",
                             w->va, n, w->pa);
            }
        }
        g_free(buf);
        /* Written into the backing, not through the address space: the
         * window is a ROM device now, so an address-space write would be a
         * guest write to NOR and would stop the machine. It is also the
         * truthful shape -- on the body this table is part of the flashed
         * image or comes from RAM; nothing writes NOR at run time. */
        for (int i = 0; i < num_cpu; i++) {
            uint64_t typer_addr = Z63_GIC_REDIST_BASE + (uint64_t)i * 0x20000
                                  + 0x14;
            uint64_t typer_le = cpu_to_le64(typer_addr);

            memcpy(ram + (Z63_CPU_TABLE_ADDR - Z63_IMAGE_WINDOW_BASE) + i * 8,
                   &typer_le, sizeof(typer_le));
        }
    } else {
        error_report("Z63: -bios <<eg-image.bi>> is required");
        exit(1);
    }

    if (s->movie_out && *s->movie_out) {
        z63_movie_init(&s->movie, s->movie_out);
        /* Replay the command line's held keys after the MCU has its own
         * boot report, so -machine mcu-keys=lever=video:movie starts the
         * sink exactly as a later qom-set would. */
        z63_movie_keys(&s->movie, s->mcu_keys);
    }

    /*
     * The missing loader band's retained byte.  z63_machine_init has already
     * placed the image; this address is above every placement and is never
     * touched by the firmware before 0x40d6f7f0 reads it.
     */
    if (s->body_resume) {
        uint8_t *dram = memory_region_get_ram_ptr(&s->dram);

        dram[Z63_LOADER_BOOT_FLAG - Z63_DRAM_BASE] = 1;
        error_report("Z63_BOOT: body-resume=on -- GPIO port 3 bit 6 high and "
                     "the loader's retained byte at 0x%09" PRIx64 " = 1; "
                     "the RTOS takes the resume path that starts LinuxMa",
                     Z63_LOADER_BOOT_FLAG);
    }
}
