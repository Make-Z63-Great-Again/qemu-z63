// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"

void z63_dwc3_update_irq(Z63Dwc3 *s, unsigned n)
{
    bool level = (s->evt[n].count & Z63_DWC3_GEVNTCOUNT_MASK) &&
                 !(s->evt[n].size & Z63_DWC3_GEVNTSIZ_INTMASK);

    if (level != s->evt[n].raised) {
        Z63_DWC3_LOG(s, "line %s (%u byte(s), mask %d)", level ? "up" : "down",
                     s->evt[n].count,
                     !!(s->evt[n].size & Z63_DWC3_GEVNTSIZ_INTMASK));
    }
    s->evt[n].raised = level;
    qemu_set_irq(s->irq, level);
}

void z63_dwc3_push(Z63Dwc3 *s, unsigned n, uint32_t word)
{
    uint64_t base = ((uint64_t)s->evt[n].adrhi << 32) | s->evt[n].adrlo;
    uint32_t size = s->evt[n].size & Z63_DWC3_GEVNTSIZ_MASK;
    uint32_t put;

    if (size < sizeof(word) || !base) {
        Z63_DWC3_LOG(s, "event 0x%08x dropped: no event buffer", word);
        return;
    }
    if (s->evt[n].count + sizeof(word) > size) {
        error_report("Z63_DWC3: event buffer full, event 0x%08x dropped",
                     word);
        return;
    }
    put = s->evt[n].put % size;
    word = cpu_to_le32(word);
    if (dma_memory_write(&address_space_memory, base + put, &word,
                         sizeof(word), MEMTXATTRS_UNSPECIFIED) != MEMTX_OK) {
        return;
    }
    s->evt[n].put = (put + sizeof(word)) % size;
    s->evt[n].count += sizeof(word);
    s->events++;
    Z63_DWC3_LOG(s, "event 0x%08x, %u byte(s) outstanding",
                 le32_to_cpu(word), s->evt[n].count);
    z63_dwc3_update_irq(s, n);
}

void z63_dwc3_depevt(Z63Dwc3 *s, unsigned phys, unsigned type,
                            unsigned status, unsigned params)
{
    unsigned n = s->ep[phys].interrupter;

    z63_dwc3_push(s, n < Z63_DWC3_EVENTS ? n : 0,
                  ((phys & 0x1f) << 1) | ((type & 0xf) << 6) |
                  ((status & 0xf) << 12) | ((params & 0xffff) << 16));
}

void z63_dwc3_devt(Z63Dwc3 *s, unsigned type, unsigned info)
{
    z63_dwc3_push(s, 0, 1u | ((type & 0xf) << 8) | ((info & 0x1ff) << 16));
}

void z63_dwc3_ep_reset(Z63Dwc3 *s, unsigned phys)
{
    Z63Dwc3Ep *ep = &s->ep[phys];

    ep->armed = ep->stalled = ep->asked = false;
    ep->trb = 0;
    ep->taken = 0;
}

void z63_dwc3_set_running(Z63Dwc3 *s, bool running)
{
    if (running) {
        s->dsts &= ~Z63_DWC3_DSTS_DEVCTRLHLT;
        if (!s->on_bus) {
            s->on_bus = true;
            error_report("Z63_DWC3: run bit set -- the camera is on the bus");
            if (s->listener.attached) {
                s->listener.attached(s->listener.opaque);
            }
        }
    } else {
        s->dsts |= Z63_DWC3_DSTS_DEVCTRLHLT;
        if (s->on_bus) {
            s->on_bus = false;
            error_report("Z63_DWC3: run bit clear -- off the bus");
            if (s->listener.detached) {
                s->listener.detached(s->listener.opaque);
            }
        }
    }
}

bool z63_dwc3_trb_plausible(const Z63Trb *trb)
{
    unsigned type = Z63_TRB_TYPE(trb->ctrl);
    uint32_t size = trb->size & Z63_TRB_SIZE_MASK;

    if ((trb->ctrl & 0xffff0000u) || type < Z63_TRBCTL_NORMAL ||
        type > Z63_TRBCTL_LINK) {
        return false;
    }
    return type == Z63_TRBCTL_LINK ? size == 0
                                   : size <= Z63_TRB_PLAUSIBLE_SIZE;
}

