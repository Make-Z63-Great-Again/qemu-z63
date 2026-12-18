// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"

Z63SdClass z63_sdio_class(hwaddr off)
{
    switch (off) {
    case 0x000: return Z63_SD_CTRL;   /* SDMA System Address / Arg 2
                                       * 0x40290144, 0x40293F74           */
    case 0x004: return Z63_SD_CTRL;   /* {Block Size, Block Count}
                                       * 0x40290848, 0x40293F94           */
    case 0x008: return Z63_SD_WO;     /* Argument 1, 32 write sites, never
                                       * read: 0x4028F700, 0x40290570 ...  */
    case 0x00c: return Z63_SD_CTRL;   /* {Transfer Mode, Command}: read at
                                       * 0x40291090 for Command bit 5,
                                       * written 0x0CDB0000 at 0x40291254  */
    case 0x010: case 0x014:
    case 0x018: case 0x01c:
        return Z63_SD_RESP;           /* Response 0-3: 0x402905FC (+30),
                                       * 0x40298E78 for +0x1c              */
    case 0x020: return Z63_SD_FIFO;   /* Buffer Data Port: 0x40299688 write
                                       * loop, 0x40298B98 read             */
    case 0x024: return Z63_SD_PRESENT;
    case 0x028: return Z63_SD_CTRL;   /* {Host Control, Power Control,
                                       * Block Gap, Wakeup}: byte-wise RMW
                                       * at 0x40293C00, bit 8 read back at
                                       * 0x4028FD28                        */
    case 0x02c: return Z63_SD_CLOCK;
    case 0x030: return Z63_SD_INTSTAT;
    case 0x034: return Z63_SD_CTRL;   /* Int Status Enable:  0x4028D698    */
    case 0x038: return Z63_SD_CTRL;   /* Int Signal Enable:  0x40293DCC    */
    case 0x03c: return Z63_SD_HC2;
    case 0x040: return Z63_SD_CAPS_LO;
    case 0x044: return Z63_SD_CAPS_HI;
    case 0x054: return Z63_SD_STRAP;  /* ADMA Error Status, read at
                                       * 0x40299C34, never written         */
    case 0x0fc: return Z63_SD_VERSION;
    case 0x100: return Z63_SD_CTRL;   /* vendor (F_SDH30_AHB_CONFIG's
                                       * offset): sub_402925BC clears bit 6
                                       * by RMW, read at 0x402926d8 with
                                       * the base held as 0x17820004       */
    case 0x108: case 0x10c:
        return Z63_SD_CTRL;           /* vendor, tuning-adjacent:
                                       * 0x4029435C, 0x402942E8            */
    case 0x124: return Z63_SD_CTRL;   /* vendor, |= 0x200 at 0x4028D7DC    */
    case 0x1e0: case 0x1e4:
        return Z63_SD_WO;             /* vendor pair, 0x4028D700:
                                       * 0x1e4 = 0x000F0101 then 0x1e0 = 0 */
    case 0x200: return Z63_SD_WO;     /* vendor gate: 0/1 around the 0x210
                                       * .. 0x250 writes (0x4028D638), and
                                       * 0/0x10000 at 0x4028ED2C           */
    case 0x204: return Z63_SD_CTRL;   /* vendor: 0x4028F8E4, 0x40298F3C    */
    case 0x210: return Z63_SD_CTRL;   /* vendor, |= 2 at 0x40292790        */
    case 0x224:
        /* Was Z63_SD_WO on the one write seen first. The MCU-driven start
         * found the other path in the same init, sub_4028D608 with X22 =
         * 0x178201e0: store 0x1100000, then read-modify-write --
         *
         *     LDR  W9, [X22,#0x44]     ; 0x4028d720, the read that stopped
         *     ORR  W9, W9, #0x20000
         *     STR  W9, [X22,#0x44]     ; then the same again with 0x10
         *
         * -- so it reads back what was written: storage. */
        return Z63_SD_CTRL;
    case 0x230:
        /* Was Z63_SD_WO on the strength of the one write at 0x4028D608.
         * The machine found the other path: sub_4028D2xx holds 0x17820200
         * in a register and read-modify-writes +0x30 of it --
         *
         *     LDR  W8, [X25,#0x30]     ; 0x4028d310, the read that stopped
         *     AND  W8, W8, #0xfffffff0
         *     ORR  W8, W8, #1
         *     STR  W8, [X25,#0x30]     ; 0x4028d31c
         *
         * -- so the low nibble is a field the firmware edits in place and
         * the register reads back. Storage, like any other control word;
         * no meaning is claimed for the nibble.                           */
        return Z63_SD_CTRL;
    case 0x250: return Z63_SD_WO;     /* vendor = 0x00003200, 0x4028D608   */
    default:    return Z63_SD_STOP;
    }
}

