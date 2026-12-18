/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_Z63_DSPIPC_PUBLIC_H
#define HW_ARM_NIKON_Z63_DSPIPC_PUBLIC_H

/*
 * Nikon Z 6III -- the vector DSPs' mailboxes (IPCU), and DSPs that say
 * they have booted.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Live view was refused frame by frame. The display module's frame entry,
 * sub_40E7FF80 (log 57, reason 2, ~30 a second), drops every frame while
 * sub_40E6ECC8 is false: (0xa03d26f30 | 0xa03d26f08) == 0 -- the live-view
 * mode's feature mask, 0x72000 here, from sub_40E974E4 -- or DSP 0 in
 * state 2. That state belongs to task DSPS0 (task table entry 181), whose
 * handler sub_40C8F780 moves it 0 -> 1 when it starts the DSP and 1 -> 2
 * on event bit 1, which DSP 0's message callback sub_40C8FC98 posts when,
 * in state 1, a message arrives whose first word is 0xffffffff. That is
 * the DSP's own firmware saying it has booted. Tasks DSPS1/DSPS2 and
 * callbacks 0x40c8fcb0/0x40c8fcc8 do the same for the other two.
 *
 * The DSPs are the three cores behind nikon-z63-dsp1c80.h's windows --
 * 0x1c800000, 0x1d800000, 0x1fc00000 -- which the interrupt name table
 * calls XM6_SEN, XM6_CV and NP2K. Each has an IPCU at +0x2000 (the
 * driver's base table 0xa02dc5990: 0x0c851000, the ARM's own, then
 * 0x1c802000, 0x1d802000, 0x1fc02000, 0x1b802000), with two interrupt
 * outputs: SPI 45/46 XM6_SEN_IPCU_0/1, 49/50 XM6_CV_IPCU_0/1, 41/42
 * NP2K_IPCU_0/1 (sub_40C2E2AC installs the stubs at 0x40c2e5d8..0x40c2e600
 * on INTIDs 0x4d/0x4e, 0x51/0x52, 0x49/0x4a). There is no DSP core in this
 * machine, so nothing ever answered and DSP 0 stayed in state 1.
 *
 * The IPCU, as this firmware drives it (0x40c2e6ac..0x40c2eaa4):
 *
 *   +0x080 + 4 o  output o's status: the address (low 12 bits) of the
 *                 mailbox it is for; the stub turns it into an index
 *   +0x100 + 0x80 k  mailbox k, k = 0..7:
 *     +0x00   source: a sender claims a free mailbox by writing its bit
 *             and reading it back (sub_40C2E6AC); 0 releases (sub_40C2E778)
 *     +0x04   mode (& 7)            +0x08   send = 1 (sub_40C2E91C)
 *     +0x10   destination mask      +0x14   receiver's acknowledge
 *     +0x20, +0x24, +0x30           masks the driver sets (no reader seen)
 *     +0x28   read by sub_40C2E878  +0x34   acknowledge clear
 *     +0x38   acknowledge status    +0x40   nine data words
 *   +0x900   which mailboxes are claimed (read by the claim loop)
 *
 * Output 1 is "a message for the ARM": the stub reads +0x084, sub_40C0A8B4
 * copies the nine words, writes the mailbox's +0x14 and calls the
 * channel's callback. Output 0 is "the receiver acknowledged your
 * message": +0x080, read +0x38, write it back to +0x34, release.
 *
 * What this model does, all of it DECLARED -- there is no DSP here:
 *
 *   - Each boot -- the driver's reset release sub_40C0A52C, +0x024 = 1
 *     then, with no boot image (address 0, as at every start here),
 *     +0x028 = 1 and later 0 (0x40c0a5fc) -- is followed after
 *     Z63_DSPIPC_BOOT_NS by the boot message: mailbox 7, word 0
 *     0xffffffff, the rest 0, on output 1. Mailbox 7 and the sender bit
 *     are choices; the ARM reads neither.
 *   - Every message the ARM sends is acknowledged at once on output 0,
 *     with the acknowledge status set to its destination mask.
 *   - And every job is finished at once, with nothing done. The ARM sends
 *     a job as four words -- command, two buffer addresses, and the job's
 *     word +24 (sub_40C90B24 -> sub_40C0A83C) -- and records the command
 *     in the slot the job came from (two per DSP, at +0x800 of the task
 *     object; sub_40C90630). A DSP-to-ARM message {command, result, slot}
 *     whose command matches that slot completes it (sub_40C8FC98 ->
 *     events 8 / 16 -> sub_40C90118). The reply here is {command, 0,
 *     word 3 when it is 0 or 1, else 0}: result 0, and no buffer is
 *     written -- whatever the ARM asks for, subject detection by the
 *     image's strings, it gets nothing. Which word carries the slot is an
 *     inference from the first job (word 3 = 0, slot 0). Without a reply
 *     the first job never finished, and the menu no longer opened.
 *
 * Levels: an output's interrupt is held until the ARM clears what it
 * reports (+0x14 for a message, +0x34 for an acknowledge).
 *
 * Run and stop. DSPs 1 and 2 are put to sleep as soon as they have booted,
 * and woken for each job: sub_40C8F780's event-2 path calls
 * sub_40C0A6E4(ctl, 3) for any DSP but 0 before it marks the DSP ready,
 * sub_40C90B24 calls sub_40C0A6E4(ctl, 2) when sub_40C0A64C reads 3, and
 * sub_40C90118 puts the DSP back to sleep when its queues are empty.
 * sub_40C0A6E4 on the core window:
 *
 *   +0x054 bits 3:2   state: (+0x54 >> 2) & 3 is sub_40C0A64C's answer
 *   +0x050 bit 0      the request, written as one word built from the
 *                     halfword reads of +0x050 and +0x052
 *
 *   if ((+0x54 & 0xc) == 0) wait until (+0x54 & 0xc) == 8;
 *   wake:  +0x50 |= 1, then wait until (+0x54 & 0xc) == 8;
 *   sleep: +0x50 &= ~1, then wait until (+0x54 & 0xc) == 0xc,
 *
 * every wait a bare spin with no timeout. So 8 is "running", 0xc
 * "stopped", and 0 a state the driver waits out -- read here as the DSP
 * not having started yet. The window returned its reset value 0 for
 * +0x54, and DSP 1's task (DSPS1) spun at 0x40c0a700 from its boot on,
 * holding CPU 2: DSP 1 never became ready, and the photometry stage that
 * submits to it (sub_40FDC5F0 -> loc_40FD43BC -> sub_40C8FF78) waited
 * forever with its module's lock held -- which in turn blocked the
 * AE's first live-view frames, so the frame pipeline stalled.
 *
 * Here, DECLARED, since no DSP core runs: the state reads 0 from a boot
 * request (+0x024 = 1) until the boot message, then 8; a write of +0x050
 * after that sets 8 or 0xc by its bit 0 at once. +0x050..+0x057 are served
 * by this model over the window, at the 2- and 4-byte widths the driver
 * uses (sub_40C0A6E4 reads +0x052 as a halfword).
 */