bool z63_dwc3_read_trb(uint64_t at, Z63Trb *trb)
{
    if (dma_memory_read(&address_space_memory, at, trb, sizeof(*trb),
                        MEMTXATTRS_UNSPECIFIED) != MEMTX_OK) {
        return false;
    }
    trb->bpl = le32_to_cpu(trb->bpl);
    trb->bph = le32_to_cpu(trb->bph);
    trb->size = le32_to_cpu(trb->size);
    trb->ctrl = le32_to_cpu(trb->ctrl);
    return true;
}

void z63_dwc3_write_trb(uint64_t at, const Z63Trb *trb)
{
    Z63Trb w = {
        cpu_to_le32(trb->bpl), cpu_to_le32(trb->bph),
        cpu_to_le32(trb->size), cpu_to_le32(trb->ctrl),
    };

    smp_wmb();
    dma_memory_write(&address_space_memory, at, &w, sizeof(w),
                     MEMTXATTRS_UNSPECIFIED);
}

void z63_dwc3_follow_links(Z63Dwc3 *s, unsigned phys)
{
    Z63Dwc3Ep *ep = &s->ep[phys];

    for (unsigned steps = 0; ep->trb && !ep->taken &&
                             steps < Z63_TRB_WALK_LIMIT; steps++) {
        Z63Trb trb;

        if (!z63_dwc3_read_trb(ep->trb, &trb) || !(trb.ctrl & Z63_TRB_HWO) ||
            Z63_TRB_TYPE(trb.ctrl) != Z63_TRBCTL_LINK ||
            !z63_dwc3_trb_plausible(&trb)) {
            break;
        }
        ep->trb = ((uint64_t)trb.bph << 32) | trb.bpl;
    }
}

void z63_dwc3_depcmd(Z63Dwc3 *s, unsigned phys, uint32_t cmd)
{
    Z63Dwc3Ep *ep = &s->ep[phys];
    unsigned type = cmd & 0xf, resource = 0;

    Z63_DWC3_LOG(s, "ep %u command %u (0x%08x) par0 0x%08x par1 0x%08x",
                 phys, type, cmd, ep->par0, ep->par1);
    switch (type) {
    case Z63_DEPCMD_STARTCFG:
        /*
         * Its transfer-resource index says where the reset starts: 0 at
         * initialisation, every endpoint; 2 at SET_CONFIGURATION
         * (0x00020509 here), only the ones past the control pair -- whose
         * status stage is still to come. (Resetting endpoint 1 there had
         * it say XferNotReady(status) twice; the driver answered the
         * second in the next session's data stage with a zero-length
         * packet, and every control stage after it was one behind.)
         */
        if (phys == 0) {
            for (unsigned i = (cmd >> 16) & 0x7f; i < Z63_DWC3_EPS; i++) {
                z63_dwc3_ep_reset(s, i);
            }
        }
        break;
    case Z63_DEPCMD_SETEPCONFIG:
        ep->type = (ep->par0 >> 1) & 3;
        ep->maxp = (ep->par0 >> 3) & 0x7ff;
        ep->interrupter = ep->par1 & 0x1f;
        ep->usb_num = (ep->par1 >> 26) & 0xf;
        ep->usb_in = (ep->par1 >> 25) & 1;
        ep->configured = true;
        Z63_DWC3_LOG(s, "hardware endpoint %u is USB endpoint %u %s, type "
                     "%u, max packet %u", phys, ep->usb_num,
                     ep->usb_in ? "in" : "out", ep->type, ep->maxp);
        break;
    case Z63_DEPCMD_SETTRANSFRESOURCE:
        break;
    case Z63_DEPCMD_SETSTALL:
        ep->stalled = true;
        break;
    case Z63_DEPCMD_CLEARSTALL:
        ep->stalled = false;
        break;
    case Z63_DEPCMD_STARTTRANSFER:
        ep->trb = ((uint64_t)ep->par0 << 32) | ep->par1;
        ep->taken = 0;
        ep->armed = true;
        ep->asked = false;
        resource = phys + 1;
        if (phys >= 2) {
            z63_dwc3_follow_links(s, phys);
        }
        break;
    case Z63_DEPCMD_UPDATETRANSFER:
        if (phys >= 2) {
            z63_dwc3_follow_links(s, phys);
        }
        break;
    case Z63_DEPCMD_ENDTRANSFER:
        ep->armed = false;
        ep->trb = 0;
        ep->taken = 0;
        break;
    case Z63_DEPCMD_GETEPSTATE:
        ep->par2 = 0;
        break;
    default:
        error_report("Z63_DWC3: endpoint %u command %u is not modelled",
                     phys, type);
        break;
    }
    ep->cmd = (cmd & ~Z63_DWC3_CMDACT & 0xffff) |
              (type == Z63_DEPCMD_STARTTRANSFER ?
               resource << Z63_DEPCMD_RSC_SHIFT : cmd & 0xffff0000u);
    if (cmd & Z63_DEPCMD_CMDIOC) {
        /* the command's type in parameter 11:8: the driver ends a
         * transfer on EPCmdCmplt of ENDTRANSFER */
        z63_dwc3_depevt(s, phys, Z63_DEPEVT_EPCMDCMPLT, 0, type << 8);
    }
    if ((type == Z63_DEPCMD_STARTTRANSFER ||
         type == Z63_DEPCMD_UPDATETRANSFER) && s->listener.ep_armed) {
        s->listener.ep_armed(s->listener.opaque, phys);
    }
}

