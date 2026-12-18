// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"


bool z63_ramdmp_load(const char *block, hwaddr addr)
{
    static const char *last_block;
    static hwaddr last;
    ARMCPU *cpu = ARM_CPU(current_cpu);

    if (!cpu || cpu->env.pc != Z63_RAMDMP_LOAD_PC) {
        return false;
    }
    if (block != last_block || addr < last || addr - last >= 0x1000) {
        error_report("Z63_RAMDMP: the power-down register dump reads %s "
                     "from 0x%09" HWADDR_PRIx " -- unmodelled words read 0",
                     block, addr);
    }
    last_block = block;
    last = addr;
    return true;
}


const nikon_z63_anon_z63_rom_entries_t z63_rom_entries[] = {
    { 0x000,  0x40d709e8 },
    { 0x02c,  0x40d70a44 },
    { 0x2f4,  0x40d70aa8 },
    { 0x350,  0x40d70ab0 },
    { 0x3e0,  0x40c9ce60 },
    { 0x3f8,  0x40c9ce74 },
};


uint64_t z63_rompage_read(void *opaque, hwaddr offset, unsigned size)
{
    ARMCPU *cpu = ARM_CPU(current_cpu);
    uint64_t pc = cpu ? cpu->env.pc : 0;

    for (size_t i = 0; i < ARRAY_SIZE(z63_rom_entries); i++) {
        if (offset != z63_rom_entries[i].offset) {
            continue;
        }
        if (pc != Z63_ROMPAGE_BASE + offset) {
            /* Not a fetch at the entry, so the stub would be answering a
             * data access with an instruction word. Report rather than do
             * that, because returning 0xd65f03c0 as data would be inventing
             * a ROM value. */
            z63_stop_read("ROMPAGE-DATA", Z63_ROMPAGE_BASE + offset, size);
            return 0;
        }
        error_report("Z63_ROMPAGE_STUB: boot-ROM service at 0x%09" PRIx64
                     " entered from 0x%09" PRIx64 " with"
                     " x0=0x%" PRIx64 " x1=0x%" PRIx64 " x2=0x%" PRIx64
                     " x3=0x%" PRIx64 " -- returning `ret`, which is a"
                     " labelled stand-in, not the ROM's behaviour",
                     (uint64_t)Z63_ROMPAGE_BASE + offset,
                     z63_rom_entries[i].caller,
                     /* xregs, not regs: `regs` is the AArch32 view and
                      * these cores run AArch64, so it printed the wrong
                      * thing (and the wrong width) for every service call. */
                     cpu ? cpu->env.xregs[0] : 0, cpu ? cpu->env.xregs[1] : 0,
                     cpu ? cpu->env.xregs[2] : 0, cpu ? cpu->env.xregs[3] : 0);
        return UINT64_C(0xd65f03c0); /* ret */
    }

    z63_stop_read("ROMPAGE", Z63_ROMPAGE_BASE + offset, size);
    return 0;
}


void z63_rompage_write(void *opaque, hwaddr offset, uint64_t value,
                              unsigned size)
{
    z63_stop_write("ROMPAGE", Z63_ROMPAGE_BASE + offset, size, value);
}


/*
 * The six service entries, kept answering `ret` over the firmware's own page.
 *
 * WorkSRAM is RAM, so sub_40D710DC's copy from 0x40195000 lands and ROMRAM
 * reaches its stage-6 bit -- that part is real progress and this overlay does
 * not touch it. What it does is keep the six known entry words reading as
 * `ret`, which is what `rom-page-stub` has always claimed to do.
 *
 * The reason is the loader. The copied page is genuine code, and it branches
 * into 0x40000000-0x40160000, which the partition table calls the loader and
 * which is in neither the update package nor the NOR dump -- both start at
 * 0x40160000. Entering it reads zeros, which is `udf`, and the kernel logs a
 * fault at 0x40168a04 to an address that is itself bad. Six `ret`s get the
 * machine considerably further than that.
 *
 * So this is a stand-in for a **missing firmware component**, not for mask
 * ROM; the comment above z63_rompage_read used to say the latter and was
 * wrong. Everything outside the six words is the firmware's own page, and
 * turning the option off gives the real page in full. See
 * docs/serial-nor-resources.md.
 */
bool z63_rompage_entry(hwaddr off)
{
    for (size_t i = 0; i < ARRAY_SIZE(z63_rom_entries); i++) {
        if (off == z63_rom_entries[i].offset) {
            return true;
        }
    }
    return false;
}


