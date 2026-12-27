// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"


bool z63_li_dtb_matches_window(const void *dtb)
{
    int node = -1;

    while ((node = fdt_next_node(dtb, node, NULL)) >= 0) {
        const char *name = fdt_get_name(dtb, node, NULL);
        const fdt32_t *reg;
        int len;

        if (name == NULL || strncmp(name, "memory@", 7) != 0) {
            continue;
        }
        reg = fdt_getprop(dtb, node, "reg", &len);
        if (reg == NULL || len < 16) {
            continue;
        }
        /* Two 64-bit cells, big endian: base then size. */
        if (((uint64_t)fdt32_to_cpu(reg[0]) << 32 | fdt32_to_cpu(reg[1]))
              == Z63_LI_MEM_BASE &&
            ((uint64_t)fdt32_to_cpu(reg[2]) << 32 | fdt32_to_cpu(reg[3]))
              == Z63_LI_MEM_SIZE) {
            return true;
        }
    }
    return false;
}


void z63_load_li(NikonZ63State *s)
{
    g_autofree char *file = NULL;
    GError *err = NULL;
    gsize len = 0;
    const uint8_t *img;
    const uint8_t *kernel = NULL, *initrd = NULL;
    const uint8_t *dtb[Z63_LI_MEMBER_MAX];
    size_t kernel_len = 0, initrd_len = 0;
    size_t dtb_len[Z63_LI_MEMBER_MAX];
    unsigned ndtb = 0, pick = Z63_LI_MEMBER_MAX;
    uint32_t count;

    if (s->li_image == NULL) {
        return;
    }
    if (!g_file_get_contents(s->li_image, &file, &len, &err)) {
        error_report("Z63_LI: cannot read '%s': %s", s->li_image, err->message);
        exit(1);
    }
    img = (const uint8_t *)file;
    if (len < 0x30 || memcmp(img, "NISI", 4) != 0) {
        error_report("Z63_LI: '%s' does not start with a NISI header",
                     s->li_image);
        exit(1);
    }
    count = ldl_le_p(img + 0x10);
    if (count == 0 || count > Z63_LI_MEMBER_MAX ||
        0x20 + (uint64_t)count * 16 > len) {
        error_report("Z63_LI: '%s' declares %u members, which does not fit a "
                     "%zu-byte file", s->li_image, count, (size_t)len);
        exit(1);
    }

    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *e = img + 0x20 + (size_t)i * 16;
        uint32_t first = ldl_le_p(e);
        uint32_t blocks = ldl_le_p(e + 4);
        uint64_t bytes = ldq_le_p(e + 8);
        uint64_t off = (uint64_t)first << Z63_LI_BLOCK_SHIFT;
        const uint8_t *p;

        if (bytes == 0 || off > len || bytes > len - off ||
            blocks != DIV_ROUND_UP(bytes, 1U << Z63_LI_BLOCK_SHIFT)) {
            error_report("Z63_LI: member %u contradicts its own directory "
                         "entry (block %#x, %u blocks, %" PRIu64 " bytes) in a "
                         "%zu-byte file", i, first, blocks, bytes, (size_t)len);
            exit(1);
        }
        p = img + off;

        if (bytes >= 2 && p[0] == 0x1f && p[1] == 0x8b) {
            initrd = p;
            initrd_len = bytes;
        } else if (bytes >= 8 && ldl_be_p(p) == 0xd00dfeed) {
            dtb[ndtb] = p;
            dtb_len[ndtb] = bytes;
            ndtb++;
        } else if (bytes >= 0x3c && memcmp(p + 0x38, "ARM\x64", 4) == 0) {
            kernel = p;
            kernel_len = bytes;
        } else {
            error_report("Z63_LI: member %u (%" PRIu64 " bytes, starting %02x "
                         "%02x %02x %02x) is neither an arm64 Image, a gzip "
                         "initramfs nor a device tree",
                         i, bytes, p[0], p[1], p[2], p[3]);
            exit(1);
        }
    }

    if (kernel == NULL || initrd == NULL || ndtb == 0) {
        error_report("Z63_LI: '%s' has kernel=%s initramfs=%s dtb=%u, and all "
                     "three are needed", s->li_image,
                     kernel ? "yes" : "no", initrd ? "yes" : "no", ndtb);
        exit(1);
    }

    for (unsigned i = 0; i < ndtb; i++) {
        if (z63_li_dtb_matches_window(dtb[i])) {
            if (pick != Z63_LI_MEMBER_MAX) {
                error_report("Z63_LI: two device trees both declare the "
                             "0x%" PRIx64 " window; refusing to choose",
                             (uint64_t)Z63_LI_MEM_BASE);
                exit(1);
            }
            pick = i;
        }
    }
    if (pick == Z63_LI_MEMBER_MAX) {
        error_report("Z63_LI: none of the %u device trees declares a memory@ "
                     "window of 0x%" PRIx64 " bytes at 0x%" PRIx64
                     " -- this container does not match this firmware",
                     ndtb, (uint64_t)Z63_LI_MEM_SIZE,
                     (uint64_t)Z63_LI_MEM_BASE);
        exit(1);
    }

    /* Patch the chosen tree in a scratch buffer, then hand both the buffer
     * and the payload members to the ROM loader, which copies them into RAM
     * as the machine resets. */
    {
        g_autofree uint8_t *buf = g_malloc0(Z63_LI_DTB_RESERVE);
        const uint64_t ir_end = Z63_LI_INITRD_ADDR + initrd_len;
        int rc, node;
        bool had_console;

        rc = fdt_open_into(dtb[pick], buf, Z63_LI_DTB_RESERVE);
        if (rc != 0) {
            error_report("Z63_LI: fdt_open_into on the %zu-byte device tree: "
                         "%s", dtb_len[pick], fdt_strerror(rc));
            exit(1);
        }
        node = fdt_path_offset(buf, "/chosen");
        if (node < 0) {
            error_report("Z63_LI: device tree has no /chosen node to put the "
                         "initramfs range in");
            exit(1);
        }
        rc = fdt_setprop_u64(buf, node, "linux,initrd-start",
                             Z63_LI_INITRD_ADDR);
        if (rc == 0) {
            rc = fdt_setprop_u64(buf, node, "linux,initrd-end", ir_end);
        }
        if (rc != 0) {
            error_report("Z63_LI: cannot set the initramfs range on /chosen: "
                         "%s", fdt_strerror(rc));
            exit(1);
        }

        node = fdt_node_offset_by_compatible(buf, -1, "nikon,nkj-uart");
        if (node < 0) {
            error_report("Z63_LI: device tree has no nikon,nkj-uart node, so "
                         "the serial driver's console flag cannot be cleared");
            exit(1);
        }
        had_console = fdt_getprop(buf, node, "console", NULL) != NULL;
        if (had_console) {
            rc = fdt_delprop(buf, node, "console");
            if (rc != 0) {
                error_report("Z63_LI: cannot remove the console property "
                             "from nikon,nkj-uart: %s", fdt_strerror(rc));
                exit(1);
            }
        }
        fdt_pack(buf);

        rom_add_blob_fixed("z63-li-kernel", kernel, kernel_len,
                           Z63_LI_KERNEL_ADDR);
        rom_add_blob_fixed("z63-li-initrd", initrd, initrd_len,
                           Z63_LI_INITRD_ADDR);
        rom_add_blob_fixed("z63-li-dtb", buf, fdt_totalsize(buf),
                           Z63_LI_DTB_ADDR);

        s->li_kernel_addr = Z63_LI_KERNEL_ADDR;
        s->li_dtb_addr = Z63_LI_DTB_ADDR;
        s->li_ready = true;

        error_report("Z63_LI: from '%s': kernel %zu bytes at 0x%" PRIx64
                     ", initramfs %zu bytes at 0x%" PRIx64
                     ", device tree %u bytes at 0x%" PRIx64
                     " (console property %s, initrd range %#" PRIx64
                     "-%#" PRIx64 ")",
                     s->li_image, kernel_len, (uint64_t)Z63_LI_KERNEL_ADDR,
                     initrd_len, (uint64_t)Z63_LI_INITRD_ADDR,
                     fdt_totalsize(buf), (uint64_t)Z63_LI_DTB_ADDR,
                     had_console ? "removed" : "was already absent",
                     (uint64_t)Z63_LI_INITRD_ADDR, ir_end);
    }
}