bool z63_dwc3_run_trbs(Z63Dwc3 *s, unsigned phys, bool in,
                              uint8_t *buf, uint32_t total,
                              unsigned *moved, unsigned *status,
                              bool *complete)
{
    Z63Dwc3Ep *ep = &s->ep[phys];
    unsigned done = 0, steps = 0;
    uint64_t at = ep->trb;
    bool ours = false;

    while ((done < total || !ours) && steps++ < Z63_TRB_WALK_LIMIT) {
        Z63Trb trb;
        uint64_t buffer;
        uint32_t room, take;

        if (!z63_dwc3_read_trb(at, &trb) || !(trb.ctrl & Z63_TRB_HWO)) {
            break;
        }
        smp_rmb();
        if (!z63_dwc3_trb_plausible(&trb)) {
            Z63_DWC3_LOG(s, "ep %u: 0x%" PRIx64 " holds no descriptor",
                         phys, at);
            break;
        }
        buffer = ((uint64_t)trb.bph << 32) | trb.bpl;
        if (Z63_TRB_TYPE(trb.ctrl) == Z63_TRBCTL_LINK) {
            at = buffer;
            ep->trb = at;
            continue;
        }
        ours = true;
        room = (trb.size & Z63_TRB_SIZE_MASK) - ep->taken;
        buffer += ep->taken;
        take = MIN(room, total - done);
        if (in) {
            if (take && dma_memory_read(&address_space_memory, buffer,
                                        buf + done, take,
                                        MEMTXATTRS_UNSPECIFIED) != MEMTX_OK) {
                take = 0;
            }
        } else if (take) {
            dma_memory_write(&address_space_memory, buffer, buf + done, take,
                             MEMTXATTRS_UNSPECIFIED);
        }
        done += take;
        if (in && take < room) {
            ep->taken += take;      /* the rest of it is still owed */
            break;
        }
        ep->taken = 0;
        *status = (take < room ? Z63_DEPEVT_STATUS_SHORT : 0) |
                  (trb.ctrl & Z63_TRB_IOC ? Z63_DEPEVT_STATUS_IOC : 0) |
                  (trb.ctrl & Z63_TRB_LST ? Z63_DEPEVT_STATUS_LST : 0);
        trb.size = (trb.size & ~(Z63_TRB_SIZE_MASK | Z63_TRB_STS_MASK)) |
                   (room - take);
        trb.ctrl &= ~Z63_TRB_HWO;
        z63_dwc3_write_trb(at, &trb);
        at += sizeof(trb);
        ep->trb = at;
        if (!in && take < room) {
            trb.ctrl |= Z63_TRB_LST;    /* a short packet ends it there */
        }
        if (trb.ctrl & Z63_TRB_LST) {
            *complete = true;
        } else if (trb.ctrl & Z63_TRB_IOC) {
            Z63_DWC3_LOG(s, "ep %u: descriptor done, transfer goes on", phys);
            z63_dwc3_depevt(s, phys, Z63_DEPEVT_XFERINPROGRESS, *status, 0);
        }
        if (trb.ctrl & Z63_TRB_LST) {
            /* the transfer is over: the next needs a STARTTRANSFER */
            at = 0;
            ep->armed = false;
            break;
        }
        if (!(trb.ctrl & Z63_TRB_CHN)) {
            break;
        }
    }
    *moved = done;
    ep->trb = at;
    return ours;
}