uint64_t z63_rompage_keep_read(void *opaque, hwaddr off, unsigned size)
{
    NikonZ63State *s = opaque;
    const uint8_t *sram = memory_region_get_ram_ptr(&s->work_sram);
    uint64_t v = 0;

    if (size == 4 && !(off & 3) && z63_rompage_entry(off)) {
        return UINT64_C(0xd65f03c0);          /* ret */
    }
    memcpy(&v, sram + (Z63_ROMPAGE_BASE - Z63_WORK_SRAM_BASE) + off, size);
    return v;
}


void z63_rompage_keep_write(void *opaque, hwaddr off, uint64_t value,
                                   unsigned size)
{
    NikonZ63State *s = opaque;
    uint8_t *sram = memory_region_get_ram_ptr(&s->work_sram);

    memcpy(sram + (Z63_ROMPAGE_BASE - Z63_WORK_SRAM_BASE) + off, &value, size);
}


const MemoryRegionOps z63_rompage_keep_ops = {
    .read = z63_rompage_keep_read,
    .write = z63_rompage_keep_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 8 },
};


const MemoryRegionOps z63_rompage_ops = {
    .read = z63_rompage_read,
    .write = z63_rompage_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};


void z63_seq_write(void *opaque, hwaddr addr, uint64_t value,
                          unsigned size)
{
    NikonZ63State *s = opaque;

    if (size != 4 || (addr & 3) || !z63_seq_is_word(addr)) {
        z63_stop_write("SEQ", Z63_SEQ_BASE + addr, size, value);
        return;
    }
    s->seq_words[addr / 4] = value;

    /* A start command is 0xAA00 in the upper half with two request bits
     * below it. The narrow 0xAA02-after-0xCDCE0C34 pairing the boot code was
     * reversed from is kept, but the display path writes
     * 0xAA00 | (2 * b) | a from 0x40C2F300 with its own computed +0x040
     * value, so the general form has to be accepted or that command is
     * silently ignored.
     *
     * Completion is signalled two ways because the firmware uses both. The
     * status bit at +0x00c is what the boot code polls. The interrupt is what
     * the display path needs: 0x40C2F300 programs +0x020, +0x040, +0x010 and
     * +0x008, writes the start command, and then -- because 0x40C2F4E8 passes
     * a null callback -- blocks in sub_40D32638 on an event flag only the
     * sequencer's handler sets. Without the line the module entry round stops
     * there, in the sixth of its twenty-one modules, and nothing downstream
     * ever starts.
     *
     * SPI 192, PMU, is not a guess: the firmware's own PLL resource and IRQ
     * constructor at 0x40C2F120 installs its handler with `MOV W0, #0xE0`
     * into sub_40C00704, which takes a GIC INTID, and INTID 224 is SPI 192.
     *
     * DECLARED CHOICE: completion is immediate and always successful, and the
     * line is held as a level until the guest acknowledges at +0x010 with the
     * done bit -- the same write the status bit already keys on. How long the
     * real sequencer takes, and whether it can refuse a command, are
     * unmeasured. */
    if (addr == 0x000 &&
        ((value & 0xff00) == 0xaa00 ||
         (value == Z63_SEQ_CMD &&
          s->seq_words[0x040 / 4] == Z63_SEQ_CONFIG))) {
        s->seq_done = true;
        if (s->seq_irq) {
            z63_set_irq(s->seq_irq, 1, "sequencer");
        }
    } else if (addr == 0x010 && (value & Z63_SEQ_DONE)) {
        s->seq_done = false;
        if (s->seq_irq) {
            z63_set_irq(s->seq_irq, 0, "sequencer");
        }
    }
}


uint64_t z63_snor_user_read(void *opaque, hwaddr addr, unsigned size)
{
    NikonZ63State *s = opaque;
    hwaddr partition = addr & ~0x1ffffULL;   /* 128 KiB, the common size */
    uint64_t v = 0;
    unsigned i;

    if (s->snor_data && addr + size <= Z63_SNOR_USER_SIZE) {
        memcpy(&v, s->snor_data + addr, size);
    }

    for (i = 0; i < s->snor_reported; i++) {
        if (s->snor_report[i] == partition) {
            return v;
        }
    }
    if (s->snor_reported < Z63_SNOR_REPORTS) {
        s->snor_report[s->snor_reported++] = partition;
        error_report("Z63_SNOR_USER: read of 0x%09" HWADDR_PRIx
                     " (partition +0x%06" HWADDR_PRIx ") from pc=0x%09" PRIx64
                     " size %u -> 0x%" PRIx64 "%s",
                     Z63_SNOR_USER_BASE + addr, partition, z63_current_pc(),
                     size, v,
                     s->snor_data ? "" : " -- this region is empty on this "
                     "board; see docs/serial-nor-resources.md");
    }
    return v;
}