Z63SdClass z63_uhs2l_class(hwaddr off)
{
    switch (off) {
    case 0x060: return Z63_SD_SEQ_060;
    case 0x078: return Z63_SD_WO;     /* enable: 1 at 0x4028EE18 before the
                                       * internal clock, 0 at 0x4028EFD4   */
    case 0x07c: return Z63_SD_SEQ_07C;
    case 0x094: return Z63_SD_CTRL;   /* link/PHY config plus a bit-0
                                       * strobe. 0x4028EF64: = 0, = 0x4050,
                                       * |= 1. 0x402A2D30: = 0x4441 or
                                       * 0x4041 then clears bit 0. Read-
                                       * modify-written, so it must read
                                       * back what was written             */
    case 0x0fc: return Z63_SD_VERSION;
    default:    return Z63_SD_STOP;
    }
}

Z63SdClass z63_sdh40_class(hwaddr off)
{
    switch (off) {
    case 0x020: return Z63_SD_FIFO;   /* 0x402A3480 write, 0x402A37E4 read */
    case 0x024: return Z63_SD_PRESENT;
    case 0x028: return Z63_SD_CTRL;   /* Power Control = 0x0F at 0x4028EECC
                                       * then |= 0xB000 at 0x4028EEF8, i.e.
                                       * VDD2 on at 1.8 V -- the UHS-II
                                       * supply. 0x4029B5FC loops while
                                       * (word & 0x1100) != 0              */
    case 0x02c: return Z63_SD_CLOCK;
    case 0x030: return Z63_SD_INTSTAT;
    case 0x034: return Z63_SD_CTRL;   /* Int Status Enable, 42 sites       */
    case 0x038: return Z63_SD_CTRL;   /* Int Signal Enable                 */
    case 0x03c: return Z63_SD_HC2;
    case 0x040: return Z63_SD_CAPS_LO;
    case 0x044: return Z63_SD_CAPS_HI;
    case 0x054: return Z63_SD_STRAP;  /* ADMA Error Status, 0x402A3B54     */
    case 0x058: return Z63_SD_CTRL;   /* ADMA System Address: written at
                                       * 0x4029B93C, read back in the error
                                       * decoder 0x402A3AF8                */
    case 0x080: return Z63_SD_CTRL;   /* UHS-II Block Size, always RMW with
                                       * 0x7000 preserved: 0x4029F320      */
    case 0x084: return Z63_SD_WO;     /* UHS-II Block Count: 0x4029F690    */
    case 0x088: case 0x08c: case 0x090:
    case 0x094: case 0x098:
        return Z63_SD_WO;             /* UHS-II Command Packet, 20 bytes
                                       * written as a block and never read:
                                       * 0x402A1F84 .. 0x402A1FB0          */
    case 0x09c: return Z63_SD_WO;     /* {UHS-II Transfer Mode, Command},
                                       * one word at 0x402A0D8C            */
    case 0x0a0: case 0x0a4: case 0x0a8:
    case 0x0ac: case 0x0b0:
        return Z63_SD_RESP;           /* UHS-II Response: 0x4029F22C,
                                       * 0x402A1FDC, 0x402A2544            */
    case 0x0c0: return Z63_SD_UHS2_RESET;
    case 0x0c4: return Z63_SD_UHS2_ERR;
    case 0x0c8: return Z63_SD_CTRL;   /* UHS-II Err Int Status Enable      */
    case 0x0cc: return Z63_SD_CTRL;   /* UHS-II Err Int Signal Enable      */
    case 0x100: return Z63_SD_CTRL;   /* vendor, 0x4029CB90                */
    case 0x104: return Z63_SD_STRAP;  /* vendor strap: bit 6 selects which
                                       * value 0x402A2D14 writes to the
                                       * lower page's 0x94. Read at
                                       * 0x402A2FBC, never written, and
                                       * there is nothing to derive -- so
                                       * this one always stops             */
    case 0x114: return Z63_SD_CTRL;   /* vendor, 0x4029C9EC                */
    case 0x118: return Z63_SD_CTRL;   /* vendor, 0x4029CAB0                */
    default:    return Z63_SD_STOP;
    }
}