/*
 * The hand-off touches another vCPU's register state, so it has to run in
 * that vCPU's own context. At machine reset that was free -- nothing was
 * executing. Now that it can fire from a timer while the RTOS is running
 * (see z63_li_wait_tick) it must go through async_run_on_cpu, exactly as
 * the mailbox release path does. Writing env.pc from the timer thread
 * instead produced a core fetching from 0x200: the state landed while the
 * vCPU was elsewhere and was partly overwritten.
 */
void z63_cpu3_handoff_on_cpu(CPUState *cs, run_on_cpu_data data)
{
    NikonZ63State *s = data.host_ptr;
    ARMCPU *cpu = ARM_CPU(cs);

    error_report("Z63_LI_BOOT: handing CPU3 to the LI payload at 0x%"
                 PRIx64 " (dtb at 0x%" PRIx64 ") -- a labelled stand-in "
                 "for the boot ROM's RTOS->Linux hand-off",
                 s->cpu3_entry, s->li_dtb_addr);

    /* arm64 Linux boot protocol: x0 = DTB physical address, x1..x3 = 0. */
    cpu->env.xregs[0] = s->li_dtb_addr;
    cpu->env.xregs[1] = 0;
    cpu->env.xregs[2] = 0;
    cpu->env.xregs[3] = 0;

    /* Configure the EL3 control state as a firmware stage would and drop
     * the vCPU to EL1h with DAIF masked (the arm64 boot protocol). This
     * replaces the mask ROM's release path (service 0x082013e0, called
     * from the RTOS's Linux loader at 0x40c9ce30) which is unavailable. */
    arm_emulate_firmware_reset(cs, 1);

    /* The same ROM service also hands the non-secure core its interrupts. */
    z63_gic_release_ppis_to_nonsecure(3);

    cpu->env.pc = s->cpu3_entry;
    cpu->power_state = PSCI_ON;
    cs->halted = false;
    s->release_status |= 1U << 3;
}


void z63_cpu3_handoff(NikonZ63State *s, int num_cpu)
{
    async_run_on_cpu(CPU(s->cpu[3]), z63_cpu3_handoff_on_cpu,
                     RUN_ON_CPU_HOST_PTR(s));
    (void)num_cpu;
}


/*
 * The RTOS's own release of the Linux core. The image carries the ROM
 * service page it calls (0x40195000, copied to WorkSRAM at 0x08201000 by
 * sub_40D710DC), and the entry that releases CPU3 -- 0x401953e0, run at
 * 0x082013e0 -- is four instructions: write 0x00010001 to 0x0d151404,
 * then SEV. Its caller is the Linux loader at 0x40c9ce60, which has just
 * put the kernel entry in x2 and the DTB in x0.
 *
 * So the register is the release. The core it starts is whatever the ROM
 * would have started, which this board takes to be the same hand-off the
 * stand-in performs -- the one thing the stand-in cannot know is *when*,
 * and the firmware has just said when.
 */
