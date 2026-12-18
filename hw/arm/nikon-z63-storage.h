/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_Z63_STORAGE_PUBLIC_H
#define HW_ARM_NIKON_Z63_STORAGE_PUBLIC_H

/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Nikon Z 6III (EXPEED 7) research machine -- the storage band,
 * 0x17800000 - 0x17900000.
 *
 * This is not a header in the usual sense: it is the storage device model,
 * written as one file so that nikon-z63.c can take it with a single
 * #include and nothing else. It uses z63_stop_read() / z63_stop_write()
 * from that file, so it must be included after they are defined. The exact
 * lines to add are at the bottom.
 *
 * The register map, with the firmware address behind every entry, is in
 * docs/storage-registers.md. Read that first; this file only repeats as
 * much of it as is needed to justify a line of code.
 *
 * ------------------------------------------------------------------
 * WHAT THE BLOCK IS
 * ------------------------------------------------------------------
 *
 * Two SD host controllers using the published SD Host Controller Standard
 * register layout, one of them SD-4.x with the UHS-II extension. The
 * identification is from the code, not from the address or a device tree:
 *
 *   - The image's own interrupt-source name table at VA 0x41847c20 reads
 *     EXS_SDIO_ALL / EXS_SDIO_SD_CARD / EXS_SDIO_PME, then
 *     EXS_UHS2_1_F_SDH30_{ALL,SD_CARD,WAKEUP} and
 *     EXS_UHS2_1_F_SDH40_{ALL,SD_CARD}. F_SDH30 and F_SDH40 are the
 *     Socionext SD Host Controller 3.0 and 4.0 IP names.
 *   - 0x40291254 writes 0x0CDB0000 to 0x1782000C, which as the standard
 *     {Transfer Mode, Command} pair is MAKE_CMD(STOP_TRANSMISSION, R1b |
 *     CRC | INDEX | ABORT) -- an SDHCI command word, verbatim.
 *   - 0x4029122C waits for (~present_state & 0x00F00000) == 0, the
 *     standard DAT[3:0] signal-level field.
 *   - Responses are masked with SD R1 error bit sets (0x073E0000 at
 *     0x4029122C; 0xC7380000, 0xC7180000, 0x21180000 on the byte-swapped
 *     UHS-II response).
 *   - 0x4028ECD4 performs the published UHS-II bring-up: Capabilities bit
 *     35 "UHS-II Supported", Host Control 2 UHS2_INTERFACE_ENABLE and
 *     UHS_MODE_SELECT = 7, VDD2 at 1.8 V, then Present State bit 31
 *     "UHS-II interface detection" and bit 30 "lane synchronization".
 *
 * Nothing here is inferred from the Z 6III Linux device tree. That tree's
 * sdhci@0x17830000 node is NOT in this component -- the image contains no
 * flattened device tree at all and never references 0x17830000.
 *
 * ------------------------------------------------------------------
 * THE THREE WINDOWS, AND THE ONE THING THAT IS NOT PROVEN
 * ------------------------------------------------------------------
 *
 *   0x17820000  "SDIO"   standard register set at +0x000,
 *                        vendor/PHY words at +0x100 .. +0x250.
 *                        Driven by 0x4028d24c-0x4029acfc.
 *   0x17828000  "UHS2L"  five registers: 0x60, 0x78, 0x7C, 0x94, 0xFC.
 *                        Driven only by the UHS-II bring-up/teardown
 *                        (0x4028ecd4, 0x4029b834, 0x402a2bf0, 0x402a2d14).
 *   0x17828200  "SDH40"  standard register set at +0x000 with the UHS-II
 *                        block at +0x080 and vendor words at +0x100.
 *                        Driven by 0x4029b154-0x402a39a8.
 *
 * That the SDH40 set is based at 0x17828200 and not at 0x17828000 is
 * proven, not assumed: +0x2C behaves as Clock Control (bit 0 enable, bit 1
 * stable polled at 0x4028EE68, bit 2 SD clock enable), +0x24 as Present
 * State (Command Inhibit, Space/Data Available, UHS-II detect at bit 31),
 * +0x40 as Capabilities (max block length extracted with UBFX #16,#2 at
 * 0x4029F304), +0x3E as Host Control 2 and +0x80..+0xCC as the UHS-II
 * block. Read as offsets from 0x17828000 those decode as nothing.
 *
 * What is NOT proven is what the 0x17828000 page is. Its 0xFC is read
 * exactly the way the SDIO file's 0xFC is -- as {Slot Interrupt Status,
 * Host Controller Version} gating ADMA2 -- which argues it is the F_SDH30
 * standard register set of the same slot. But its other four registers are
 * not at standard offsets. Both readings are left open here and the four
 * registers are modeled from observed behaviour only.
 *
 * ------------------------------------------------------------------
 * WHAT THIS MODEL DOES AND REFUSES TO DO
 * ------------------------------------------------------------------
 *
 * The firmware's own SD HAL reaches the UHS2L and SDH40 files with 32-bit
 * LDR W / STR W; there is not one byte or halfword access. 16-bit and
 * 8-bit register fields are reached by read-modify-write of the containing
 * word (0x4028EE1C-0x4028EE34 preserves bits 16-31 while setting bit 0 of
 * Clock Control). Those two files, and the vendor overlay, therefore only
 * answer word accesses and stop on anything else. The SDIO standard window
 * is QEMU's hw/sd/sdhci.c and accepts the access sizes its own model
 * supports.
 *
 * Registers the firmware writes and reads back are plain storage: handing
 * back what the guest itself wrote invents nothing. In the custom
 * UHS2L/SDH40 files, registers whose value the *link* produces are refused,
 * because there is no UHS-II link in this machine and a plausible-looking
 * answer would be a fabrication:
 *
 *   Buffer Data Port       refused both ways. A write would make the
 *                          firmware believe data left the host.
 *   Response registers     refused. These are card data.
 *   ADMA Error Status      refused. Only read after an error this model
 *                          never raises.
 *   Capabilities           refused unless caps_stub (see below).
 *   Host Controller Ver.   refused unless caps_stub.
 *   Vendor strap +0x104    refused until written, and the firmware never
 *                          writes it -- so it always stops, at 0x402A2FBC.
 *
 * The per-offset tables below come from the addresses the image actually
 * builds, so they are necessarily incomplete in one specific way: an
 * offset reached as base+offset never appears as a constant. This band
 * does that constantly -- 0x4028EEFC reaches 0x1782823C as
 * [0x17828224 + 0x18], and 0x4029F1E0 reaches 0x17828280 as
 * [0x17828240 + 0x40] -- and the offsets found that way are in the tables,
 * but there is no way to prove no others exist. An offset this model has
 * not seen therefore stops with its PC rather than being absorbed, which
 * is how the gap gets closed. (The board's EMIO comment makes the same
 * point about the 0x0e000000 banks, for the same reason.)
 *
 * Four things ARE answered, each a handshake the firmware itself defines,
 * and each marked DECLARED CHOICE where the model asserts an outcome that
 * real hardware could refuse: internal clock stable, Execute Tuning
 * completion, UHS-II software reset completion, and the two lower-page
 * sequencer status bits. They are listed at their classifiers below.
 *
 * The SDIO standard register window (0x17820000..0x178200ff) is QEMU's
 * hw/sd/sdhci.c, not a hand-written register file. That is the same IP
 * block the Linux host at 0x17830000 already uses, and it supplies the
 * command/response/PIO/ADMA behaviour, Present State and card-detect
 * semantics the firmware expects. A real SD card (hw/sd/sd.c) can be
 * attached to it with -drive if=sd; without one the slot is empty. The
 * vendor words at +0x100..+0x2ff stay here as a regwindow overlay, because
 * only this image's SD HAL writes them.
 *
 * ------------------------------------------------------------------
 * NOT MODELED ON PURPOSE
 * ------------------------------------------------------------------
 *
 * 0x17800000, 0x17840000 and 0x17880000 are inside the band but are driven
 * by a code region that shares nothing with the SD HAL: 0x40c5deb4-
 * 0x40c5e934, 0x40c5ea9c-0x40c6023c and 0x40c717ec-0x40c7187c respectively,
 * and not one function touches both. The 0x17880000 one materialises
 * 0x1788C110, the DesignWare USB 3 GCTL offset, and the same interrupt-name
 * table two rows below the SD entries reads EXS_USB3_TYPE_C_CONTROLLER, so
 * that one is a USB 3 host. They are left to the board's existing unmapped
 * trap, which stops with the PC -- a better starting point for them than a
 * storage model pretending to own them.
 *
 * No interrupt is wired. The name table gives eight interrupt names for
 * this band but the image's binding of name to SPI number was not traced,
 * so inventing an SPI would be inventing wiring.
 */