int z63_dwc3_token(Z63Dwc3 *s, int pid, unsigned nr, uint8_t *buf,
                          uint32_t len, uint32_t *moved_out)
{
    bool in = pid == Z63_TOK_IN;
    unsigned phys = Z63_DWC3_EPS;
    Z63Dwc3Ep *ep;
    unsigned moved = 0, status = 0;
    bool complete = false;

    *moved_out = 0;
    if (!s->on_bus || nr > 15) {
        return Z63_TOK_STALL;
    }
    if (nr == 0) {
        phys = in ? 1 : 0;
    } else {
        for (unsigned i = 2; i < Z63_DWC3_EPS; i++) {
            if (s->ep[i].configured && s->ep[i].usb_num == nr &&
                s->ep[i].usb_in == in) {
                phys = i;
                break;
            }
        }
    }
    if (!(s->dalepena & (1u << (2 * nr + in))) || phys >= Z63_DWC3_EPS) {
        return Z63_TOK_NAK;
    }
    ep = &s->ep[phys];
    if (pid == Z63_TOK_SETUP) {
        s->ep[0].stalled = s->ep[1].stalled = false;
    }
    if (ep->stalled) {
        return Z63_TOK_STALL;
    }
    if (!ep->trb) {
        if (nr == 0 && !ep->asked) {
            ep->asked = true;
            z63_dwc3_depevt(s, phys, Z63_DEPEVT_XFERNOTREADY,
                            len ? Z63_DEPEVT_STATUS_CONTROL_DATA
                                : Z63_DEPEVT_STATUS_CONTROL_STATUS, 0);
        }
        return Z63_TOK_NAK;
    }
    if (!z63_dwc3_run_trbs(s, phys, in, buf, len, &moved, &status,
                           &complete)) {
        if (nr == 0 && !ep->asked) {
            ep->asked = true;
            z63_dwc3_depevt(s, phys, Z63_DEPEVT_XFERNOTREADY, 0, 0);
        }
        return Z63_TOK_NAK;
    }
    ep->asked = false;
    s->transfers++;
    *moved_out = moved;
    Z63_DWC3_LOG(s, "ep %u moved %u of %u byte(s)%s", phys, moved, len,
                 complete ? ", transfer done" : "");
    if (complete) {
        z63_dwc3_depevt(s, phys, Z63_DEPEVT_XFERCOMPLETE, status, 0);
    }
    return Z63_TOK_OK;
}

void z63_dwc3_bus_reset(Z63Dwc3 *s)
{
    for (unsigned i = 0; i < Z63_DWC3_EPS; i++) {
        s->ep[i].stalled = s->ep[i].asked = false;
    }
    s->regs[Z63_DWC3_DCFG / 4] &= ~(0x7fu << 3);
    s->dsts &= ~7u;
    z63_dwc3_devt(s, Z63_DEVT_RESET, 0);
    z63_dwc3_devt(s, Z63_DEVT_CONNECTDONE, 0);
}

uint64_t z63_dwc3_read(void *opaque, hwaddr off, unsigned size)
{
    Z63Dwc3 *s = opaque;

    if (size != 4 || (off & 3) || !z63_dwc3_offset_known(off)) {
        z63_stop_read("DWC3", Z63_DWC3_BASE + off, size);
        return 0;
    }
    if (off >= Z63_DWC3_GEVNTADRLO && off <= Z63_DWC3_GEVNTCOUNT) {
        switch (off - Z63_DWC3_GEVNTADRLO) {
        case 0x0: return s->evt[0].adrlo;
        case 0x4: return s->evt[0].adrhi;
        case 0x8: return s->evt[0].size;
        default:  return s->evt[0].count & Z63_DWC3_GEVNTCOUNT_MASK;
        }
    }
    if (off >= Z63_DWC3_DEP_BASE && off < Z63_DWC3_DEP_END) {
        Z63Dwc3Ep *ep = &s->ep[(off - Z63_DWC3_DEP_BASE) / 0x10];

        switch (off & 0xc) {
        case 0x0: return ep->par2;
        case 0x4: return ep->par1;
        case 0x8: return ep->par0;
        default:  return ep->cmd;
        }
    }
    switch (off) {
    case Z63_DWC3_DCTL:
        return s->dctl;
    case Z63_DWC3_DSTS:
        return s->dsts |
               (((qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) /
                  Z63_DWC3_MICROFRAME_NS) & Z63_DWC3_DSTS_SOFFN_MASK)
                << Z63_DWC3_DSTS_SOFFN_SHIFT);
    case Z63_DWC3_DALEPENA:
        return s->dalepena;
    default:
        return s->regs[off / 4];
    }
}