Z63SdClass z63_sd_class(const Z63SdFile *f, hwaddr off)
{
    switch (f->kind) {
    case Z63_SD_FILE_SDIO:  return z63_sdio_class(off);
    case Z63_SD_FILE_UHS2L: return z63_uhs2l_class(off);
    case Z63_SD_FILE_SDH40: return z63_sdh40_class(off);
    default:                return Z63_SD_STOP;
    }
}

uint64_t z63_sd_read(void *opaque, hwaddr off, unsigned size)
{
    Z63SdFile *f = opaque;
    Z63StorageState *s = f->s;
    uint32_t stored;

    if (size != 4 || (off & 3) || off >= f->size) {
        z63_stop_read(f->name, f->base + off, size);
        return 0;
    }
    stored = f->words[off / 4];

    switch (z63_sd_class(f, off)) {
    case Z63_SD_CTRL:
        return stored;

    case Z63_SD_PRESENT:
        /* The declared empty-slot vector. See Z63_SD_PRESENT_EMPTY. */
        return Z63_SD_PRESENT_EMPTY;

    case Z63_SD_CLOCK:
        /* DECLARED CHOICE: Internal Clock Stable reads back 1 once, and
         * only once, the guest has set Internal Clock Enable. This is the
         * handshake at 0x4028EE34 -> 0x4028EE68 (10 ms budget) and
         * 0x4028D784 -> 0x4028D7AC; the model asserts that the clock
         * always locks, which real hardware is free not to do. The
         * Software Reset bits are already cleared at write time, so they
         * read 0 and the poll at 0x402912B4 passes. */
        if (stored & Z63_SD_CLK_INT_EN) {
            return stored | Z63_SD_CLK_INT_STABLE;
        }
        return stored & ~Z63_SD_CLK_INT_STABLE;

    case Z63_SD_INTSTAT:
        /* {Normal, Error} Interrupt Status. Write-1-to-clear storage and
         * nothing else: this model performs no command and no transfer, so
         * it raises no interrupt and this word stays 0. That is not a
         * fabrication, it is the truthful consequence of the model -- the
         * waits in 0x4029B5FC and its five helpers then hit their own
         * timeouts (250-10000 ms) and unwind through their own error
         * paths, which is real firmware. */
        return stored;

    case Z63_SD_HC2:
        /* Execute Tuning is cleared at write time (see the write handler),
         * so a read after a tuning request reports completion. */
        return stored;

    case Z63_SD_CAPS_LO:
        if (!s->caps_stub) {
            z63_stop_read(f->name, f->base + off, size);
            return 0;
        }
        return Z63_SD_CAPS_LO_STUB;

    case Z63_SD_CAPS_HI:
        if (!s->caps_stub) {
            z63_stop_read(f->name, f->base + off, size);
            return 0;
        }
        return Z63_SD_CAPS_HI_STUB;

    case Z63_SD_VERSION:
        if (!s->caps_stub) {
            z63_stop_read(f->name, f->base + off, size);
            return 0;
        }
        return Z63_SD_VERSION_STUB;

    case Z63_SD_UHS2_RESET:
        /* Bit 1 is cleared at write time, so the wait at 0x402A0E3C sees
         * the reset already finished. DECLARED CHOICE: an instantaneous,
         * always-successful reset. */
        return stored;

    case Z63_SD_UHS2_ERR:
        /* UHS-II Error Interrupt Status: write-1-to-clear storage. Stays 0
         * for the same reason as Z63_SD_INTSTAT. */
        return stored;

    case Z63_SD_SEQ_060:
        return Z63_SD_UHS2L_060_VALUE;

    case Z63_SD_SEQ_07C:
        return Z63_SD_UHS2L_07C_VALUE;

    case Z63_SD_STRAP:
        /* Read-only to the firmware, so there is no written value to hand
         * back and no way to derive one. Refuse rather than pick a branch
         * on the guest's behalf. */
        if (!f->written[off / 4]) {
            z63_stop_read(f->name, f->base + off, size);
            return 0;
        }
        return stored;

    case Z63_SD_WO:
        /* Write-only in every path in the image. A read means a path this
         * model has not seen, which is worth stopping for. */
        z63_stop_read(f->name, f->base + off, size);
        return 0;

    case Z63_SD_FIFO:
        /* Buffer Data Port. Answering this would mean inventing card data.
         * The empty-slot Present State keeps both PIO loops away from it,
         * so arriving here means something upstream changed. */
        z63_stop_read(f->name, f->base + off, size);
        return 0;

    case Z63_SD_RESP:
        /* Response registers are card data; see Z63_SD_FIFO. */
        z63_stop_read(f->name, f->base + off, size);
        return 0;

    case Z63_SD_STOP:
    default:
        z63_stop_read(f->name, f->base + off, size);
        return 0;
    }
}