#ifndef HW_ARM_NIKON_Z63_STORAGE_H
#define HW_ARM_NIKON_Z63_STORAGE_H

#include "hw/sd/sd.h"
#include "hw/sd/sdhci.h"
#include "hw/qdev-properties.h"
#include "system/blockdev.h"

/* The board's refusal helpers, defined further down the same translation
 * unit in nikon-z63.c (around lines 791 and 801). They are forward-declared
 * here so that this file can be included ABOVE `typedef struct
 * NikonZ63State`, which is where the machine needs Z63StorageState as a
 * member. Nothing in this file is called before those definitions exist. */
void z63_stop_read(const char *block, hwaddr addr, unsigned size);
void z63_stop_write(const char *block, hwaddr addr, unsigned size,
                           uint64_t value);

/* Window bases and the span each one's own references bound.
 *
 * SDIO highest referenced offset  0x250 (0x4028D608)  -> 0x300
 * UHS2L highest referenced offset 0x0FC (0x4029B8CC)  -> 0x200
 * SDH40 highest referenced offset 0x118 (0x4029CAB0)  -> 0x200
 *
 * Nothing beyond those spans is mapped, so an access past them stops with
 * its PC through the board's unmapped trap rather than being absorbed. */
#define Z63_SDIO_BASE       0x17820000ULL
#define Z63_SDIO_SIZE       0x300
#define Z63_UHS2L_BASE      0x17828000ULL
#define Z63_UHS2L_SIZE      0x200
#define Z63_SDH40_BASE      0x17828200ULL
#define Z63_SDH40_SIZE      0x200