void z63_release_cpu3_from_mailbox(NikonZ63State *s)
{
    if (!s->li_ready || !s->cpu3_entry) {
        static bool named;

        if (!named) {
            error_report("Z63_RELEASE CPU3: the firmware wrote the release "
                         "register 0x0d151404, but no LI payload is placed "
                         "(-machine li-image=) so there is nothing to start. "
                         "The write is recorded and ignored.");
            named = true;
        }
        return;
    }
    if (s->release_status & (1U << 3)) {
        return;                 /* already running: one release is enough */
    }
    error_report("Z63_RELEASE CPU3: the firmware's own ROM service "
                 "(0x082013e0) wrote the release register 0x0d151404 -- "
                 "handing CPU3 to the LI payload at 0x%" PRIx64 ". This is "
                 "the body's hand-off, not the -machine stand-in.",
                 s->cpu3_entry);
    z63_cpu3_handoff(s, 4);
}


/*
 * Wait for the RTOS to publish the share_mem directory, then hand CPU3 to
 * Linux. See the note by Z63_SHARE_MEM_BASE for why this is not done at
 * reset any more. Polling is the whole mechanism: it reads eight bytes of
 * guest DRAM every 10 ms of virtual time and changes nothing until the
 * firmware has written them.
 */
void z63_li_wait_tick(void *opaque)
{
    NikonZ63State *s = opaque;
    MachineState *machine = MACHINE(s);
    uint8_t hdr[8] = { 0 };

    if (s->release_status & (1U << 3)) {
        return;                 /* the firmware released CPU3 itself */
    }
    cpu_physical_memory_read(Z63_SHARE_MEM_BASE + 8, hdr, sizeof(hdr));
    if (memcmp(hdr, "MASTER", 7) != 0) {
        timer_mod(s->li_wait_timer,
                  qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                  Z63_SHARE_MEM_POLL_NS);
        return;
    }
    error_report("Z63_LI_BOOT: the RTOS has published share_mem's directory "
                 "at 0x%09" PRIx64 " (\"MASTER\" header present) -- handing "
                 "CPU3 to Linux now. Waiting for this is what keeps "
                 "LaMainApp's CIpcPorting_Initialize from failing; see the "
                 "note by Z63_SHARE_MEM_BASE.",
                 (uint64_t)Z63_SHARE_MEM_BASE);
    z63_cpu3_handoff(s, machine->smp.cpus);
}


static bool z63_get_domains(Object *obj, Error **errp)
{
    return NIKON_Z63(obj)->reset_domains;
}

static void z63_set_domains(Object *obj, bool value, Error **errp)
{
    NIKON_Z63(obj)->reset_domains = value;
}

static void z63_reset_domains(NikonZ63State *s)
{
    uint8_t *dram = memory_region_get_ram_ptr(&s->dram);
    uint8_t *rom = memory_region_get_ram_ptr(&s->rom);
    uint8_t *sram = memory_region_get_ram_ptr(&s->work_sram);

    if (!s->boot_sram) {
        s->boot_sram = g_memdup2(sram, Z63_WORK_SRAM_SIZE);
        return;
    }
    /* The loader stages these windows only at machine creation. Retain
     * the body flag and external buffer, drop the RTOS and its page tables. */
    uint8_t flag = dram[Z63_LOADER_BOOT_FLAG - Z63_DRAM_BASE];
    memset(dram, 0, Z63_DRAM_SIZE);
    dram[Z63_LOADER_BOOT_FLAG - Z63_DRAM_BASE] = flag;
    memcpy(sram, s->boot_sram, Z63_WORK_SRAM_SIZE);
    memset(memory_region_get_ram_ptr(&s->mailbox), 0, Z63_MAILBOX_SIZE);
    memset(s->gpio_config, 0, sizeof(s->gpio_config));
    memset(s->gpio_poll_count, 0, sizeof(s->gpio_poll_count));
    memset(s->reset_word, 0, sizeof(s->reset_word));
    s->release_status = 0;
    s->cpustat_last = 0;
    if (s->image_in_dram) {
        for (size_t i = 0; i < ARRAY_SIZE(z63_image_in_dram); i++) {
            const Z63ImagePlacement *w = &z63_image_in_dram[i];
            memcpy(dram + (w->pa - Z63_DRAM_BASE),
                   rom + (w->va - Z63_IMAGE_WINDOW_BASE), w->len);
        }
    }
    error_report("Z63_RESET epoch=%u retained=%u", ++s->reset_epoch, flag);
}

void z63_machine_reset(MachineState *machine, ResetType type)
{
    NikonZ63State *s = NIKON_Z63(machine);

    if (s->reset_domains) {
        z63_reset_domains(s);
    }
    qemu_devices_reset(type);
    if (s->reset_domains && s->reset_epoch) {
        for (unsigned i = 0; i < machine->smp.cpus; i++) {
            cpu_reset(CPU(s->cpu[i]));
        }
        error_report("Z63_RESET cpu0=0x%" PRIx64, s->cpu[0]->env.pc);
    }
    if (!(s->li_ready && s->cpu3_entry != 0 && machine->smp.cpus > 3)) {
        return;
    }
    if (!s->li_wait_ipc) {
        z63_cpu3_handoff(s, machine->smp.cpus);
        return;
    }
    if (!s->li_wait_timer) {
        s->li_wait_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL,
                                        z63_li_wait_tick, s);
    }
    error_report("Z63_LI_BOOT: holding CPU3 until the RTOS publishes "
                 "share_mem's directory at 0x%09" PRIx64 ". Linux reaches "
                 "userspace in about 3 s and the emulated RTOS needs far "
                 "longer, so starting it at reset loses a race the body "
                 "never has. -machine li-wait-ipc=off starts it at once.",
                 (uint64_t)Z63_SHARE_MEM_BASE);
    timer_mod(s->li_wait_timer,
              qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + Z63_SHARE_MEM_POLL_NS);
}