void z63_sd_write(void *opaque, hwaddr off, uint64_t value,
                         unsigned size)
{
    Z63SdFile *f = opaque;
    uint32_t v = (uint32_t)value;
    uint32_t *reg;

    if (size != 4 || (off & 3) || off >= f->size) {
        z63_stop_write(f->name, f->base + off, size, value);
        return;
    }
    reg = &f->words[off / 4];

    switch (z63_sd_class(f, off)) {
    case Z63_SD_CTRL:
    case Z63_SD_WO:
    case Z63_SD_STRAP:
        *reg = v;
        f->written[off / 4] = true;
        return;

    case Z63_SD_CLOCK:
        /* Store the word but never let a Software Reset bit stick: the
         * firmware sets them and then polls them for zero (0x402912B4),
         * which is the standard self-clearing behaviour. Internal Clock
         * Stable is derived on read, so whatever the guest writes into
         * bit 1 (it writes back what it read, 0x4028EE1C-0x4028EE34) is
         * irrelevant. */
        *reg = v & ~Z63_SD_SWRESET_MASK;
        f->written[off / 4] = true;
        return;

    case Z63_SD_HC2:
        /* DECLARED CHOICE: Execute Tuning completes instantly and
         * successfully. 0x4029427C sets it (together with Sampling Clock
         * Select, in one ORR #0xC00000) and polls it for zero as "tuning
         * finished"; clearing it here answers that poll. Real hardware can
         * finish tuning and leave Sampling Clock Select clear to report
         * failure, which this model cannot express -- it keeps whatever
         * the guest wrote into that bit. */
        *reg = v & ~Z63_SD_HC2_EXEC_TUNING;
        f->written[off / 4] = true;
        return;

    case Z63_SD_INTSTAT:
    case Z63_SD_UHS2_ERR:
        /* Write-1-to-clear. The firmware clears exactly the bit it was
         * waiting on (0x402A32E0 writes 0x10, 0x402A3680 writes 0x20,
         * 0x402996A0 writes 0x10) and 0x402A3AF8 writes back the error
         * bits it has handled. */
        *reg &= ~v;
        f->written[off / 4] = true;
        return;

    case Z63_SD_UHS2_RESET:
        /* DECLARED CHOICE: the UHS-II software reset completes before the
         * next read. 0x402A0E3C spins for up to 250 ms while bit 1 reads
         * 1, so a self-clearing bit answers it; nothing about what the
         * reset actually resets is modeled. */
        *reg = v & ~Z63_SD_UHS2_RESET_SD;
        f->written[off / 4] = true;
        return;

    case Z63_SD_PRESENT:
    case Z63_SD_CAPS_LO:
    case Z63_SD_CAPS_HI:
    case Z63_SD_VERSION:
        /* Read-only in the standard, and never written by this firmware. */
        z63_stop_write(f->name, f->base + off, size, value);
        return;

    case Z63_SD_FIFO:
        /* Accepting a Buffer Data Port write would tell the firmware that
         * data left the host when nothing received it. Refuse. */
        z63_stop_write(f->name, f->base + off, size, value);
        return;

    case Z63_SD_RESP:
    case Z63_SD_SEQ_060:
    case Z63_SD_SEQ_07C:
        /* Never written anywhere in the image. */
        z63_stop_write(f->name, f->base + off, size, value);
        return;

    case Z63_SD_STOP:
    default:
        z63_stop_write(f->name, f->base + off, size, value);
        return;
    }
}