#define Z63_SD_FILES        3
#define Z63_SD_MAX_WORDS    (Z63_SDIO_SIZE / 4)

/* ------------------------------------------------------------------ */
/* Present State (+0x24 of either standard file).                      */
/*                                                                    */
/* Bit names are from the published SD Host Controller Standard. Only  */
/* the bits listed with a firmware address are ever read by this       */
/* image; the others are named for orientation only.                   */
/*                                                                    */
/*   0  Command Inhibit (CMD)   read 0x40290DCC, 0x402A1E90 (& 1)      */
/*   1  Command Inhibit (DAT)   read 0x40291308 (TST #3)               */
/*  10  Buffer Write Enable     read 0x402998A8, 0x402A1E90 (& 0x400)  */
/*  11  Buffer Read Enable      read 0x4028F7D8, 0x4029F374            */
/*  16  Card Inserted           read 0x4028F104 (TBZ #16)              */
/*  17  Card State Stable       not read                                */
/*  18  Card Detect Pin Level   not read                                */
/*  19  Write Protect Pin Level not read                                */
/* 20-23 DAT[3:0] Signal Level  read 0x4029122C tail                   */
/*  24  CMD Signal Level        not read                                */
/*  29  In Dormant State        read 0x402A2C38 (TBNZ #0x1D)           */
/*  30  Lane Synchronization    read 0x4028F0B8 (TBNZ #0x1E)           */
/*  31  UHS-II If Detection     read 0x4028EF4C (TBNZ #0x1F)           */
/* ------------------------------------------------------------------ */
#define Z63_SD_PS_CMD_INHIBIT    (1u << 0)
#define Z63_SD_PS_DAT_INHIBIT    (1u << 1)
#define Z63_SD_PS_SPACE_AVAIL    (1u << 10)
#define Z63_SD_PS_DATA_AVAIL     (1u << 11)
#define Z63_SD_PS_CARD_INSERTED  (1u << 16)
#define Z63_SD_PS_CARD_STABLE    (1u << 17)
#define Z63_SD_PS_CD_PIN_LEVEL   (1u << 18)
#define Z63_SD_PS_WP_PIN_LEVEL   (1u << 19)
#define Z63_SD_PS_DAT_LEVEL      (0xfu << 20)
#define Z63_SD_PS_CMD_LEVEL      (1u << 24)
#define Z63_SD_PS_DORMANT        (1u << 29)
#define Z63_SD_PS_LANE_SYNC      (1u << 30)
#define Z63_SD_PS_UHS2_DETECT    (1u << 31)

