// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"


/* ------------------------------------------------------------------ */
/* GICv3                                                               */
/* ------------------------------------------------------------------ */

void z63_create_gic(NikonZ63State *s, int num_cpu)
{
    DeviceState *gicdev = qdev_new(TYPE_ARM_GICV3);
    QList *redist;
    int i;

    s->gic = gicdev;
    qdev_prop_set_uint32(gicdev, "revision", 3);
    qdev_prop_set_uint32(gicdev, "num-cpu", num_cpu);
    qdev_prop_set_uint32(gicdev, "num-irq", Z63_GIC_NUM_IRQ);
    qdev_prop_set_bit(gicdev, "has-security-extensions", true);

    /* One redistributor region covering every CPU */
    redist = qlist_new();
    qlist_append_int(redist, num_cpu);
    qdev_prop_set_array(gicdev, "redist-region-count", redist);

    sysbus_realize_and_unref(SYS_BUS_DEVICE(gicdev), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(gicdev), 0, Z63_GIC_DIST_BASE);
    sysbus_mmio_map(SYS_BUS_DEVICE(gicdev), 1, Z63_GIC_REDIST_BASE);

    for (i = 0; i < num_cpu; i++) {
        DeviceState *cpudev = DEVICE(qemu_get_cpu(i));
        static const int timer_irq[] = {
            [GTIMER_PHYS]     = 30, /* NS EL1 physical */
            [GTIMER_VIRT]     = 27,
            [GTIMER_HYP]      = 26,
            [GTIMER_SEC]      = 29, /* S EL1 physical  */
            [GTIMER_S_EL2_PHYS] = 20,
        };

        for (unsigned t = 0; t < ARRAY_SIZE(timer_irq); t++) {
            qdev_connect_gpio_out(cpudev, t,
                                  qdev_get_gpio_in(gicdev,
                                                   Z63_GIC_PPI(i, timer_irq[t])));
        }
        sysbus_connect_irq(SYS_BUS_DEVICE(gicdev), i,
                           qdev_get_gpio_in(cpudev, ARM_CPU_IRQ));
        sysbus_connect_irq(SYS_BUS_DEVICE(gicdev), i + num_cpu,
                           qdev_get_gpio_in(cpudev, ARM_CPU_FIQ));
        sysbus_connect_irq(SYS_BUS_DEVICE(gicdev), i + 2 * num_cpu,
                           qdev_get_gpio_in(cpudev, ARM_CPU_VIRQ));
        sysbus_connect_irq(SYS_BUS_DEVICE(gicdev), i + 3 * num_cpu,
                           qdev_get_gpio_in(cpudev, ARM_CPU_VFIQ));
    }
}


uint64_t z63_top_read(void *opaque, hwaddr addr, unsigned size)
{
    NikonZ63State *s = opaque;

    if (size != 4 || (addr & 3)) {
        z63_stop_read("TOP", Z63_TOP_BASE + addr, size);
        return 0;
    }
    switch (addr) {
    case 0x000: /* identity: chip id | revision nibble */
        return (s->soc_chip_id & 0x1f) | ((uint32_t)s->soc_revision << 28);
    case 0x00c: /* identity selectors; virtual board default 0 */
    case 0x010:
        return 0;
    default:
        if (z63_top_is_config(addr)) {
            return s->top_words[addr / 4];
        }
        z63_stop_read("TOP", Z63_TOP_BASE + addr, size);
        return 0;
    }
}


uint16_t z63_mcu_spi_shift(void *opaque, unsigned inst, uint16_t out)
{
    Z63McuSpiXfer *x = opaque;

    x->rx = out;
    return x->tx;
}


/* `out` is the MCU's word, `in` the EXPEED's. 128 words a frame, low
 * byte first. */
void z63_mcu_link_note(Z63McuSpiLink *l, uint16_t out, uint16_t in)
{
    l->words++;
    l->frame[0][2 * l->at] = in;
    l->frame[0][2 * l->at + 1] = in >> 8;
    l->frame[1][2 * l->at] = out;
    l->frame[1][2 * l->at + 1] = out >> 8;
    if (++l->at == 128) {
        l->at = 0;
        z63_mcu_link_frame(l, 0);
        z63_mcu_link_frame(l, 1);
    }
}