void z63_storage_reset(Z63StorageState *s)
{
    for (unsigned i = 0; i < Z63_SD_FILES; i++) {
        memset(s->file[i].words, 0, sizeof(s->file[i].words));
        memset(s->file[i].written, 0, sizeof(s->file[i].written));
    }
}

void z63_create_storage(Z63StorageState *s, Object *owner,
                               MemoryRegion *sysmem)
{
    /* Vendor half of the SDIO window. Offsets are relative to 0x17820100;
     * they are the >= 0x100 cases in z63_sdio_class(). */
    static const uint16_t sdio_vendor_offsets[] = {
        0x000, 0x008, 0x00c, 0x024, 0x0e0, 0x0e4,
        0x100, 0x104, 0x110, 0x124, 0x130, 0x150,
    };
    static const struct {
        const char *name;
        const char *rname;
        hwaddr base;
        uint32_t size;
        Z63SdFileKind kind;
    } files[2] = {
        { "UHS2L", "z63-uhs2-lower", Z63_UHS2L_BASE, Z63_UHS2L_SIZE,
          Z63_SD_FILE_UHS2L },
        { "SDH40", "z63-uhs2-sdh40", Z63_SDH40_BASE, Z63_SDH40_SIZE,
          Z63_SD_FILE_SDH40 },
    };
    DeviceState *sd = qdev_new(TYPE_SYSBUS_SDHCI);

    z63_storage_reset(s);

    qdev_prop_set_uint8(sd, "sd-spec-version", 3);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(sd), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(sd), 0, Z63_SDIO_BASE);
    s->sdhci = sd;

    z63_regwindow_init(owner, sysmem, &s->sdio_vendor, "SDIO-VENDOR",
                       Z63_SDIO_BASE + 0x100, 0x200,
                       sdio_vendor_offsets,
                       ARRAY_SIZE(sdio_vendor_offsets));

    /* -drive if=sd,file=...: a real card in the RTOS-facing slot. QEMU's
     * SDHCI owns the bus; the card answers CID/CSD and block I/O. */
    {
        DriveInfo *dinfo = drive_get(IF_SD, 0, 0);
        BlockBackend *blk = dinfo ? blk_by_legacy_dinfo(dinfo) : NULL;

        if (blk) {
            DeviceState *card = qdev_new(TYPE_SD_CARD);

            qdev_prop_set_drive_err(card, "drive", blk, &error_fatal);
            qdev_realize_and_unref(card,
                                   qdev_get_child_bus(sd, "sd-bus"),
                                   &error_fatal);
            error_report("Z63_SD: card attached to the RTOS SD host at "
                         "0x%llx", (unsigned long long)Z63_SDIO_BASE);
        }
    }

    for (unsigned i = 0; i < ARRAY_SIZE(files); i++) {
        Z63SdFile *f = &s->file[i];

        f->s = s;
        f->name = files[i].name;
        f->base = files[i].base;
        f->size = files[i].size;
        f->kind = files[i].kind;
        assert(f->size / 4 <= Z63_SD_MAX_WORDS);

        memory_region_init_io(&f->region, owner, &z63_sd_ops, f,
                              files[i].rname, f->size);
        memory_region_add_subregion(sysmem, f->base, &f->region);
    }

    if (s->caps_stub) {
        error_report("Z63_STORAGE_CAPS_STUB: the UHS-II files' Capabilities "
                     "and Host Controller Version are being answered with declared "
                     "values, not measured ones: caps[31:0]=0x%08x "
                     "(PIO only, 512-byte blocks), caps[63:32]=0x%08x "
                     "(UHS-II supported), version=0x%08x (spec 2.00, "
                     "vendor 1 -- the only word 0x4028FF18 accepts). "
                     "See the derivation above Z63_SD_CAPS_LO_STUB in "
                     "nikon-z63-storage.h.",
                     Z63_SD_CAPS_LO_STUB, Z63_SD_CAPS_HI_STUB,
                     Z63_SD_VERSION_STUB);
    }
}