/* DECLARED CONFIGURATION, not measured hardware: an empty slot in the
 * idle UHS-II SDH40 file. (The SDIO standard window is QEMU's SDHCI and
 * has its own, real Present State.) Every bit is a decision:
 *
 *   CARD_STABLE set, CARD_INSERTED and CD_PIN_LEVEL clear
 *     -- "card detect has settled and there is no card". 0x4028F104
 *        branches on CARD_INSERTED, so this is the branch taken.
 *   WP_PIN_LEVEL set -- in the standard, 1 means "write enabled". Nothing
 *        in this image reads it; set rather than clear so that if some
 *        path starts reading it, it does not see a write-protected card
 *        that was never declared.
 *   DAT_LEVEL all four high -- the idle, pulled-up state of DAT[3:0].
 *        0x4029122C waits for exactly this before it considers the card
 *        not busy, so answering it is required to get past that wait.
 *   CMD_LEVEL set -- same reasoning, idle CMD line.
 *   CMD_INHIBIT, DAT_INHIBIT, SPACE_AVAIL, DATA_AVAIL clear
 *     -- no command in flight and no buffer ready. Clear SPACE_AVAIL and
 *        DATA_AVAIL are what keep the PIO loops at 0x402A3324 / 0x402A3670
 *        out of the Buffer Data Port, which this model refuses.
 *   DORMANT clear -- an idle controller is not dormant. 0x402A2C38 polls
 *        it until set, so that poll times out (250 ms) and the caller
 *        continues anyway, which is what it does on a real timeout too.
 *   LANE_SYNC and UHS2_DETECT clear -- there is no UHS-II card. 0x4028EF4C
 *        reads UHS2_DETECT and, finding it clear, runs the full UHS-II
 *        teardown at 0x4028EF64-0x4028F08C and returns failure; the caller
 *        at 0x4028D608 falls back to the SDIO path. That whole sequence is
 *        real firmware, exercised by this choice.
 */
#define Z63_SD_PRESENT_EMPTY                                           \
    (Z63_SD_PS_CARD_STABLE | Z63_SD_PS_WP_PIN_LEVEL |                  \
     Z63_SD_PS_DAT_LEVEL   | Z63_SD_PS_CMD_LEVEL)

/* Clock Control, the low halfword of +0x2C. */
#define Z63_SD_CLK_INT_EN        (1u << 0)
#define Z63_SD_CLK_INT_STABLE    (1u << 1)
#define Z63_SD_CLK_SD_EN         (1u << 2)
/* Software Reset, the top byte of the same word: bit 24 all, 25 cmd,
 * 26 dat. 0x402912B4 polls bits 25,26 for zero before issuing a command. */
#define Z63_SD_SWRESET_MASK      (7u << 24)

/* Host Control 2 lives in the top halfword of +0x3C, so its bit n is bit
 * n+16 of the word the firmware actually accesses. */
#define Z63_SD_HC2_VDD180        (1u << 19) /* HC2 bit 3,  0x402987C0    */
#define Z63_SD_HC2_DRV_TYPE      (3u << 20) /* HC2 bits 4-5              */
#define Z63_SD_HC2_EXEC_TUNING   (1u << 22) /* HC2 bit 6,  0x4029427C    */
#define Z63_SD_HC2_TUNED_CLK     (1u << 23) /* HC2 bit 7                 */
#define Z63_SD_HC2_UHS2_IF_EN    (1u << 24) /* HC2 bit 8,  0x4028EE10    */
#define Z63_SD_HC2_V4_MODE       (1u << 28) /* HC2 bit 12, 0x4028EF18    */

/* UHS-II Software Reset, low halfword of +0xC0. 0x402A0E3C spins while
 * bit 1 reads 1; 0x4029B764 skips status collection while it is set. */
#define Z63_SD_UHS2_RESET_SD     (1u << 1)