#ifndef HW_ARM_NIKON_Z63_DSPIPC_H
#define HW_ARM_NIKON_Z63_DSPIPC_H

#define Z63_IPCU_OFFSET         0x2000      /* inside each DSP window */
#define Z63_IPCU_SIZE           0x1000
#define Z63_IPCU_MBOXES         8
#define Z63_IPCU_MBOX(k)        (0x100 + 0x80 * (k))
#define Z63_IPCU_STATUS(o)      (0x080 + 4 * (o))
#define Z63_IPCU_CLAIMED        0x900

#define Z63_IPCU_SRC            0x00
#define Z63_IPCU_MODE           0x04
#define Z63_IPCU_SEND           0x08
#define Z63_IPCU_DEST           0x10
#define Z63_IPCU_RACK           0x14
#define Z63_IPCU_ACLR           0x34
#define Z63_IPCU_ASTAT          0x38
#define Z63_IPCU_DATA           0x40
#define Z63_IPCU_WORDS          9

#define Z63_DSPIPC_BOOT_NS      (1 * SCALE_MS)
#define Z63_DSPIPC_BOOT_MBOX    7
#define Z63_DSPIPC_DSP_BIT      0x2         /* the sender the DSP claims as */
#define Z63_DSPIPC_NAMED        8

#define Z63_DSP_RUN_OFFSET      0x050       /* +0x050..+0x057 of the core */
#define Z63_DSP_RUN_SIZE        8
#define Z63_DSP_STATE           0x4         /* +0x054, in that range */
#define Z63_DSP_STARTING        0x0
#define Z63_DSP_RUNNING         0x8
#define Z63_DSP_STOPPED         0xc

