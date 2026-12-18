// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"


const Z63ImagePlacement z63_image_in_dram[] = {
    { 0x40200000ULL, 0x00a00000ULL, 0xa15c00000ULL },
    { 0x40c00000ULL, 0x00c00000ULL, 0xa16600000ULL },
    { 0x40168000ULL, 0x0002d000ULL, 0xa17200000ULL },
};


/*
 * The other DSP memories: the first 8 MiB of the DSP region's 16 MiB slots.
 *
 * Measured once the XDMAC translated its bus addresses: through its DMA API
 * (sub_40C1B4D8, called back from 0x40caafec) the firmware copies 64 KiB
 * from DRAM to 0x1c200000, 64 KiB to 0x1d200000 and 32 KiB to 0x1f200000
 * -- each at +0x200000 in its 16 MiB slot, which is where sub_40C2DEF8 puts
 * the first DSP's program memory (0x1b200000, its data memory at slot +0).
 * The register files are elsewhere in each slot (0x1c800000, 0x1d800000,
 * 0x1fc00000), so this is a slot layout, not an offset from them: a first
 * guess of "registers - 0x600000" placed the last one at 0x1f600000 and the
 * copy to 0x1f200000 refuted it.
 *
 * DECLARED CHOICE, with the first one's caveat: the 8 MiB extent is the
 * first slot's, itself unmeasured, and a register inside these spans would
 * be hidden instead of stopping. Slot 0x1e000000 has no measured access
 * and stays unmapped.
 */
const hwaddr z63_dspmem_more[] = {
    0x1C000000ULL, 0x1D000000ULL, 0x1F000000ULL,
};


const hwaddr z63_dma_bases[Z63_DMA_BANKS] = {
    0x155C0000, 0x15600000, 0x15680000,
};


/* ------------------------------------------------------------------ */
/* Boot ROM preparation.                                              */
/*                                                                    */
/* The image is copied into the RAM window by hand (not via            */
/* load_image_targphys) on purpose: registering the file with the ROM  */
/* loader makes rom_reset re-copy it at every reset, which silently     */
/* wipes the two blocks the boot ROM patches in *after* the copy --     */
/* the header at 0x40000000 and the per-CPU redistributor pointer      */
/* table at 0x40164000.                                                */
/* ------------------------------------------------------------------ */

/* First 0x40 bytes of the window, verbatim from the runtime dump: the 0x30
 * byte header the boot ROM leaves describing the module, plus the
 * 55aa55aa/5555aaaa trailer that follows it. */
const uint8_t z63_boot_header[0x40] = {
    0x51, 0xa1, 0x00, 0x04, 0x00, 0x00, 0x20, 0x08,
    0x00, 0x00, 0x20, 0x08, 0x00, 0x00, 0x00, 0x00,
    0x90, 0x4a, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00,
    0x00, 0x00, 0x16, 0x40, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x16, 0x40, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x16, 0x40, 0x00, 0x00, 0x00, 0x00,
    0x55, 0xaa, 0x55, 0xaa, 0x55, 0x55, 0xaa, 0xaa,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};


Z63IrqStat z63_irq_stat[16];

unsigned z63_irq_stat_used;


const MemoryRegionOps z63_dma_ops = {
    .read = z63_dma_read,
    .write = z63_dma_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};


const MemoryRegionOps z63_unmapped_ops = {
    .read = z63_unmapped_read,
    .write = z63_unmapped_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 8 },
};


const MemoryRegionOps z63_int_latch_ops = {
    .read = z63_latch_read,
    .write = z63_int_latch_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};


const Z63I2cEndpoint z63_bus_endpoint = {
    .start = z63_bus_start,
    .write = z63_bus_write,
    .read = z63_bus_read,
    .stop = z63_bus_stop,
};


const MemoryRegionOps z63_top_ops = {
    .read = z63_top_read,
    .write = z63_top_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};


const MemoryRegionOps z63_cgn_ops = {
    .read = z63_cgn_read,
    .write = z63_cgn_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};


/* ------------------------------------------------------------------ */
/* Peripheral control words at 0x0d150300                              */
/*                                                                    */
/* 0x41186f58 programs this block from immediates right after the CGN   */
/* bank, and the values it uses line up with the per-word write masks   */
/* the Z8 sibling project recovered from its own ROM table (their       */
/* ROM4164c568/60a/64e). Every word this body writes fits that table    */
/* exactly:                                                            */
/*                                                                    */
/*   +00 0x00280001  +04 0x000007ff  +08 0x000f3fff  +0c 0x000013ff    */
/*   +10 0x6c3007fb  +20 0xff07fbf3  +24 0x00000000                    */
/*                                                                    */
/* -- each is a subset of its mask. That agreement across two separate  */
/* firmwares is why the table is reused here rather than re-derived.    */
/* +18 and +1c have a zero mask, so they are not populated words and    */
/* still stop. Writes that set bits outside their mask also stop: that  */
/* is the sibling's rule and nothing here justifies relaxing it.        */
/*                                                                    */
/* The registers store what was written -- the firmware performs its    */
/* own locked read-modify-write on them. No device or transfer          */
/* completion is invented.                                             */
/* ------------------------------------------------------------------ */