/* ------------------------------------------------------------------ */
/* Capabilities and Host Controller Version: refused unless asked for. */
/*                                                                    */
/* There is no capabilities dump anywhere in the image, so the real    */
/* values are not recoverable. What IS recoverable is which bits the    */
/* firmware tests, and therefore which value is coherent with a model  */
/* that implements PIO and nothing else. Setting caps_stub supplies     */
/* that value and logs it; leaving it clear stops at the first read,    */
/* which is 0x4028FFDC for the SDIO file and 0x4029B8B0 for SDH40.      */
/*                                                                    */
/* Capabilities[31:0] -- every bit a decision:                          */
/*   16-17 Max Block Length = 0 -> 512 bytes. Derived, not chosen: both  */
/*         PIO loops move blocks * 128 dwords (0x402A3324, 0x402A3670),  */
/*         i.e. 512 bytes per block, and 0x4029F304 only ever compares   */
/*         512 << n against the configured block size.                   */
/*   19 ADMA2, 20 ADMA1, 22 SDMA all clear. DECLARED: this model has no  */
/*         descriptor engine, so claiming a DMA mode would promise a     */
/*         transfer it cannot perform. With them clear, 0x4028FF18 and   */
/*         0x4029B834 both return "unavailable" for every mode, the DMA  */
/*         selector stays 0, and every transfer path takes its PIO arm.  */
/*         This is NOT a claim that the silicon lacks ADMA2 -- it plainly */
/*         has an ADMA Error Status register at +0x54.                    */
/*   18 8-bit, 26 VDD 1.8 V capable, and everything else clear:          */
/*         UNMEASURED. 26 is read (0x402954B0, TBZ #0x1A) and the bit==0  */
/*         branch is taken without the model knowing whether that is      */
/*         right. The others are never read.                             */
/*                                                                    */
/* Capabilities[63:32] -- bit 3 only. 0x4028EE9C/0x4028EEA0 reads it as   */
/*   "UHS-II Supported" and 0x4028ECD4 gives up immediately if it is      */
/*   clear. DECLARED set, consistent with the EXS_UHS2_1_F_SDH40_* names  */
/*   in the image's own interrupt table, because it is what lets the      */
/*   bring-up in docs/storage-registers.md 6.3 actually run.             */
/*                                                                    */
/* Host Controller Version at +0xFC is the one value here that the        */
/* firmware itself pins down. 0x4028FF18 requires the Vendor Version byte */
/* at 0xFF to equal 1 for ADMA2 and the Specification Version byte at     */
/* 0xFE to equal 1 for ADMA1, so 0x01010000 is the only word that passes  */
/* both tests. Specification Version 1 is SD Host Controller 2.00. The    */
/* low halfword is Slot Interrupt Status, 0 = no slot interrupt pending.  */
/* The SDH40 side's test is weaker: 0x4029B8D0 only needs >= 0x10000.     */
/* ------------------------------------------------------------------ */
#define Z63_SD_CAPS_LO_STUB   0x00000000u
#define Z63_SD_CAPS_HI_STUB   0x00000008u /* bit 3: UHS-II Supported */
#define Z63_SD_VERSION_STUB   0x01010000u

/* ------------------------------------------------------------------ */
/* Lower-page sequencer status, 0x17828060 and 0x1782807C.             */
/*                                                                    */
/* DECLARED CHOICE. Each of these is read in exactly one situation in   */
/* the whole image -- inside a bounded wait for one specific value --   */
/* and the model answers that wait and claims nothing else. What the    */
/* registers control is not known (docs/storage-registers.md 4, 9).     */
/*                                                                    */
/*   0x60 bit 1  polled for 0 at 0x4028EFAC and 0x402A2CC8, 250 ms.     */
/*               Answered 0, i.e. "the sequencer is not busy".          */
/*   0x7C bit 0  polled for 1 at 0x4028F044, 250 ms.                    */
/*               Answered 1, i.e. "the sequence completed".             */
/*                                                                    */
/* Every other bit of both words reads 0 because nothing reads them.    */
/* Real hardware can fail either wait; this model cannot express that.  */
/* ------------------------------------------------------------------ */
#define Z63_SD_UHS2L_060_VALUE   0x00000000u
#define Z63_SD_UHS2L_07C_VALUE   0x00000001u

typedef enum Z63SdFileKind {
    Z63_SD_FILE_SDIO,
    Z63_SD_FILE_UHS2L,
    Z63_SD_FILE_SDH40,
} Z63SdFileKind;

/* Per-register policy. Everything not given a class below is Z63_SD_STOP:
 * no firmware address builds it, so there is nothing to model and a read
 * of it is a lead, not a value. */