/* The CPU path: the firmware read or wrote SPI.DR itself. */
uint16_t z63_real_mcu_spi_peer(void *opaque, unsigned inst,
                                      uint16_t out)
{
    Z63McuSpiLink *l = opaque;
    Z63McuSpiXfer x = { .tx = out, .rx = 0 };

    if (z63_sio_clock(l->sio, l->sio_inst, 1, z63_mcu_spi_shift, &x)) {
        z63_mcu_link_note(l, out, x.rx);
    }
    return x.rx;
}


/*
 * The DMA path, which is the one the image actually uses: the probe shows
 * DMA2 stream 0 armed on 0x4001300c (SPI1_DR) for 256 items and DMA1
 * stream 4 on 0x4000380c (SPI2_DR). The DMA controller in this model only
 * moves memory<->memory (z63_stm32_dma_item), so the peripheral is what
 * has to pull -- this is that pull, for the serial link.
 *
 * Two shapes, because the firmware uses both:
 *   - a TX stream is armed: take a word from memory and clock it out;
 *   - only an RX stream is armed: clock only while the SIO actually has a
 *     word waiting, or the transfer would fill SRAM with the zeroes an
 *     idle bus returns.
 * A word comes back into memory only when an RX stream is armed to take
 * it, which is what an unread DR does on the part.
 */
void z63_mcu_link_pump(Z63McuSpiLink *l)
{
    uint32_t par = z63_stm32_spi_base[l->spi_inst] + 0x0c;      /* DR */
    Z63SioPio *pio = &l->sio->pio[l->sio_inst];

    if (l->pumping) {
        return;
    }
    /* Say once which condition kept the link quiet: without this, a silent
     * bridge looks the same whether the SPI is off, the instance is off, or
     * nobody called. Named per reason, so a run that starts working later
     * does not read as if it always had. */
    if (!(l->mcu->spi[l->spi_inst].r[0] & 0x40)) {              /* SPE */
        if (!(l->why & 1)) {
            l->why |= 1;
            error_report("Z63_MCU_LINK: SPI%u is not enabled (CR1.SPE "
                         "clear) -- the link waits", l->spi_inst + 1);
        }
        return;
    }
    if (!pio->active) {
        if (!(l->why & 2)) {
            l->why |= 2;
            error_report("Z63_MCU_LINK: serial instance %u is not enabled "
                         "-- the link waits", l->sio_inst);
        }
        return;
    }
    if (!(l->why & 4)) {
        l->why |= 4;
        error_report("Z63_MCU_LINK: SPI%u and serial %u are both up -- "
                     "clocking", l->spi_inst + 1, l->sio_inst);
    }
    l->pumping = true;
    for (;;) {
        Z63McuSpiXfer x = { .tx = 0, .rx = 0 };
        uint32_t v = 0;

        unsigned items = z63_stm32_dma_item_bytes(l->mcu, par, true);

        /* The EXPEED's instance is the side whose queued words clock the
         * wire (z63_sio_clock moves nothing without one), so ask it first.
         * Taking the MCU's bytes from its stream before that dropped them
         * whenever the instance's 64-word FIFO ran dry mid-frame -- the
         * EXPEED then read the MCU's 128-word frame from wherever the
         * stream had got to, misaligned, and threw it away. */
        if (!pio->active || !pio->tx_queued ||
            pio->rx_queued >= Z63_SIO_FIFO) {
            break;
        }
        if (items) {
            if (!z63_stm32_dma_tx(l->mcu, par, &v)) {
                break;
            }
            if (items == 1) {
                /* An 8-bit stream: this side's word is two frames, low
                 * byte first (SPI1 runs LSBFIRST). */
                uint32_t hi = 0;

                if (!z63_stm32_dma_tx(l->mcu, par, &hi)) {
                    break;
                }
                v |= (hi & 0xff) << 8;
            }
            x.tx = v;
        }
        if (!z63_sio_clock(l->sio, l->sio_inst, 1, z63_mcu_spi_shift, &x)) {
            break;                  /* checked above; cannot happen */
        }
        z63_mcu_link_note(l, x.tx, x.rx);
        items = z63_stm32_dma_item_bytes(l->mcu, par, false);
        if (items == 1) {
            /* One 16-bit word is two byte-sized frames on the way in; the
             * firmware armed 256 items for a 128-word frame, which is how
             * that shows. Feeding it one item per word halved every frame
             * and left the MCU unable to validate anything. */
            z63_stm32_dma_rx(l->mcu, par, x.rx & 0xff);
            z63_stm32_dma_rx(l->mcu, par, (x.rx >> 8) & 0xff);
        } else if (items) {
            z63_stm32_dma_rx(l->mcu, par, x.rx);
        }
    }
    l->pumping = false;
}


