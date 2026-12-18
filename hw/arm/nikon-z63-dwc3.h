/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_Z63_DWC3_PUBLIC_H
#define HW_ARM_NIKON_Z63_DWC3_PUBLIC_H

/*
 * Nikon Z 6III -- the DWC3 at 0x17880000 as a device-mode controller.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The register file in nikon-z63-usb.h carried the driver through its
 * bring-up (core soft reset, command-active bits) and no further, because
 * what is left is not a register but a conversation: a SETUP packet has to
 * be put where the driver is looking, and its arrival posted to the event
 * ring the driver reads. This is that conversation, ported from
 * ../vphone-qemu's hw/usb/apple-dwc3.c (the iPhone board's device-mode
 * DWC3, GPL-2.0-or-later, same authors), with the Z 6III's own subset:
 *
 *   - one event buffer (GEVNTADRLO/HI/SIZ/COUNT at 0xc400..0xc40c, set to
 *     0xa1aa0c000 / 0x1000 by sub_40C70F14; the walker sub_40C6C454 reads
 *     events until GEVNTCOUNT is 0 and writes back what it took);
 *   - sixteen endpoint command blocks (PAR2/PAR1/PAR0/DEPCMD at 0xc800 +
 *     0x10n, composed by sub_40C70378: param << 16 | cmd, CMDIOC when
 *     RUN_STOP is set, CMDACT always);
 *   - the device generic command (DGCMDPAR/DGCMD 0xc710/0xc714), which
 *     the iPhone driver never used: answered as done, nothing else;
 *   - DSTS from the state: CONNECTSPD high speed after a reset, link in
 *     U0, DEVCTRLHLT while the run bit is clear, and the frame number
 *     moving with virtual time (a driver that waits polls it).
 *
 * The bus side is a token interface, z63_dwc3_token(), which is what a
 * host's packets are: a SETUP lands in the descriptor the driver armed on
 * physical endpoint 0, an IN or OUT is moved through the endpoint's
 * descriptor chain (TRBs in the driver's rings, DRAM 0xa1aa09410 +
 * 1040n), and each finished descriptor is handed back (HWO clear, residue
 * and status in its size word). As on the part, a finished descriptor is
 * an event only when it ends the transfer -- LST, or a short OUT packet:
 * XferComplete -- or asks for one (IOC: XferInProgress); the descriptors
 * of a chain in between are silent. (GetObject's data phase is two
 * descriptors, 512 KiB and the rest: an XferComplete for the first has
 * the driver stall both bulk endpoints when the real end comes.) An endpoint
 * with nothing armed answers NAK, and on endpoint 0 says XferNotReady
 * once. The run bit and the bus reset go through the listener and
 * z63_dwc3_bus_reset(). The iPhone model was a QEMU USBDevice through a
 * hook its tree added to the USB core; this tree's core runs control
 * transfers itself and wants them answered at once, which a device that
 * is guest firmware cannot do, so the host (nikon-z63-usbhost.h) calls
 * in directly.
 *
 * This driver numbers its hardware endpoints its own way: hardware
 * endpoint = (bEndpointAddress & 0xf) + 1 (sub_40C70950 at 0x40C70A50),
 * so the PTP interface's 0x81 / 0x02 / 0x83 are 2 / 3 / 4, and DEPCMD(n)
 * and the events carry that n. Which USB endpoint a hardware endpoint
 * serves is what SETEPCONFIG says in parameter 1 bits 29:26 (number) and
 * 25 (direction), as on the part; DALEPENA keeps the USB numbering, bit
 * 2 * number + direction (sub_40C70B14). A token is routed by that
 * configuration, not by an assumed 2n + direction. Each transfer is one
 * STARTTRANSFER over a chain ending in a descriptor with LST
 * (sub_40C70148), whose completion ends it; UPDATETRANSFER is only ever
 * written without CMDACT (isochronous rings), so nothing waits on it.
 *
 * The register discipline is the board's: an offset no call site names
 * still stops (z63_dwc3_offset_known in nikon-z63-usb.h); every other
 * offset the driver names and nothing here gives behaviour is stored.
 * The iPhone model's lessons are kept with it -- they are about the
 * DWC3's programming model, not that driver: descriptors are fetched at
 * the command, a link is followed and not written, an IN shorter than
 * its descriptor keeps the descriptor, a SETUP clears a protocol stall.
 */