typedef enum Z63SdClass {
    Z63_SD_STOP = 0,     /* refuse both directions                      */
    Z63_SD_CTRL,         /* read-modify-written by the guest: storage    */
    Z63_SD_WO,           /* only ever written: store, refuse reads       */
    Z63_SD_STRAP,        /* never written by the guest: refuse reads     */
    Z63_SD_CLOCK,        /* +0x2c, with the internal-clock handshake     */
    Z63_SD_PRESENT,      /* +0x24, the declared empty-slot vector        */
    Z63_SD_INTSTAT,      /* +0x30, write-1-to-clear                      */
    Z63_SD_HC2,          /* +0x3c, with Execute Tuning self-clearing     */
    Z63_SD_CAPS_LO,      /* +0x40                                        */
    Z63_SD_CAPS_HI,      /* +0x44                                        */
    Z63_SD_VERSION,      /* +0xfc                                        */
    Z63_SD_FIFO,         /* +0x20, Buffer Data Port: always refused      */
    Z63_SD_RESP,         /* response registers: always refused           */
    Z63_SD_UHS2_RESET,   /* +0xc0, bit 1 self-clearing                   */
    Z63_SD_UHS2_ERR,     /* +0xc4, write-1-to-clear                      */
    Z63_SD_SEQ_060,      /* lower page +0x60                             */
    Z63_SD_SEQ_07C,      /* lower page +0x7c                             */
} Z63SdClass;

typedef struct Z63StorageState Z63StorageState;

typedef struct Z63SdFile {
    Z63StorageState *s;
    const char *name;
    hwaddr base;
    uint32_t size;
    Z63SdFileKind kind;
    MemoryRegion region;
    uint32_t words[Z63_SD_MAX_WORDS];
    bool written[Z63_SD_MAX_WORDS];
} Z63SdFile;

struct Z63StorageState {
    Z63SdFile file[Z63_SD_FILES];
    Z63RegWindow sdio_vendor;
    DeviceState *sdhci;
    /* Set by -machine storage-caps=stub (see the wiring note at the end).
     * Off by default so an unmodified run stops at the first Capabilities
     * read and says so, instead of being handed a declared value it never
     * asked for. */
    bool caps_stub;
};

/* ------------------------------------------------------------------ */
/* Classifiers. Each case carries the firmware address that justifies   */
/* it; docs/storage-registers.md has the full table and the rest of the */
/* evidence for each one.                                              */
/* ------------------------------------------------------------------ */

Z63SdClass z63_sdio_class(hwaddr off);

Z63SdClass z63_uhs2l_class(hwaddr off);

Z63SdClass z63_sdh40_class(hwaddr off);

Z63SdClass z63_sd_class(const Z63SdFile *f, hwaddr off);

/* ------------------------------------------------------------------ */
/* Access handlers                                                     */
/* ------------------------------------------------------------------ */

uint64_t z63_sd_read(void *opaque, hwaddr off, unsigned size);

void z63_sd_write(void *opaque, hwaddr off, uint64_t value,
                         unsigned size);

static const MemoryRegionOps z63_sd_ops = {
    .read = z63_sd_read,
    .write = z63_sd_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    /* Every access in the band is a 32-bit LDR W / STR W, so a non-word
     * access is a path this model has not seen: let it reach the handlers,
     * which stop and report it, rather than having QEMU split or widen it
     * silently. */
    .valid = { .min_access_size = 1, .max_access_size = 8 },
    .impl  = { .min_access_size = 1, .max_access_size = 8 },
};

/* ------------------------------------------------------------------ */
/* Reset and construction                                              */
/* ------------------------------------------------------------------ */

/* Reset values.
 *
 * Every control and configuration register comes up 0 and is marked
 * unwritten. 0 is NOT measured on this body: it is the reset value the
 * published SD Host Controller Standard gives for the control and
 * configuration registers, and some value has to be supplied because the
 * firmware's first access to most of them is a read-modify-write
 * (0x4028EE10 on Host Control 2, 0x4028EECC on Power Control, 0x4029F320
 * on UHS-II Block Size). The registers where a reset value would be a
 * claim about the hardware instead -- Capabilities, Host Controller
 * Version, the vendor strap, Present State, the data and response ports --
 * do not read from this array at all. */
void z63_storage_reset(Z63StorageState *s);

void z63_create_storage(Z63StorageState *s, Object *owner,
                               MemoryRegion *sysmem);

#endif /* HW_ARM_NIKON_Z63_STORAGE_H */