void z63_snor_user_write(void *opaque, hwaddr addr, uint64_t value,
                                unsigned size)
{
    NikonZ63State *s = opaque;

    /* Only the data of a page program (nikon-z63-nor.h) goes this way. */
    if (z63_nor_window_write(&s->nor,
                             Z63_SNOR_USER_BASE - Z63_NOR_FLASH_VA + addr,
                             value, size)) {
        return;
    }
    z63_stop_write("SNOR_USER (written outside a page program)",
                   Z63_SNOR_USER_BASE + addr, size, value);
}


const MemoryRegionOps z63_snor_user_ops = {
    .read = z63_snor_user_read,
    .write = z63_snor_user_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 8 },
    .impl = { .min_access_size = 1, .max_access_size = 4 },
};


/* One direction's frame is complete: name it by the transport's header
 * (nikon-z63-mcu.h: [0] family, [1] route, [2..3] body length, body from
 * [8] with its kind at [8], [0xff] = ~sum of the rest). An all-zero frame
 * is the idle side of a full-duplex exchange and is not named. Each
 * (direction, family, route, kind) is shown in full the first 4 times and
 * then counted, every 256th, so a retry loop reads as a count and not as
 * a flood. */
void z63_mcu_link_frame(Z63McuSpiLink *l, unsigned dir)
{
    const uint8_t *f = l->frame[dir];
    unsigned len = f[2] | f[3] << 8, sum = 0;
    uintptr_t key;
    unsigned n;
    char body[3 * 48 + 1];

    if (!f[0]) {
        return;
    }
    /* Remember the firmware's own family 1 route 3 kind 0x0A frame: the
     * declared keepalive below starts only after it, because a synthetic
     * frame that lands first takes the MCU's only RX window away from the
     * boot exchange (measured: out/smoke60e never got past it). */
    if (dir == 0 && f[0] == 0x01 && f[1] == 0x03 && f[8] == 0x0a) {
        l->f1r3_seen = true;
    }
    for (unsigned i = 0; i < 0xff; i++) {
        sum += f[i];
    }
    if (!l->kinds) {
        l->kinds = g_hash_table_new(NULL, NULL);
    }
    key = (uintptr_t)dir << 24 | f[0] << 16 | f[1] << 8 | f[8];
    n = GPOINTER_TO_UINT(g_hash_table_lookup(l->kinds, (void *)key)) + 1;
    g_hash_table_insert(l->kinds, (void *)key, GUINT_TO_POINTER(n));
    if (n > 4 && n % 256) {
        return;
    }
    for (unsigned i = 0; i < MIN(len, 48u); i++) {
        snprintf(body + 3 * i, 4, "%02x ", f[8 + i]);
    }
    body[3 * MIN(len, 48u)] = 0;
    error_report("Z63_MCU_FRAME: %s #%u family %u route %u kind %u len %u "
                 "count %u index %u sum %s (SPI%u/serial %u): %s%s",
                 dir ? "MCU->EXPEED" : "EXPEED->MCU", n, f[0], f[1], f[8],
                 len, f[0xfc], f[0xfd],
                 (uint8_t)~sum == f[0xff] ? "ok" : "BAD",
                 l->spi_inst + 1, l->sio_inst, body, len > 48 ? "..." : "");
}


char *z63_prop_get_snor_user(Object *obj, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    return g_strdup(s->snor_user_file);
}


void z63_prop_set_snor_user(Object *obj, const char *value,
                                   Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    g_free(s->snor_user_file);
    s->snor_user_file = g_strdup(value);
}


bool z63_prop_get_snor_save(Object *obj, Error **errp)
{
    return NIKON_Z63(obj)->snor_user_save;
}


void z63_prop_set_snor_save(Object *obj, bool value, Error **errp)
{
    NIKON_Z63(obj)->snor_user_save = value;
}


bool z63_prop_get_rom_page_stub(Object *obj, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    return s->rom_page_stub;
}


void z63_prop_set_rom_page_stub(Object *obj, bool value, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    s->rom_page_stub = value;
}