#ifndef HW_ARM_NIKON_Z63_DWC3_H
#define HW_ARM_NIKON_Z63_DWC3_H

#include "qemu/log.h"
#include "system/dma.h"

#define Z63_DWC3_EPS            32      /* physical: 2n out, 2n+1 in */
#define Z63_DWC3_EVENTS         1

#define Z63_DWC3_GSNPSID        0xc120
#define Z63_DWC3_DSTS_DEVCTRLHLT (1u << 22)
#define Z63_DWC3_DSTS_SOFFN_SHIFT 3
#define Z63_DWC3_DSTS_SOFFN_MASK 0x3fff
#define Z63_DWC3_MICROFRAME_NS  125000
#define Z63_DWC3_DCTL_RUN_STOP  (1u << 31)
#define Z63_DWC3_GEVNTSIZ_INTMASK (1u << 31)
#define Z63_DWC3_GEVNTSIZ_MASK  0xffff
#define Z63_DWC3_GEVNTCOUNT_MASK 0xfffc

#define Z63_DEPCMD_CMDIOC       (1u << 8)
#define Z63_DEPCMD_RSC_SHIFT    16
#define Z63_DEPCMD_SETEPCONFIG  1
#define Z63_DEPCMD_SETTRANSFRESOURCE 2
#define Z63_DEPCMD_GETEPSTATE   3
#define Z63_DEPCMD_SETSTALL     4
#define Z63_DEPCMD_CLEARSTALL   5
#define Z63_DEPCMD_STARTTRANSFER 6
#define Z63_DEPCMD_UPDATETRANSFER 7
#define Z63_DEPCMD_ENDTRANSFER  8
#define Z63_DEPCMD_STARTCFG     9

#define Z63_DEPEVT_XFERCOMPLETE 1
#define Z63_DEPEVT_XFERINPROGRESS 2
#define Z63_DEPEVT_XFERNOTREADY 3
#define Z63_DEPEVT_EPCMDCMPLT   7
#define Z63_DEVT_DISCONNECT     0
#define Z63_DEVT_RESET          1
#define Z63_DEVT_CONNECTDONE    2
#define Z63_DEPEVT_STATUS_CONTROL_DATA   1
#define Z63_DEPEVT_STATUS_CONTROL_STATUS 2
#define Z63_DEPEVT_STATUS_SHORT (1u << 1)
#define Z63_DEPEVT_STATUS_IOC   (1u << 2)
#define Z63_DEPEVT_STATUS_LST   (1u << 3)

typedef struct Z63Trb {
    uint32_t bpl, bph, size, ctrl;
} Z63Trb;

#define Z63_TRB_HWO             (1u << 0)
#define Z63_TRB_LST             (1u << 1)
#define Z63_TRB_CHN             (1u << 2)
#define Z63_TRB_IOC             (1u << 11)
#define Z63_TRB_TYPE(x)         (((x) >> 4) & 0x3f)
#define Z63_TRB_SIZE_MASK       0x00ffffff
#define Z63_TRB_STS_MASK        (0xfu << 28)
#define Z63_TRBCTL_NORMAL       1
#define Z63_TRBCTL_LINK         8
#define Z63_TRB_PLAUSIBLE_SIZE  (1u << 20)
#define Z63_TRB_WALK_LIMIT      64

typedef struct Z63Dwc3Ep {
    uint32_t par2, par1, par0, cmd;
    uint32_t maxp, type;
    unsigned interrupter;
    unsigned usb_num;       /* SETEPCONFIG parameter 1, 29:26 */
    bool usb_in;            /* and 25 */
    bool configured;
    uint64_t trb;           /* where the walk is */
    uint32_t taken;         /* of that descriptor, already sent */
    bool armed, stalled, asked;
} Z63Dwc3Ep;

typedef struct Z63Dwc3 Z63Dwc3;

/* A token's outcome. */
enum { Z63_TOK_OK, Z63_TOK_NAK, Z63_TOK_STALL };
#define Z63_TOK_SETUP   0x2d
#define Z63_TOK_IN      0x69
#define Z63_TOK_OUT     0xe1