/* ------------------------------------------------------------------ */
/* WIRING -- the exact lines to add to hw/arm/nikon-z63.c              */
/* ------------------------------------------------------------------ */
/*                                                                    */
/* 1. Immediately ABOVE the line                                       */
/*                                                                    */
/*        typedef struct NikonZ63State NikonZ63State;                  */
/*                                                                    */
/*    (around line 427, just after the `#define Z63_ROM_SIZE` line),    */
/*    add:                                                             */
/*                                                                    */
/*        #include "hw/arm/nikon-z63-storage.h"                        */
/*                                                                    */
/*    It must be above the machine struct, because step 2 puts a        */
/*    Z63StorageState inside it. It does not need to be below           */
/*    z63_stop_read/z63_stop_write: those are forward-declared at the   */
/*    top of this file and nothing here runs before they are defined.   */
/*    Anywhere after nikon-z63.c's own #include block works.            */
/*                                                                    */
/* 2. In struct NikonZ63State, next to the other device state (e.g.    */
/*    just above the `uint8_t soc_revision;` pair at the end), add one  */
/*    field:                                                           */
/*                                                                    */
/*        Z63StorageState storage; / * SD host band, 0x17820000 * /     */
/*                                                                    */
/* 3. In z63_init(), beside the other memory_region_add_subregion      */
/*    calls (e.g. after the SPI controller block around line 2896),     */
/*    add two lines:                                                   */
/*                                                                    */
/*        / * SD host controllers (see docs/storage-registers.md). * /  */
/*        z63_create_storage(&s->storage, OBJECT(machine), sysmem);     */
/*                                                                    */
/*    `machine` and `sysmem` are already in scope there.               */
/*                                                                    */
/* 4. OPTIONAL, and only if you want the firmware to get past the      */
/*    first Capabilities read. Mirror the rom-page-stub property:       */
/*                                                                    */
/*    next to z63_prop_get_rom_page_stub (around line 3083):            */
/*                                                                    */
/*        static bool z63_prop_get_storage_caps_stub(Object *obj,        */
/*                                                   Error **errp)       */
/*        {                                                             */
/*            NikonZ63State *s = NIKON_Z63(obj);                        */
/*            return s->storage.caps_stub;                              */
/*        }                                                             */
/*                                                                     */
/*        static void z63_prop_set_storage_caps_stub(Object *obj,        */
/*                                                   bool value,         */
/*                                                   Error **errp)       */
/*        {                                                             */
/*            NikonZ63State *s = NIKON_Z63(obj);                        */
/*            s->storage.caps_stub = value;                             */
/*        }                                                             */
/*                                                                     */
/*    and next to the object_class_property_add_bool for               */
/*    "rom-page-stub" (around line 3160):                               */
/*                                                                     */
/*        object_class_property_add_bool(oc, "storage-caps-stub",        */
/*            z63_prop_get_storage_caps_stub,                           */
/*            z63_prop_set_storage_caps_stub);                          */
/*        object_class_property_set_description(oc, "storage-caps-stub", */
/*            "Answer the SD hosts' Capabilities and Host Controller "   */
/*            "Version registers with declared values instead of "       */
/*            "stopping. The values are derived from what the firmware " */
/*            "tests and are logged at startup; they are not measured "  */
/*            "from the camera. Off by default.");                      */
/*                                                                     */
/*    Then run with -machine storage-caps-stub=on.                      */
/*                                                                     */
/* 5. If the board ever grows a per-device reset path, call              */
/*    z63_storage_reset(&s->storage) from it. Construction already      */
/*    calls it once, so nothing is needed for a cold boot.              */
/*                                                                    */
/* ------------------------------------------------------------------ */
/* WHAT TO EXPECT ON THE FIRST RUN                                     */
/* ------------------------------------------------------------------ */
/*                                                                    */
/* Without storage-caps-stub: the SDIO init at 0x4028D608 runs the      */
/* vendor configuration and the internal-clock handshake, then stops on */
/* the Capabilities read at 0x4028FFDC. That stop is the expected       */
/* result, and the PC in the log is the one named here.                  */
/*                                                                    */
/* With storage-caps-stub=on: the SDIO probe selects PIO, the UHS-II    */
/* bring-up at 0x4028ECD4 runs all the way to the Present State bit 31  */
/* test at 0x4028EF4C, finds no UHS-II card, runs the full teardown and  */
/* returns failure to 0x4028D608, which falls back to the SDIO path.    */
/* That path then stops the first time it wants card data -- a Response  */
/* register read at or near 0x402905FC, or the Present State card-detect */
/* branch at 0x4028F104 taking its no-card arm. Which of those comes     */
/* first has not been predicted here; the log will say.                  */
/* ------------------------------------------------------------------ */

#endif /* HW_ARM_NIKON_Z63_STORAGE_PUBLIC_H */