typedef struct Z63DspIpc {
    MemoryRegion mr;
    const char *name;
    hwaddr base;                    /* the IPCU's own base */
    Z63RegWindow *core;             /* the DSP's control window */
    qemu_irq irq[2];                /* 0: acknowledge, 1: message */
    uint32_t regs[Z63_IPCU_SIZE / 4];
    QEMUTimer *boot_timer;
    bool booted;                    /* this boot's message has gone */
    uint64_t boots, sent, acked, replied, runs;
    /* +0x050 (the run request) and +0x054 (the state) of the core. */
    MemoryRegion run_mr;
    uint32_t run, state;
    /* Replies waiting for the DSP-to-ARM mailbox, oldest first. */
    uint32_t reply[16][2];          /* command, slot */
    unsigned reply_head, reply_count;
} Z63DspIpc;

extern Z63DspIpc z63_dspipc[3];

/* SPIs, output 0 and 1, in the order of z63_dsp1c80[]. */
static const uint8_t z63_dspipc_spi[3][2] = {
    { Z63_SPI_XM6_SEN_IPCU_0, Z63_SPI_XM6_SEN_IPCU_1 },  /* 0x1c800000 */
    { Z63_SPI_XM6_CV_IPCU_0,  Z63_SPI_XM6_CV_IPCU_1 },   /* 0x1d800000 */
    { Z63_SPI_NP2K_IPCU_0,    Z63_SPI_NP2K_IPCU_1 },     /* 0x1fc00000 */
};

bool z63_dspipc_known(hwaddr off);

uint32_t *z63_dspipc_reg(Z63DspIpc *d, unsigned k, unsigned r);

/* Output 0 reports the first mailbox with an acknowledge outstanding. */
void z63_dspipc_ack_update(Z63DspIpc *d);

/* Put a message from the DSP in its mailbox and raise output 1. */
void z63_dspipc_post(Z63DspIpc *d, const uint32_t *w, unsigned n);

bool z63_dspipc_busy(Z63DspIpc *d);

/* The next queued reply, once the mailbox is free. */
void z63_dspipc_next(Z63DspIpc *d);

void z63_dspipc_boot(void *opaque);

/* The DSP's control window: +0x024 = 1 starts a boot sequence and +0x028
 * written 0 ends it (sub_40C0A52C, then sub_40C0A5F4 at 0x40c0a5fc). */
void z63_dspipc_core_write(void *opaque, hwaddr off, uint32_t value);

uint64_t z63_dspipc_read(void *opaque, hwaddr off, unsigned size);

void z63_dspipc_write(void *opaque, hwaddr off, uint64_t value,
                             unsigned size);

static const MemoryRegionOps z63_dspipc_ops = {
    .read = z63_dspipc_read,
    .write = z63_dspipc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

uint64_t z63_dsp_run_read(void *opaque, hwaddr off, unsigned size);

void z63_dsp_run_write(void *opaque, hwaddr off, uint64_t value,
                              unsigned size);

static const MemoryRegionOps z63_dsp_run_ops = {
    .read = z63_dsp_run_read,
    .write = z63_dsp_run_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 2, .max_access_size = 4 },
};

/* Over each DSP window's +0x2000 page, which the window otherwise serves
 * as one storage word (+0x2000, kept here as offset 0). */
void z63_dspipc_init(Object *owner, MemoryRegion *sysmem,
                            DeviceState *gic, Z63RegWindow *cores);

#endif /* HW_ARM_NIKON_Z63_DSPIPC_H */

#endif /* HW_ARM_NIKON_Z63_DSPIPC_PUBLIC_H */