/* What the host beside it hears that the wire does not say. */
typedef struct Z63Dwc3Listener {
    void (*attached)(void *opaque);
    void (*detached)(void *opaque);
    void (*bus_reset)(void *opaque);
    void (*ep_armed)(void *opaque, unsigned phys);
    void *opaque;
} Z63Dwc3Listener;

struct Z63Dwc3 {
    MemoryRegion iomem;
    qemu_irq irq;
    uint32_t regs[0x10000 / 4];     /* what has no behaviour: stored */
    struct {
        uint32_t adrlo, adrhi, size, count, put;
        bool raised;
    } evt[Z63_DWC3_EVENTS];
    uint32_t dctl, dsts, dalepena;
    Z63Dwc3Ep ep[Z63_DWC3_EPS];
    bool on_bus;
    Z63Dwc3Listener listener;
    bool trace;
    uint64_t events, transfers;
};

#define Z63_DWC3_LOG(s, fmt, ...)                                    \
    do {                                                             \
        if ((s)->trace) {                                            \
            qemu_log("z63-dwc3: " fmt "\n", ##__VA_ARGS__);          \
        }                                                            \
    } while (0)

/*
 * The line stands while the ring holds events the driver has not taken
 * and its mask (GEVNTSIZ bit 31, which the ISR sub_40C6C618 sets before
 * waking EXSUSBDP) is clear.
 */
void z63_dwc3_update_irq(Z63Dwc3 *s, unsigned n);

void z63_dwc3_push(Z63Dwc3 *s, unsigned n, uint32_t word);

void z63_dwc3_depevt(Z63Dwc3 *s, unsigned phys, unsigned type,
                            unsigned status, unsigned params);

void z63_dwc3_devt(Z63Dwc3 *s, unsigned type, unsigned info);

void z63_dwc3_ep_reset(Z63Dwc3 *s, unsigned phys);

/* The run bit: the device may be seen. The host notices and resets it,
 * and the reset says what speed came out of it. */
void z63_dwc3_set_running(Z63Dwc3 *s, bool running);

bool z63_dwc3_trb_plausible(const Z63Trb *trb);

bool z63_dwc3_read_trb(uint64_t at, Z63Trb *trb);

void z63_dwc3_write_trb(uint64_t at, const Z63Trb *trb);

/* Links are followed at the command, while they are valid (hardware
 * fetches at STARTTRANSFER/UPDATETRANSFER). */
void z63_dwc3_follow_links(Z63Dwc3 *s, unsigned phys);

void z63_dwc3_depcmd(Z63Dwc3 *s, unsigned phys, uint32_t cmd);

/* One token's worth of a transfer through the endpoint's descriptors.
 * Returns false when nothing armed is the block's yet (a NAK). */
bool z63_dwc3_run_trbs(Z63Dwc3 *s, unsigned phys, bool in,
                              uint8_t *buf, uint32_t total,
                              unsigned *moved, unsigned *status,
                              bool *complete);

/* A token from the host: pid Z63_TOK_SETUP/IN/OUT on endpoint `nr`,
 * `len` bytes at `buf` (SETUP: the eight-byte request). */
int z63_dwc3_token(Z63Dwc3 *s, int pid, unsigned nr, uint8_t *buf,
                          uint32_t len, uint32_t *moved_out);

/* The host reset the port: high speed, address 0, Reset and ConnectDone
 * posted -- the latter is what has the driver configure endpoint 0. */
void z63_dwc3_bus_reset(Z63Dwc3 *s);

uint64_t z63_dwc3_read(void *opaque, hwaddr off, unsigned size);

void z63_dwc3_write(void *opaque, hwaddr off, uint64_t value,
                           unsigned size);

static const MemoryRegionOps z63_dwc3_dev_ops = {
    .read = z63_dwc3_read,
    .write = z63_dwc3_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};

void z63_dwc3_reset(Z63Dwc3 *s);

#endif /* HW_ARM_NIKON_Z63_DWC3_H */

#endif /* HW_ARM_NIKON_Z63_DWC3_PUBLIC_H */