void z63_prop_get_cpu3_entry(Object *obj, Visitor *v, const char *name,
                                    void *opaque, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);
    uint64_t value = s->cpu3_entry;

    visit_type_uint64(v, name, &value, errp);
}


void z63_prop_set_cpu3_entry(Object *obj, Visitor *v, const char *name,
                                    void *opaque, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);
    uint64_t value;

    if (!visit_type_uint64(v, name, &value, errp)) {
        return;
    }
    s->cpu3_entry = value;
}


void z63_machine_class_init(ObjectClass *oc, const void *data)
{
    MachineClass *mc = MACHINE_CLASS(oc);
    static const char * const valid_cpu_types[] = {
        ARM_CPU_TYPE_NAME("cortex-a53"),
        NULL,
    };

    mc->desc = "Nikon Z 6III RTOS research machine (TCG, GICv3, experimental)";
    mc->init = z63_init;
    mc->reset = z63_machine_reset;
    mc->default_cpu_type = ARM_CPU_TYPE_NAME("cortex-a53");
    mc->valid_cpu_types = valid_cpu_types;
    mc->max_cpus = 8;
    mc->default_cpus = Z63_NUM_CPU; /* EXPEED 7: 4-core cluster (DTB cpu@3) */
    mc->ignore_memory_transaction_failures = false;
    mc->no_cdrom = 1;
    mc->no_floppy = 1;
    mc->no_parallel = 1;
    mc->default_ram_size = Z63_DRAM_SIZE;
    /* 4 KiB pages, unless mcu-image= puts the body MCU beside the A53s: its
     * Cortex-M4 asks for 1 KiB (target/arm/cpu.c, the MPU branch) and the
     * page size cannot be lowered once cpu_exec_init_all() has fixed it --
     * which happens while the machine is created, before any -machine
     * property is applied. So the choice has to be made here, and 1 KiB is
     * the size an arm board that states nothing gets anyway. */
    mc->minimum_page_bits = 10;

    object_class_property_add(oc, "soc-revision", "uint8",
                              z63_prop_get_soc_revision,
                              z63_prop_set_soc_revision, NULL, NULL);
    object_class_property_set_description(oc, "soc-revision",
        "Virtual silicon revision nibble (bits 28..31) reported by the TOP "
        "identity word at 0x0d150000. Not measured from hardware.");
    object_class_property_add(oc, "soc-chip-id", "uint8",
                              z63_prop_get_soc_chip_id,
                              z63_prop_set_soc_chip_id, NULL, NULL);
    object_class_property_set_description(oc, "soc-chip-id",
        "Virtual chip id (bits 0..4) reported by the TOP identity word at "
        "0x0d150000. Not measured from hardware.");
    object_class_property_add_str(oc, "li-image",
                                  z63_prop_get_li_image,
                                  z63_prop_set_li_image);
    object_class_property_set_description(oc, "li-image",
        "The <li-image.bi> container to place in the Linux window at reset. "
        "Members are identified by content and the device tree is patched "
        "with the initramfs range before it is written; no CPU is started. "
        "Nothing is fabricated: an unrecognised container is a fatal error.");
    object_class_property_add(oc, "gpio-input-level", "uint64",
                              z63_prop_get_gpio_input,
                              z63_prop_set_gpio_input, NULL, NULL);
    object_class_property_set_description(oc, "gpio-input-level",
        "Answer every GPIO bank's input register (+0x010) with this word "
        "instead of what the guest last wrote. A measurement knob, not a "
        "model: the real values are per pin and are not known here. Use it "
        "to find out whether an input this board holds at zero is gating "
        "something, then replace it with the pin's actual value. Unset by "
        "default, which keeps the previous behaviour exactly.");
    object_class_property_add_str(oc, "snor-user", z63_prop_get_snor_user,
                                  z63_prop_set_snor_user);
    object_class_property_set_description(oc, "snor-user",
        "A 0x2680000-byte image for the serial NOR beyond the firmware "
        "(0x45980000-0x48000000, SNOR_USER). Those partitions hold "
        "factory-written per-unit bodies that are in no firmware package, so "
        "without this the region reads as zeros and the readers reject every "
        "body. z63-tools/snor_user_input.py builds the minimum the firmware's "
        "own validator checks -- four bytes of `ENDM` per partition trailer "
        "and nothing else, which is framing and not calibration. "
        "z63-tools/snor_user_extract.py instead takes the real content out "
        "of a full NOR dump, which is per-unit data from a particular body. "
        "This board cannot tell the two apart; the tools record which.");
    object_class_property_add_str(oc, "nand", z63_prop_get_nand,
                                  z63_prop_set_nand);
    object_class_property_set_description(oc, "nand",
        "A file to be the NAND chip on the controller at 0x17800000: "
        "1024 blocks of 64 pages of 2048 + 64 bytes (0x8400000 bytes). An "
        "empty or missing file is created erased. Program and erase are "
        "written back, so what the firmware stores there survives the run. "
        "Without it the chip is erased at every start -- a chip as it leaves "
        "the factory, not this body's, which the firmware's store treats as "
        "holding nothing yet. nikon-z63-nand.h has the layout and what is a "
        "declared choice.");
    object_class_property_add_bool(oc, "noc-windows",
                                   z63_prop_get_noc_windows,
                                   z63_prop_set_noc_windows);
    object_class_property_set_description(oc, "noc-windows",
        "Provision the NoC bus windows at reset (start and size of each DMA "
        "aperture), which the loader sets on the body and the RTOS only "
        "reads back. The values are ../z9-qemu's hypothesis for the same "
        "SoC, not measurements; see nikon-z63-noc.h. On by default.");
    object_class_property_add_str(oc, "scanout-dump",
                                  z63_prop_get_scanout_dump,
                                  z63_prop_set_scanout_dump);
    object_class_property_set_description(oc, "scanout-dump",
        "Write the composed scanout frame to this file as a binary PPM about "
        "once a second -- a host-side debugging aid for builds without a "
        "window or screendump. Nothing the guest observes changes.");
    object_class_property_add_str(oc, "scanout-live",
                                  z63_prop_get_scanout_live,
                                  z63_prop_set_scanout_live);
    object_class_property_set_description(oc, "scanout-live",
        "Keep the composed scanout frame, every frame, in this file for a "
        "viewer in another process to map (layout in nikon-z63-scanout.h; "
        "the z63ui repository reads it). Host-side only, like scanout-dump.");
    object_class_property_add_str(oc, "toplcd-live",
                                  z63_prop_get_toplcd_live,
                                  z63_prop_set_toplcd_live);
    object_class_property_set_description(oc, "toplcd-live",
        "Keep what the top LCD shows -- the 128x128 panel the real MCU "
        "drives over SPI2 -- in this file, in scanout-live's layout "
        "(nikon-z63-toplcd.h). Needs mcu-image=. Host-side only.");
    object_class_property_add_bool(oc, "mcu-camctl-reply",
                                   z63_prop_get_camctl, z63_prop_set_camctl);
    object_class_property_set_description(oc, "mcu-camctl-reply",
        "Answer the camera controller's start-up mode command (MCU family 9 "
        "kind 2) with a completion (kind 3). Off by default: without it the "
        "controller times out (camera error 0x34, Err on screen) but the "
        "menu works; with it there is no Err but the GUI waits for live "
        "view. See nikon-z63-mcu.h.");
    object_class_property_add_bool(oc, "mcu-capture-sync",
                                   z63_prop_get_capsync,
                                   z63_prop_set_capsync);
    object_class_property_set_description(oc, "mcu-capture-sync",
        "Answer CAPCOM's capture-sync request (GPIO port 3 bit 12) with a "
        "completion edge on EXT_INT_7 100 us later, as ../z7-qemu's test "
        "peer does; without it live view's start times out. Synthetic, off "
        "by default. See nikon-z63-mcu.h.");
    object_class_property_add_bool(oc, "z9-capture",
                                   z63_prop_get_z9_capture,
                                   z63_prop_set_z9_capture);
    object_class_property_set_description(oc, "z9-capture",
        "Put ../z9-qemu's capture models (sensor-interface events, ISP "
        "configuration, engines, statistics, RAW pipeline) in front of this "
        "board's register windows in 0x15000000..0x160fffff: where they "
        "answer, their answer is used. Needs z9-capture-raw. Off by default. "
        "See nikon-z63-z9lab.h.");
    object_class_property_add_bool(oc, "service-core-events",
                                   z63_prop_get_service_core_events,
                                   z63_prop_set_service_core_events);
    object_class_property_set_description(oc, "service-core-events",
        "CPU3 (the LI payload's core) halts in WFE until another A53's SEV, "
        "../zr-qemu's service-core event model. For -accel tcg,thread=single "
        "-icount, where a WFE that only yields spends the instruction clock.");
    object_class_property_add_bool(oc, "cfexpress",
                                   z63_prop_get_cfexpress,
                                   z63_prop_set_cfexpress);
    object_class_property_set_description(oc, "cfexpress",
        "A card in the CFexpress slot: PCIe port 2 through ../z9-qemu's "
        "DesignWare adapter, the slot's detect and link reporting it. Give "
        "the card itself as an NVMe device on that port: -drive "
        "if=none,id=cf,file=<image>,format=raw -device "
        "nvme,drive=cf,serial=<s>,bus=dw-pcie,addr=0. Needs z9-capture=on.");
    object_class_property_add_bool(oc, "cfexpress-card",
                                   z63_prop_get_cfexpress_card,
                                   z63_prop_set_cfexpress_card);
    object_class_property_set_description(oc, "cfexpress-card",
        "Whether the CFexpress slot's detect line says a card is in it. On "
        "by default with cfexpress=on; set it at run time with qom-set "
        "/machine cfexpress-card false to take the card out and true to put "
        "it back, which is what the camera's card-detect service polls for. "
        "The NVMe endpoint itself is left alone.");
    object_class_property_add_str(oc, "z9-capture-props",
                                  z63_prop_get_z9_capture_props,
                                  z63_prop_set_z9_capture_props);
    object_class_property_set_description(oc, "z9-capture-props",
        "Replace the Z 9 model switches used by z9-capture, name=value items "
        "separated by ';'. Default: ../z9-qemu's profile less the blocks this "
        "board models itself.");
    object_class_property_add_str(oc, "z9-capture-raw",
                                  z63_prop_get_z9_capture_raw,
                                  z63_prop_set_z9_capture_raw);
    object_class_property_set_description(oc, "z9-capture-raw",
        "The NZ9RAW1 Bayer file the z9-capture statistics and RAW pipeline "
        "read (z63-tools/make_raw.py writes a synthetic test pattern). An "
        "input chosen for the run, not a sensor model.");
    object_class_property_add_str(oc, "imu-mg",
                                  z63_prop_get_imu_mg,
                                  z63_prop_set_imu_mg);
    object_class_property_set_description(oc, "imu-mg",
        "The posture sensor's input, x:y:z in milligravity; default 0:0:1000, "
        "a body at rest. Settable at run time with qom-set. See "
        "nikon-z63-imu.h.");
    object_class_property_add_str(oc, "imu-dps",
                                  z63_prop_get_imu_dps,
                                  z63_prop_set_imu_dps);
    object_class_property_set_description(oc, "imu-dps",
        "The posture sensor's gyroscope input, x:y:z in millidegrees per "
        "second, or 'sine' (default): a declared synthetic motion. Only seen "
        "once something powers the gyroscope, which stock firmware never "
        "does. Settable at run time with qom-set. See nikon-z63-imu.h.");
    object_class_property_add(oc, "i2c-byte-ns", "uint32",
                              z63_prop_get_i2c_ns,
                              z63_prop_set_i2c_ns, NULL, NULL);
    object_class_property_set_description(oc, "i2c-byte-ns",
        "Virtual time the I2C masters take per bus step (a byte, an address); "
        "default 100000. A test input, not a measured rate: the driver's "
        "divisors give about 24000 at an unmeasured 100 MHz pclk. See "
        "nikon-z63-i2c.h.");
    object_class_property_add(oc, "imu-clock-ppm", "int32",
                              z63_prop_get_imu_ppm,
                              z63_prop_set_imu_ppm, NULL, NULL);
    object_class_property_set_description(oc, "imu-clock-ppm",
        "How many parts per million the posture sensor's own clock (its ODR "
        "and FIFO timestamps) runs fast against the virtual clock; default "
        "0. A declared test input, not a measurement.");
    object_class_property_add_bool(oc, "lens", z63_prop_get_lens,
                                   z63_prop_set_lens);
    object_class_property_set_description(oc, "lens",
        "A synthetic lens on the mount's data link (serial instance 3, "
        "ready on GPIO port 3 bit 10 / EXT_INT_10, request on port 4 bit "
        "11): answers the EXPEED's lens transport with declared replies "
        "and logs every frame (Z63_LENS). Power and presence follow the "
        "real MCU's PB0/PA9 and PG0. Default off. See nikon-z63-lens.h.");
    object_class_property_add_str(oc, "lens-replies",
                                  z63_prop_get_lens_replies,
                                  z63_prop_set_lens_replies);
    object_class_property_set_description(oc, "lens-replies",
        "\"0x15:40+0x1f:0000\": with lens=on, answer these lens commands "
        "with these payload bytes (hex, after the 0x55) instead of the "
        "built-in replies; '+' separates entries. Settable at run time. "
        "See nikon-z63-lens.h.");
    object_class_property_add_bool(oc, "usb-cable", z63_prop_get_usb_cable,
                                   z63_prop_set_usb_cable);
    object_class_property_set_description(oc, "usb-cable",
        "A USB cable with VBUS in the camera's USB-C port (GPIO port 14 "
        "bit 10): on or off; settable at run time with qom-set. On by "
        "default when usbip= is given.");
    object_class_property_add_bool(oc, "reset-domains", z63_get_domains,
                                   z63_set_domains);
    object_class_property_add_bool(oc, "body-resume",
                                   z63_prop_get_body_resume,
                                   z63_prop_set_body_resume);
    object_class_property_set_description(oc, "body-resume",
        "The body MCU has powered the EXPEED and is resuming it: drive "
        "GPIO_TOP port 3 bit 6 high and set the loader's retained boot byte "
        "at 0xa1bff7880 to 1. The RTOS reads both at 0x40d6f7f0; together "
        "they select the resume path that starts LinuxMa (task 0x59) and "
        "publishes share_mem. On by default; off reproduces the four-idle-"
        "core cold boot. A declared stand-in for the missing loader band "
        "and the MCU power wire.");
    object_class_property_add_str(oc, "usbip", z63_prop_get_usbip,
                                  z63_prop_set_usbip);
    object_class_property_set_description(oc, "usbip",
        "A USB/IP server for the camera's USB port: <path>, unix:<path>, "
        "or [tcp:]<host>:<port>. The camera appears as bus id 1-1 once it "
        "is on the bus (usbip attach -r <host> -b 1-1; z63-tools/ptp.py). "
        "See nikon-z63-usbhost.h.");
    object_class_property_add_str(oc, "power-off", z63_prop_get_power_off,
                                  z63_prop_set_power_off);
    object_class_property_set_description(oc, "power-off",
        "What the EXPEED dropping its power-hold line (GPIO port 3 bit 11: "
        "standby after the standby timer, or a power-off) does: shutdown "
        "(the default; a guest shutdown, so -action shutdown=pause keeps "
        "the VM) or continue (log it; the EXPEED idles in WFI and the MCU "
        "runs on).");
    object_class_property_add_str(oc, "mcu-rtc", z63_prop_get_mcu_rtc,
                                  z63_prop_set_mcu_rtc);
    object_class_property_set_description(oc, "mcu-rtc",
        "The body MCU's clock at power-on, with mcu-image=: host (QEMU's "
        "RTC time, the default), YYYY-MM-DDTHH:MM:SS, or unset -- a "
        "calendar that has stopped, as with a flat clock battery, which "
        "the camera answers with its default time and the clock-not-set "
        "warning. See nikon-z63-stm32.h.");
    object_class_property_add_str(oc, "touch", z63_prop_get_touch,
                                  z63_prop_set_touch);
    object_class_property_set_description(oc, "touch",
        "Fingers on the rear touch panel, in its 1024x682 screen space from "
        "the top left: x:y, or x:y+x:y for two (a pinch); empty or 'up' "
        "lifts them. Run time only (qom-set /machine touch 512:341). See "
        "nikon-z63-touch.h.");
    object_class_property_add_str(oc, "mcu-keys",
                                  z63_prop_get_mcu_keys,
                                  z63_prop_set_mcu_keys);
    object_class_property_set_description(oc, "mcu-keys",
        "Keys the MCU peer reports held, joined with ':' (half, full, menu, "
        "ok, play, up, down, left, right, delete, disp, fn, fn2, fn3, movie, "
        "af-on); empty releases all. On the command line it is sent after the "
        "boot sequence; set at run time with qom-set /machine mcu-keys it is "
        "sent at once. See nikon-z63-mcu.h.");
    object_class_property_add_str(oc, "movie-out", z63_prop_get_movie_out,
                                  z63_prop_set_movie_out);
    object_class_property_set_description(oc, "movie-out",
        "A host path for the record button's model-side file sink: holding "
        "movie with lever=video writes a growing QuickTime/ISO-BMFF file "
        "there, releasing it writes the moov index. This is a declared "
        "stand-in -- the RTOS's own CMovieFileService is not reached while "
        "LaMainApp cannot start. See nikon-z63-movie.h.");
    object_class_property_add_str(oc, "sio-sink",
                                  z63_prop_get_sio_sink,
                                  z63_prop_set_sio_sink);
    object_class_property_set_description(oc, "sio-sink",
        "Serial-bus instances to clock as write-only devices, separated by "
        "colons: each word sent is logged and a zero word comes back. "
        "Default \"9:8\", the rear panel's and the image sensor's control "
        "port; empty attaches none. See nikon-z63-sio.h.");
    object_class_property_add_bool(oc, "audio-codec",
                                   z63_prop_get_audio_codec,
                                   z63_prop_set_audio_codec);
    object_class_property_set_description(oc, "audio-codec",
        "Answer the audio codec on serial instance 10 (chip select GPIO "
        "port 5 bit 13) as a register file that starts at zero: writes are "
        "kept, reads return them. Default on; off leaves the instance "
        "unclocked. See nikon-z63-audio.h.");
    object_class_property_add_bool(oc, "storage-caps-stub",
                                   z63_prop_get_storage_caps_stub,
                                   z63_prop_set_storage_caps_stub);
    object_class_property_set_description(oc, "storage-caps-stub",
        "Answer the SD hosts' Capabilities and Host Controller Version "
        "registers with declared values instead of stopping. The values are "
        "derived from what the firmware tests and are logged at startup; "
        "they are not measured from the camera. On by default since the "
        "MCU-driven start reaches the card hosts; nikon-z63-storage.h.");
    object_class_property_add_bool(oc, "mcu-peer",
                                   z63_prop_get_mcu_peer,
                                   z63_prop_set_mcu_peer);
    object_class_property_set_description(oc, "mcu-peer",
        "Attach a synthetic peer for the external MCU on serial instances "
        "0/1 and EXT_INT_2/3. It implements the transport as the firmware's "
        "driver expects it and logs every frame; it is not the body's MCU "
        "and answers only what nikon-z63-mcu.h lists. On by default.");
    object_class_property_add_str(oc, "mcu-image", z63_prop_get_mcu_image,
                                  z63_prop_set_mcu_image);
    object_class_property_set_description(oc, "mcu-image",
        "Path to the body MCU's own flash image (<mcu-image.bi>). The MCU "
        "then runs on a Cortex-M4 beside the A53 cluster, and the synthetic "
        "peer is not attached. See nikon-z63-stm32.h.");
    object_class_property_add_str(oc, "mcu-spi-peer",
                                  z63_prop_get_mcu_spi_peer,
                                  z63_prop_set_mcu_spi_peer);
    object_class_property_set_description(oc, "mcu-spi-peer",
        "\"1:0+4:1\": bridge SPI<n> of the real MCU (mcu-image=) to this "
        "board's serial instance <m>. The default, \"1:0+4:1\", is the pairing "
        "both firmwares' frame checks agree with; every frame both ways is "
        "logged. Empty bridges nothing. See nikon-z63-stm32.h and "
        "nikon-z63-sio.h.");
    object_class_property_add(oc, "mcu-f1r3-keepalive", "uint32",
                              z63_prop_get_f1r3_keepalive,
                              z63_prop_set_f1r3_keepalive, NULL, NULL);
    object_class_property_set_description(oc, "mcu-f1r3-keepalive",
        "Feed the body MCU a synthetic family 1 route 3 kind 0x0A link frame "
        "every N seconds, at the first moment the MCU is waiting for a fresh "
        "RX frame; default 0 (off). DECLARED and synthetic: the A53 sends "
        "that frame once per boot, and the MCU's ~8.3 s countdown then "
        "expires and resets the SoC. Its bytes are the ones the frame log "
        "shows for the real frame; header bytes [4..7] are declared zero. "
        "Every fed frame logs one [SYNTH] line and stays out of the "
        "Z63_MCU_FRAME accounting. See Z63McuSpiLink above.");
    object_class_property_add_str(oc, "mcu-pins", z63_prop_get_mcu_pins,
                                  z63_prop_set_mcu_pins);
    object_class_property_set_description(oc, "mcu-pins",
        "\"G7=1,C5=0\": levels to drive on the real MCU's own input pins at "
        "reset, standing in for the wires the EXPEED holds. Only meaningful "
        "with mcu-image=. Default \"D13=1\" (the battery data line's idle "
        "level); a value replaces it. qom-set at run time drives the named "
        "pins at once (G0=1 / G0=0: lens off / on the mount). See "
        "nikon-z63-stm32.h.");
    object_class_property_add_str(oc, "mcu-wires", z63_prop_get_mcu_wires,
                                  z63_prop_set_mcu_wires);
    object_class_property_set_description(oc, "mcu-wires",
        "\"B12=a3:2+E3=a3:3+D12=a4:3\": handshake wires between the real "
        "MCU (mcu-image=) and the EXPEED's GPIO_TOP banks: <MCU port><pin> "
        "and a<EXPEED port>:<bit> name the same line. Declared, and each "
        "wire is logged; empty (the default) leaves the pins as they were, "
        "which is what the two chips' own firmware reads. See nikon-z63.c's "
        "Z63McuWire.");
    object_class_property_add_bool(oc, "gfx-skip-unmodelled",
                                   z63_prop_get_gfx_skip,
                                   z63_prop_set_gfx_skip);
    object_class_property_add_bool(oc, "snor-user-save",
                                   z63_prop_get_snor_save,
                                   z63_prop_set_snor_save);
    object_class_property_set_description(oc, "snor-user-save",
        "Write the body's finished NOR erases and programs back into the file "
        "given as snor-user=, so the camera's settings persist across boots. "
        "Off by default, and the input file is then never modified. The file "
        "has to be the right size (0x2680000) and writable. See "
        "nikon-z63-nor.h.");
    object_class_property_set_description(oc, "gfx-skip-unmodelled",
        "Drop a graphics draw the model cannot do, at its commit, instead of "
        "stopping the machine: no pixels are written, fences complete, and "
        "each distinct reason is named once on stderr. For runs that have to "
        "get past the GUI; the picture is then knowingly incomplete. Off by "
        "default. See nikon-z63-gfx.h.");
    object_class_property_add_bool(oc, "li-wait-ipc",
                                   z63_prop_get_li_wait_ipc,
                                   z63_prop_set_li_wait_ipc);
    object_class_property_set_description(oc, "li-wait-ipc",
        "Hold CPU3 until the RTOS has published the share_mem directory "
        "(the \"MASTER\" header at its base), instead of starting Linux at "
        "machine reset. The camera application attaches to that directory "
        "and gives up for good if it is not there yet, which is what a "
        "3-second Linux boot racing a much slower emulated RTOS always "
        "produced. On by default; off restores the immediate hand-off.");
    object_class_property_add_bool(oc, "image-in-dram",
                                   z63_prop_get_image_in_dram,
                                   z63_prop_set_image_in_dram);
    object_class_property_set_description(oc, "image-in-dram",
        "Place the image in DRAM at the three addresses the firmware's own "
        "initial page tables map parts of its text to (0xa15c00000, "
        "0xa16600000, 0xa17200000). On the body the loader does this; this "
        "board otherwise only puts the image in the NOR window, so those "
        "windows read as zeros and a branch into them fetches 0x00000000. "
        "See z63_image_in_dram for the measured map and what is a declared "
        "choice. On by default; off reproduces the earlier behaviour.");
    object_class_property_add_str(oc, "loader", z63_prop_get_loader,
                                  z63_prop_set_loader);
    object_class_property_set_description(oc, "loader",
        "The 0x160000 bytes below the SOLID image (0x40000000-0x40160000), "
        "which the partition table calls the loader. It is not in the update "
        "package -- that holds only the image and the Linux component -- so "
        "without this the band reads as zeros and anything the image calls "
        "down there executes `udf`. Give either exactly 0x160000 bytes or a "
        "whole dump of the window from 0x40000000, of which the first "
        "0x160000 is used. The boot header the board otherwise synthesises "
        "comes from the file instead, and the board checks the two agree. "
        "A dump read out of a running body is that body's resident loader, "
        "which is not the same thing as what is in its flash at reset.");
    object_class_property_add_bool(oc, "rom-page-stub",
                                   z63_prop_get_rom_page_stub,
                                   z63_prop_set_rom_page_stub);
    object_class_property_set_description(oc, "rom-page-stub",
        "Answer the boot ROM's service page at 0x08201000 with a labelled "
        "stand-in: `ret` at the six entry points the image calls, logged on "
        "every use, and a stop anywhere else in the page. The page is mask "
        "ROM and is in no firmware package, so this substitutes for missing "
        "code rather than modelling it. Off by default.");
    object_class_property_add(oc, "cpu3-entry", "uint64",
                              z63_prop_get_cpu3_entry,
                              z63_prop_set_cpu3_entry, NULL, NULL);
    object_class_property_set_description(oc, "cpu3-entry",
        "Hand CPU3 to the LI payload at reset with this entry point, "
        "instead of leaving it for the RTOS's release controller. The RTOS "
        "never releases CPU3 on its own, so this is the only way it runs. "
        "A labelled stand-in for the boot ROM's RTOS->Linux hand-off, not "
        "a model of the ROM. Off (0) by default.");
}