/* The SIO calls this when an instance has words and nobody has clocked
 * them -- the same hook nikon-z63-mcu.h's synthetic peer uses. */
void z63_mcu_link_kick(void *opaque, unsigned inst)
{
    z63_mcu_link_pump(opaque);
}


void z63_mcu_links_pump(void *opaque)
{
    NikonZ63State *s = opaque;

    for (unsigned i = 0; i < Z63_STM32_SPI_N; i++) {
        if (s->mcu_spi_link[i].sio) {
            z63_mcu_link_pump(&s->mcu_spi_link[i]);
        }
    }
    /* The MCU arms its SPI1 only around a transfer, so this is the moment a
     * keepalive frame can go out; the timer only marks the deadline. */
    z63_mcu_f1r3_try(s);
}


/* "1:0+4:1" -> SPI1 on serial 0, SPI4 on serial 1. Pairs are separated by
 * "+" and not "," because -machine splits its own value on commas. */
void z63_mcu_spi_peer_setup(NikonZ63State *s, const char *spec)
{
    g_auto(GStrv) pairs = g_strsplit(spec ? spec : "", "+", -1);

    for (char **it = pairs; *it && **it; it++) {
        unsigned spi, sio;

        if (sscanf(*it, "%u:%u", &spi, &sio) != 2 || spi < 1 ||
            spi > 6 || sio >= Z63_SPI_INST) {
            error_report("mcu-spi-peer: '%s' is not <spi>:<serial> with spi "
                         "1..6 and serial 0..%u -- ignored", *it,
                         Z63_SPI_INST - 1);
            continue;
        }
        s->mcu_spi_link[spi - 1].mcu = &s->real_mcu;
        s->mcu_spi_link[spi - 1].sio = &s->sio;
        s->mcu_spi_link[spi - 1].spi_inst = spi - 1;
        s->mcu_spi_link[spi - 1].sio_inst = sio;
        z63_stm32_spi_peer(&s->real_mcu, spi - 1, z63_real_mcu_spi_peer,
                           &s->mcu_spi_link[spi - 1]);
        /* Clock it from whichever side speaks first: the MCU arming a
         * stream, or the SIO finding words with no one to clock them. */
        s->sio.kick[sio] = z63_mcu_link_kick;
        s->sio.kick_opaque[sio] = &s->mcu_spi_link[spi - 1];
        s->real_mcu.link_kick = z63_mcu_links_pump;
        s->real_mcu.link_kick_opaque = s;
        error_report("Z63_MCU_LINK: SPI%u <-> serial instance %u "
                     "(declared, see mcu-spi-peer=)", spi, sio);
    }
}


void z63_mcu_f1r3_build(uint8_t *f)
{
    static const uint8_t body[8] = { 0x0a, 0x00, 0x00, 0x00,
                                     0x01, 0x0a, 0x0a, 0x01 };
    unsigned sum = 0;

    memset(f, 0, Z63_F1R3_FRAME_BYTES);
    f[0] = 0x01;                        /* family 1 */
    f[1] = 0x03;                        /* route 3 */
    f[2] = sizeof(body);                /* body length, little endian */
    memcpy(f + 8, body, sizeof(body));  /* the body starts at +8 */
    f[0xfc] = 1;                        /* count */
    f[0xfd] = 1;                        /* index */
    for (unsigned i = 0; i < 0xff; i++) {
        sum += f[i];
    }
    f[0xff] = (uint8_t)~sum;
}


/* Put one frame into the MCU's SPI1 receive stream. The board's own bridge
 * delivers received words the same way (z63_mcu_link_pump -> dma_rx), so
 * this is the model's existing reception path, not a new one: 256 bytes,
 * 8-bit items, low byte first (SPI1 is LSBFIRST and its DMA stream is sized
 * for 256 byte-items). The serial instance is deliberately not used: the
 * firmware switches it off once its boot exchange is done (measured: serial
 * active=0 for every attempt after ~20 s while SPI1 sat armed for a frame),
 * so going through it would never move a word. Returns how many words the
 * MCU took.
 */