void z63_dwc3_write(void *opaque, hwaddr off, uint64_t value,
                           unsigned size)
{
    Z63Dwc3 *s = opaque;
    uint32_t v = value;

    if (size != 4 || (off & 3) || !z63_dwc3_offset_known(off) ||
        off == Z63_DWC3_DSTS) {
        z63_stop_write("DWC3", Z63_DWC3_BASE + off, size, value);
        return;
    }
    if (off >= Z63_DWC3_GEVNTADRLO && off <= Z63_DWC3_GEVNTCOUNT) {
        switch (off - Z63_DWC3_GEVNTADRLO) {
        case 0x0: s->evt[0].adrlo = v; s->evt[0].put = 0; break;
        case 0x4: s->evt[0].adrhi = v; s->evt[0].put = 0; break;
        case 0x8:
            /*
             * The ISR masks and EXSUSBDP unmasks through this register
             * on every batch: only a new size starts the ring over. (A
             * reset here put each batch's events back at the start of
             * the ring while the driver read on from where it was, and
             * enumeration stopped at the first status stage.)
             */
            if ((v ^ s->evt[0].size) & Z63_DWC3_GEVNTSIZ_MASK) {
                s->evt[0].put = 0;
            }
            s->evt[0].size = v;
            break;
        default:
            Z63_DWC3_LOG(s, "driver took %u of %u byte(s)",
                         v & Z63_DWC3_GEVNTCOUNT_MASK, s->evt[0].count);
            s->evt[0].count -= MIN(v & Z63_DWC3_GEVNTCOUNT_MASK,
                                   s->evt[0].count);
            break;
        }
        z63_dwc3_update_irq(s, 0);
        return;
    }
    if (off >= Z63_DWC3_DEP_BASE && off < Z63_DWC3_DEP_END) {
        unsigned n = (off - Z63_DWC3_DEP_BASE) / 0x10;
        Z63Dwc3Ep *ep = &s->ep[n];

        switch (off & 0xc) {
        case 0x0: ep->par2 = v; break;
        case 0x4: ep->par1 = v; break;
        case 0x8: ep->par0 = v; break;
        default:
            if (v & Z63_DWC3_CMDACT) {
                z63_dwc3_depcmd(s, n, v);
            } else {
                ep->cmd = v;
            }
            break;
        }
        return;
    }
    switch (off) {
    case Z63_DWC3_DCTL:
        if (v & Z63_DWC3_DCTL_CSFTRST) {
            for (unsigned i = 0; i < Z63_DWC3_EPS; i++) {
                z63_dwc3_ep_reset(s, i);
            }
            v &= ~Z63_DWC3_DCTL_CSFTRST;
        }
        if ((v ^ s->dctl) & Z63_DWC3_DCTL_RUN_STOP) {
            z63_dwc3_set_running(s, v & Z63_DWC3_DCTL_RUN_STOP);
        }
        s->dctl = v;
        break;
    case Z63_DWC3_DGCMD:
        s->regs[off / 4] = v & ~Z63_DWC3_CMDACT;    /* done at once */
        break;
    case Z63_DWC3_DALEPENA:
        s->dalepena = v;
        break;
    default:
        s->regs[off / 4] = v;
        break;
    }
}

void z63_dwc3_reset(Z63Dwc3 *s)
{
    memset(s->regs, 0, sizeof(s->regs));
    memset(s->evt, 0, sizeof(s->evt));
    memset(s->ep, 0, sizeof(s->ep));
    s->dctl = s->dalepena = 0;
    s->on_bus = false;
    s->dsts = Z63_DWC3_DSTS_DEVCTRLHLT;
    qemu_set_irq(s->irq, 0);
}