const uint32_t z63_pctl_masks[Z63_PCTL_WORDS] = {
    0xffaffbffU, /* +00 */
    0x00000fffU, /* +04 */
    0x00ff3fffU, /* +08 */
    0x000f3fffU, /* +0c */
    0xffff3fffU, /* +10 */
    0x0000000fU, /* +14 */
    0x00000000U, /* +18 -- not a populated word */
    0x00000000U, /* +1c -- not a populated word */
    0xffbffbffU, /* +20 */
    0x00000fffU, /* +24 */
};


const MemoryRegionOps z63_pctl_ops = {
    .read = z63_pctl_read,
    .write = z63_pctl_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};


const MemoryRegionOps z63_seq_ops = {
    .read = z63_seq_read,
    .write = z63_seq_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};


const MemoryRegionOps z63_id_ops = {
    .read = z63_id_read,
    .write = z63_id_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};


const MemoryRegionOps z63_win_ops = {
    .read = z63_win_read,
    .write = z63_win_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};


const MemoryRegionOps z63_vpipe_ops = {
    .read = z63_vpipe_read,
    .write = z63_vpipe_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 8 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};


const MemoryRegionOps z63_sib_ops = {
    .read = z63_sib_read,
    .write = z63_sib_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};


const MemoryRegionOps z63_upk_ops = {
    .read = z63_upk_read,
    .write = z63_upk_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};


/* ------------------------------------------------------------------ */
/* System reset controller, 0x0D154000 block                          */
/*                                                                    */
/* Two write-only windows over the same three 32-bit words:            */
/*                                                                    */
/*   0x0D154240 + 4*i   clear -- writing 1 clears bit i                */
/*   0x0D154340 + 4*i   set   -- writing 1 sets bit i                  */
/*                                                                    */
/* The set of bits the firmware can reach is not a guess. The image    */
/* carries an 83-entry table of (offset, bit) byte pairs at 0x4184BD5C,*/
/* consumed by the routine pair at 0x40c2dbb0 and 0x40c2dbf8:          */
/*                                                                    */
/*   cmp  w1, #0x52                 index > 82 returns                 */
/*   x8 = 0x4184BD5C + index*2      ldrb offset, ldrb bit              */
/*   x9 = 0x0D154000 + offset                                          */
/*   lsl  w8, #1, bit               str w8, [x9, #0x340]  (or #0x240)  */
/*                                                                    */
/* Unioning the 83 routes gives three masks -- 0x01FFFFFF, 0xFFFF7FFF, */
/* 0xFFFFF0FE -- and they are bit for bit the same three words the Z8  */
/* project derives from its own image (n-research z8-qemu,             */
/* src/reset-controls.h, from a table at 0x4164C494 with the same 83   */
/* routes). Two different EXPEED 7 images agreeing on the complete     */
/* route set is the strongest evidence available that these three      */
/* words are the whole window and that no other offset is addressable. */
/*                                                                    */
/* The whole boot touches this block six times, all in the offset-4    */
/* word, and the sequence is worth keeping:                            */
/*                                                                    */
/*   244 <- 0x02   clear bit 1   release CPU1                          */
/*   044 -> poll   status                                              */
/*   244 <- 0x04   clear bit 2   release CPU2                          */
/*   044 -> poll   status                                              */
/*   344 <- 0x80   set   bit 7                                         */
/*   244 <- 0x80   clear bit 7   reset pulse on the same resource      */
/*                                                                    */
/* CPU3 is never released: bit 3 of the clear word is never written.   */
/* That is not an omission in the model. The Linux device tree shipped */
/* in the same package declares a single cpu@3, so core 3 belongs to   */
/* the LI image and this stage deliberately leaves it in reset -- which*/
/* is why booting eg alone can never produce a Linux console.          */
/*                                                                    */
/* Only CPU0 runs from reset. For cores 1..3 the EL3 code in the image */
/* builds a boot block in the mailbox, clears the core's reset bit and */
/* polls +0x044 until the matching status bit appears. The model       */
/* performs exactly that: it validates the mailbox, resets the target  */
/* CPU and points it at the posted entry address.                      */
/*                                                                    */
/* Modelling: the six words are latched per address and read back      */
/* verbatim; no meaning is claimed for any bit except the core         */
/* releases above. A write carrying a bit outside the derived mask is  */
/* a route this firmware does not have, so it stops rather than guess. */
/* ------------------------------------------------------------------ */

const uint32_t z63_reset_masks[3] = {
    0x01ffffffU, 0xffff7fffU, 0xfffff0feU,
};


const MemoryRegionOps z63_release_ops = {
    .read = z63_release_read,
    .write = z63_release_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};


const MemoryRegionOps z63_image_window_ops = {
    .write = z63_image_window_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
};


const QemuInputHandler z63_kbd_handler = {
    .name  = "Nikon Z 6III buttons",
    .mask  = INPUT_EVENT_MASK_KEY,
    .event = z63_kbd_event,
};


const TypeInfo z63_machine_info = {
    .name          = TYPE_NIKON_Z63,
    .parent        = TYPE_MACHINE,
    .instance_size = sizeof(NikonZ63State),
    .instance_init = z63_machine_instance_init,
    .class_init    = z63_machine_class_init,
    .interfaces    = aarch64_machine_interfaces,
};


type_init(z63_machine_init);