unsigned z63_mcu_f1r3_feed(Z63McuSpiLink *l, const uint8_t *f)
{
    uint32_t par = z63_stm32_spi_base[l->spi_inst] + 0x0c;      /* DR */
    unsigned taken = 0;

    for (unsigned i = 0; i < Z63_F1R3_FRAME_WORDS; i++) {
        uint16_t w = f[2 * i] | f[2 * i + 1] << 8;
        unsigned items = z63_stm32_dma_item_bytes(l->mcu, par, false);

        if (!items) {
            break;
        }
        if (items == 1) {
            z63_stm32_dma_rx(l->mcu, par, w & 0xff);
            z63_stm32_dma_rx(l->mcu, par, w >> 8);
        } else {
            z63_stm32_dma_rx(l->mcu, par, w);
        }
        taken++;
    }
    return taken;
}


void z63_mcu_f1r3_skip(NikonZ63State *s, Z63McuSpiLink *l, unsigned why)
{
    uint32_t par = z63_stm32_spi_base[l->spi_inst] + 0x0c;

    s->mcu_f1r3_skip++;
    if (s->mcu_f1r3_skip % 6) {
        return;
    }
    error_report("[SYNTH] mcu-f1r3-keepalive: %" PRIu64 " attempts without a "
                 "feed (last why=%u: 3=EXPEED busy, 4=no fresh MCU RX "
                 "window); SPI1 SPE=%d, serial active=%d, EXPEED queued=%u, "
                 "MCU RX item width=%u, items left=%u",
                 s->mcu_f1r3_skip, why,
                 !!(l->mcu->spi[l->spi_inst].r[0] & 0x40),
                 l->sio->pio[l->sio_inst].active,
                 l->sio->pio[l->sio_inst].tx_queued,
                 z63_stm32_dma_item_bytes(l->mcu, par, false),
                 z63_stm32_dma_left(l->mcu, par, false));
}


/* One attempt. The deadline (mcu_f1r3_due_ns) only moves when a frame is
 * actually fed, so a refused attempt is retried by the next kick instead of
 * waiting out another whole interval. */
void z63_mcu_f1r3_try(NikonZ63State *s)
{
    Z63McuSpiLink *l = s->mcu_spi_link ? &s->mcu_spi_link[0] : NULL;
    uint32_t par, left;
    unsigned width;

    if (!s->mcu_f1r3_keepalive_s || !l || !l->sio || l->pumping) {
        return;
    }
    if (!l->f1r3_seen) {
        return;                     /* the firmware's own exchange comes first */
    }
    if (!s->mcu_f1r3_due_ns) {
        s->mcu_f1r3_due_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                             (uint64_t)s->mcu_f1r3_keepalive_s *
                             (NANOSECONDS_PER_SECOND / 2);
        return;
    }
    if (qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) < s->mcu_f1r3_due_ns) {
        return;
    }
    par = z63_stm32_spi_base[l->spi_inst] + 0x0c;
    width = z63_stm32_dma_item_bytes(l->mcu, par, false);
    left = z63_stm32_dma_left(l->mcu, par, false);
    if (l->sio->pio[l->sio_inst].tx_queued) {
        z63_mcu_f1r3_skip(s, l, 3);
        return;
    }
    if (!width || left != Z63_F1R3_FRAME_BYTES / width) {
        z63_mcu_f1r3_skip(s, l, 4);
        return;
    }
    {
        uint8_t f[Z63_F1R3_FRAME_BYTES];
        unsigned taken;

        z63_mcu_f1r3_build(f);
        taken = z63_mcu_f1r3_feed(l, f);
        s->mcu_f1r3_frames++;
        s->mcu_f1r3_skip = 0;
        s->mcu_f1r3_due_ns = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                             (uint64_t)s->mcu_f1r3_keepalive_s *
                             (NANOSECONDS_PER_SECOND / 2);
        error_report("[SYNTH] mcu-f1r3-keepalive #%" PRIu64 ": fed family 1 "
                     "route 3 kind 0x0A frame, %u/%u words taken (SPI1 SPE=%d, "
                     "t=%.3f s, every %u s); DECLARED, device_model=synthetic",
                     s->mcu_f1r3_frames, taken, Z63_F1R3_FRAME_WORDS,
                     !!(l->mcu->spi[l->spi_inst].r[0] & 0x40),
                     qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) / 1e9,
                     s->mcu_f1r3_keepalive_s);
    }
}


/* The timer is only the deadline keeper: it never moves the deadline itself,
 * it just makes sure a due frame is attempted even if the link is quiet. */
void z63_mcu_f1r3_keepalive_tick(void *opaque)
{
    NikonZ63State *s = opaque;

    if (!s->mcu_f1r3_keepalive_s) {
        return;
    }
    z63_mcu_f1r3_try(s);
    timer_mod(s->mcu_f1r3_timer,
              qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
              (NANOSECONDS_PER_SECOND / 4));
}


void z63_machine_instance_init(Object *obj)
{
    NikonZ63State *s = NIKON_Z63(obj);

    s->soc_revision = Z63_SOC_REVISION_DEFAULT;
    s->image_in_dram = true;   /* what the loader does on the body */
    s->li_wait_ipc = true;     /* the RTOS boots first on the body */
    s->noc_windows = true;     /* the loader's windows; nikon-z63-noc.h */
    s->body_resume = true;     /* the body MCU powers the EXPEED */
    s->mcu_peer = true;        /* nikon-z63-mcu.h */
    /* The handshake wiring the two firmwares' own tables name (see
     * Z63McuWire, and analysis/emulation/00-what-must-be-modeled.md 13):
     * MCU PB12 (pin id 28) -> EXPEED port 3 bit 2 (TX_READY), PE3 (67) ->
     * port 3 bit 3 (RX_READY), PD12 (60) -> port 4 bit 3 (ACK), and
     * EXPEED pin 54 = port 4 bit 7 -> MCU PG6. The EXPEED raises pin 54 in
     * the MCU module's init and in its "port open" sequence, and the MCU
     * takes it as EXTI line 6 (SYSCFG_EXTICR2 sends line 6 to port G and the
     * live EXTI_IMR has bit 6 set), where the link module's callback posts
     * the "link established" flag bit that the transmit loop waits for --
     * without this wire that loop retries its 128-word frame on a timeout
     * for ever. Then CAPCOM's capture-sync pair (nikon-z63-mcu.h): EXPEED
     * pin 43 = port 3 bit 12, the request, -> MCU PF4, which the mechanism
     * manager arms as EXTI line 4, rising (its family-9 mode-command path,
     * sub_803B404 -> sub_803A614; pin descriptor at 0x2001A178, id 0x54);
     * and MCU PD7 (descriptor at 0x2001A174, id 0x37), which the same
     * module raises when its operation is done (sub_803A820), -> EXPEED
     * port 3 bit 7, pin 38, EXT_INT_7 rising, the completion. Only
     * meaningful with mcu-image=; the synthetic peer answers those ports
     * itself. Overridable with mcu-wires=. */
    s->mcu_wires = g_strdup("B12=a3:2+E3=a3:3+D12=a4:3+G6=a4:7"
                            "+F4=a3:12+D7=a3:7");
    s->mcu_spi_peer = g_strdup("1:0+4:1");    /* see Z63McuSpiLink */
    s->mcu_f1r3_keepalive_s = 0;                /* mcu-f1r3-keepalive= */
    /* The battery's data line idles high (a pulled-up single-wire bus).
     * The MCU's fuel-gauge task (sub_80266A0, event 0x2000 -> sub_80258E8)
     * polls PD13 (pin descriptor at 0x2001A878) every ~10 ms and talks to
     * the battery only after it has read 1 several times in a row; reading
     * the floating 0 instead, it gives up after 300 polls, ~2.8 s, and only
     * then sends the power report (family 4 kind 3) that the EXPEED's start
     * sequence waits for before it asks for live view. That is long past the
     * 1 s CaptureSequence gives the front end after powering the sensor
     * (error 0x1EA7). Nothing answers on the line itself; what the battery
     * would say is a separate matter. Overridable with mcu-pins=. */
    s->mcu_pins = g_strdup("D13=1");
    s->mcu_rtc = g_strdup("host");
    s->power_off = g_strdup("shutdown");
    /* Write-only serial devices (nikon-z63-sio.h): 9 is the rear panel;
     * 8 is the image sensor's control port -- logical serial channel 6
     * (sub_4115B8FC: sub_40C0040C(6)), chip select on the GPIO behind
     * resource 69. Every register write goes through sub_4115BBB8 with no
     * receive buffer: command 0x81, a 16-bit register address, then data
     * bytes, one per 16-bit word. Live-view start (sub_41167A48) sends such
     * packets and waits on each transfer, so unclocked it stopped at its
     * first one. The port also has a read command, 0x82 (sub_4115BD14,
     * from sub_4116D150), used by the sensor module's adjustment messages
     * (sub_4115E420) and not on any path reached so far; a sink would answer
     * it with zeros, which is the declared limit of this choice. */
    s->sio_sink = g_strdup("9:8");
    s->storage_caps_stub = true; /* nikon-z63-storage.h, declared values */
    s->audio_codec = true;       /* nikon-z63-audio.h, declared register file */
    s->soc_chip_id = Z63_SOC_CHIP_ID_DEFAULT;
}


void z63_prop_get_soc_revision(Object *obj, Visitor *v, const char *name,
                                      void *opaque, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);
    uint8_t value = s->soc_revision;

    visit_type_uint8(v, name, &value, errp);
}


void z63_prop_set_soc_revision(Object *obj, Visitor *v, const char *name,
                                      void *opaque, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);
    uint8_t value;

    if (!visit_type_uint8(v, name, &value, errp)) {
        return;
    }
    if (value > 15) {
        error_setg(errp, "soc-revision is bits 28..31 of the identity word, "
                         "so it must be 0..15");
        return;
    }
    s->soc_revision = value;
}


bool z63_prop_get_camctl(Object *obj, Error **errp)
{
    return NIKON_Z63(obj)->mcu.camctl_reply;
}


void z63_prop_set_camctl(Object *obj, bool value, Error **errp)
{
    NIKON_Z63(obj)->mcu.camctl_reply = value;
}


bool z63_prop_get_capsync(Object *obj, Error **errp)
{
    return NIKON_Z63(obj)->mcu.capsync;
}


void z63_prop_set_capsync(Object *obj, bool value, Error **errp)
{
    NIKON_Z63(obj)->mcu.capsync = value;
}


char *z63_prop_get_mcu_keys(Object *obj, Error **errp)
{
    return g_strdup(NIKON_Z63(obj)->mcu_keys ? NIKON_Z63(obj)->mcu_keys : "");
}


void z63_prop_set_lens(Object *obj, bool value, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    if (s->lens.sio) {
        error_setg(errp, "lens= is fixed once the machine is built");
        return;
    }
    s->lens_on = value;
}


void z63_prop_set_lens_replies(Object *obj, const char *value,
                                      Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    g_free(s->lens_replies);
    s->lens_replies = g_strdup(value);
    if (s->lens.sio) {                  /* qom-set at run time */
        z63_lens_set_replies(&s->lens, value, errp);
    }
}


char *z63_prop_get_mcu_rtc(Object *obj, Error **errp)
{
    return g_strdup(NIKON_Z63(obj)->mcu_rtc);
}


void z63_prop_set_mcu_rtc(Object *obj, const char *value,
                                 Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    g_free(s->mcu_rtc);
    s->mcu_rtc = g_strdup(value);
}


char *z63_prop_get_sio_sink(Object *obj, Error **errp)
{
    return g_strdup(NIKON_Z63(obj)->sio_sink);
}


void z63_prop_set_sio_sink(Object *obj, const char *value,
                                  Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    g_free(s->sio_sink);
    s->sio_sink = g_strdup(value);
}


bool z63_prop_get_mcu_peer(Object *obj, Error **errp)
{
    return NIKON_Z63(obj)->mcu_peer;
}


void z63_prop_set_mcu_peer(Object *obj, bool value, Error **errp)
{
    NIKON_Z63(obj)->mcu_peer = value;
}


char *z63_prop_get_mcu_image(Object *obj, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    return g_strdup(s->mcu_image);
}


void z63_prop_set_mcu_image(Object *obj, const char *value, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    g_free(s->mcu_image);
    s->mcu_image = g_strdup(value);
}


void z63_prop_get_f1r3_keepalive(Object *obj, Visitor *v,
                                        const char *name, void *opaque,
                                        Error **errp)
{
    uint32_t value = NIKON_Z63(obj)->mcu_f1r3_keepalive_s;

    visit_type_uint32(v, name, &value, errp);
}


void z63_prop_set_f1r3_keepalive(Object *obj, Visitor *v,
                                        const char *name, void *opaque,
                                        Error **errp)
{
    uint32_t value;

    if (!visit_type_uint32(v, name, &value, errp)) {
        return;
    }
    if (value > 60) {
        error_setg(errp, "mcu-f1r3-keepalive: %u is not in 0..60 s", value);
        return;
    }
    NIKON_Z63(obj)->mcu_f1r3_keepalive_s = value;
}


char *z63_prop_get_mcu_spi_peer(Object *obj, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    return g_strdup(s->mcu_spi_peer);
}


void z63_prop_set_mcu_spi_peer(Object *obj, const char *value,
                                      Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    g_free(s->mcu_spi_peer);
    s->mcu_spi_peer = g_strdup(value);
}


char *z63_prop_get_mcu_pins(Object *obj, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    return g_strdup(s->mcu_pins);
}


void z63_prop_set_mcu_pins(Object *obj, const char *value, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    g_free(s->mcu_pins);
    s->mcu_pins = g_strdup(value);
    /* qom-set at run time drives the pins at once, as the standalone MCU
     * machine's pins= does -- e.g. G0=1 / G0=0, the lens-detect line
     * (lenshw_detect_read 0x08035600: PG0 low is a lens on the mount),
     * to take a lens off and put it back. */
    if (s->real_mcu_built) {
        z63_stm32_pins(&s->real_mcu, value, errp);
        z63_lens_power(&s->lens);       /* G0: the lens on or off the mount */
    }
}


void z63_mcu_machine_init(MachineState *machine)
{
    NikonZ63McuMachine *s = OBJECT_CHECK(NikonZ63McuMachine, machine,
                                         TYPE_NIKON_Z63_MCU);

    if (!machine->kernel_filename) {
        error_report("nikon-z63-mcu needs -kernel <the MCU image, "
                     "<mcu-image.bi>>");
        exit(1);
    }
    Chardev *serial[6];

    for (unsigned i = 0; i < 6; i++) {
        serial[i] = serial_hd(i);
    }
    z63_stm32_init(&s->mcu, OBJECT(machine), machine->kernel_filename,
                   serial, &error_fatal);
    s->built = true;
    if (s->pins) {
        z63_stm32_pins(&s->mcu, s->pins, &error_fatal);
    }
}


char *z63_mcu_machine_get_pins(Object *obj, Error **errp)
{
    return g_strdup(OBJECT_CHECK(NikonZ63McuMachine, obj,
                                 TYPE_NIKON_Z63_MCU)->pins ?: "");
}


void z63_mcu_machine_set_pins(Object *obj, const char *value,
                                     Error **errp)
{
    NikonZ63McuMachine *s = OBJECT_CHECK(NikonZ63McuMachine, obj,
                                         TYPE_NIKON_Z63_MCU);

    g_free(s->pins);
    s->pins = g_strdup(value);
    if (s->built) {                     /* qom-set at run time */
        z63_stm32_pins(&s->mcu, value, errp);
    }
}


void z63_mcu_machine_class_init(ObjectClass *oc, const void *data)
{
    static const char * const valid_cpu_types[] = {
        ARM_CPU_TYPE_NAME("cortex-m4"),
        NULL
    };
    MachineClass *mc = MACHINE_CLASS(oc);

    mc->desc = "Nikon Z 6III body MCU alone (STM32F469 class, its own "
               "image via -kernel; experimental)";
    mc->init = z63_mcu_machine_init;
    mc->valid_cpu_types = valid_cpu_types;
    mc->default_cpu_type = ARM_CPU_TYPE_NAME("cortex-m4");
    object_class_property_add_str(oc, "pins", z63_mcu_machine_get_pins,
                                  z63_mcu_machine_set_pins);
    object_class_property_set_description(oc, "pins",
        "Drive MCU inputs, e.g. G7=1,C5=0 (a switch, a handshake line); at "
        "run time with qom-set /machine pins. See nikon-z63-stm32.h.");
}


const TypeInfo z63_mcu_machine_info = {
    .name          = TYPE_NIKON_Z63_MCU,
    .parent        = TYPE_MACHINE,
    .instance_size = sizeof(NikonZ63McuMachine),
    .class_init    = z63_mcu_machine_class_init,
    .interfaces    = arm_machine_interfaces,
};


void z63_machine_init(void)
{
    type_register_static(&z63_machine_info);
    type_register_static(&z63_mcu_machine_info);
}
