// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"


void z63_create_dma(NikonZ63State *s)
{
    s->seq_irq = qdev_get_gpio_in(s->gic, Z63_GIC_SPI(Z63_SPI_PMU));

    /*
     * IDMAC: this controller's six channels are SPI 76..81.
     *
     * They were wired to HDMAC's lines once, which was wrong, and then left
     * unwired because the controller's own descriptors (flat 0x451fdd58, ids
     * 0x17a..0x17d) carry no interrupt number. The runtime handler table
     * settles it. `sub_40C00704(intid, arg, handler)` stores {handler, arg}
     * at 0xa02c2c750 + intid * 0x18, and dumping that table from a running
     * machine gives 199 installed handlers. Six of them are IDMAC0_0 through
     * IDMAC2_1 -- INTIDs 108..113, SPI 76..81 -- with handlers 0x40c1878c,
     * 0x40c1882c, 0x40c188cc, 0x40c1896c, 0x40c18a0c and 0x40c18aac, one per
     * channel and 0xa0 apart.
     *
     * And the first of them reads this controller:
     *
     *     sub_40C1878C:  v0 = MEMORY[0x155C0008];
     *                    if (v0 & 0x10) { ... MEMORY[0x155C000C] ... }
     *
     * 0x155c0000 is z63_dma_bases[0], so the block this board models as its
     * main DMA is IDMAC, and bank-major channel numbering lines up with the
     * SPI order: bank 0 channels 0 and 1 are SPI 76 and 77, bank 1 is 78 and
     * 79, bank 2 is 80 and 81.
     *
     * This matters well beyond the DMA. The ROM-to-RAM copy in
     * sub_40CAB028 -- the one sub_40D710DC runs before setting ROMRAM's
     * stage-6 bit -- waits on this completion, and ROMRAM's stage 6 is what
     * the whole display and menu lifecycle waits for. See
     * docs/serial-nor-resources.md for that chain.
     */
    for (unsigned ch = 0; ch < Z63_DMA_CHANNELS; ch++) {
        s->dma_irq[ch] = qdev_get_gpio_in(s->gic,
                                          Z63_GIC_SPI(Z63_SPI_IDMAC0_0 + ch));
    }

    for (unsigned bank = 0; bank < Z63_DMA_BANKS; bank++) {
        s->dma_bank[bank].s = s;
        s->dma_bank[bank].bank = bank;
        memory_region_init_io(&s->dma_region[bank], OBJECT(s), &z63_dma_ops,
                              &s->dma_bank[bank], "z63-main-dma",
                              Z63_DMA_BANK_SIZE);
        memory_region_add_subregion(get_system_memory(),
                                    z63_dma_bases[bank],
                                    &s->dma_region[bank]);
    }
    for (unsigned ch = 0; ch < Z63_DMA_CHANNELS; ch++) {
        s->dma_regs[ch][0x10 / 4] = 2; /* idle */
    }
}


/* ------------------------------------------------------------------ */
/* GPIO / pin configuration ("gpio-top", our DTB's PDR block)         */
/*                                                                    */
/* Five banks of pin configuration registers at 0x0d151000, offsets    */
/* 0x00..0x60, 16-bit payload. Writes carry a write mask in the high   */
/* half and the value in the low half, so a read-modify-write only     */
/* touches the pins it names -- the image programs pin muxes here.     */
/* ------------------------------------------------------------------ */

bool z63_gpio_offset(hwaddr addr, unsigned size)
{
    return size == 4 && !(addr & 3) && addr / 0x100 < Z63_GPIO_BANKS &&
           (addr % 0x100) / 4 < Z63_GPIO_WORDS;
}


/* "B12=a3:2+E3=a3:3+D12=a4:3": this MCU pin and this EXPEED port bit are
 * the same wire. The separator is "+" because "," belongs to -machine;
 * inside an entry ":" separates the port bit's two numbers. Parsed once,
 * and every wire is reported, so a wrong pairing is visible in the log
 * rather than only in a stall - the same rule mcu-spi-peer= follows. */
void z63_wires_parse(NikonZ63State *s)
{
    g_auto(GStrv) items;

    s->wires_parsed = true;
    s->n_wires = 0;
    if (!s->mcu_wires || !*s->mcu_wires) {
        return;
    }
    items = g_strsplit_set(s->mcu_wires, "+", -1);
    for (char **it = items; *it; it++) {
        Z63McuWire w;
        char mcu[8] = "", wire[8] = "";
        char port;
        unsigned pin;

        if (!**it) {
            continue;
        }
        if (sscanf(*it, "%7[^=]=%7s", mcu, wire) != 2 ||
            sscanf(mcu, "%c%u", &port, &pin) != 2 ||
            (port = g_ascii_toupper(port)) < 'A' || port > 'K' || pin > 15 ||
            sscanf(wire, "a%hhu:%hhu", &w.a53_bank, &w.a53_bit) != 2 ||
            w.a53_bank >= Z63_GPIO_BANKS || w.a53_bit > 15) {
            error_report("mcu-wires: '%s' is not <port><pin>=a<port>:<bit> "
                         "(e.g. B12=a3:2); ignoring it", *it);
            continue;
        }
        if (s->n_wires == Z63_MCU_WIRES_MAX) {
            error_report("mcu-wires: more than %u wires; '%s' ignored",
                         Z63_MCU_WIRES_MAX, *it);
            continue;
        }
        w.mcu_port = port - 'A';
        w.mcu_pin = pin;
        s->wires[s->n_wires++] = w;
        error_report("Z63_MCU_WIRE: P%c%u <-> EXPEED port %u bit %u "
                     "(declared, see mcu-wires=)",
                     port, pin, w.a53_bank, w.a53_bit);
    }
}


/* What the MCU is putting on a wired line: its ODR bit, the reading a pin
 * configured as an output gives. Asked every time the EXPEED reads that
 * port, which needs no callback and cannot miss a change. */
uint16_t z63_wires_mcu_levels(NikonZ63State *s, unsigned bank,
                                     uint16_t value)
{
    for (unsigned i = 0; s->real_mcu_built && i < s->n_wires; i++) {
        Z63McuWire *w = &s->wires[i];

        if (w->a53_bank == bank &&
            ((s->real_mcu.gpio[w->mcu_port].moder >> (2 * w->mcu_pin)) & 3)
            == 1) {
            /* Only an output of the MCU drives the line. A wire whose MCU
             * end is an input is driven by the EXPEED, and there the
             * EXPEED's own storage is already the answer -- overlaying the
             * MCU's ODR bit would mask what the firmware itself put there. */
            unsigned level = (s->real_mcu.gpio[w->mcu_port].odr >>
                              w->mcu_pin) & 1;

            value = (value & ~(1u << w->a53_bit)) | (level << w->a53_bit);
        }
    }
    if (s->real_mcu_built && bank == 3) {
        /* The shutter button's contacts (nikon-z63-mcukeys.h). */
        value = (value & ~((1u << Z63_RELEASE_HALF_BIT) |
                           (1u << Z63_RELEASE_FULL_BIT))) |
                z63_mcukeys_contacts(&s->real_mcu);
    }
    return value;
}


/* The EXPEED wrote a wired port: hand the bit to the MCU's pin, which is
 * what that firmware would see on the part (through SYSCFG to EXTI, see
 * z63_stm32_gpio_drive). */
void z63_wires_drive_mcu(NikonZ63State *s, unsigned bank,
                                uint16_t value)
{
    for (unsigned i = 0; s->real_mcu_built && i < s->n_wires; i++) {
        Z63McuWire *w = &s->wires[i];

        if (w->a53_bank == bank) {
            unsigned level = (value >> w->a53_bit) & 1;
            Z63Stm32Gpio *g = &s->real_mcu.gpio[w->mcu_port];

            if (level != w->level &&
                ((g->moder >> (2 * w->mcu_pin)) & 3) != 1 &&
                w->named < Z63_MCU_WIRE_NAMED) {
                w->named++;
                error_report("Z63_MCU_WIRE: EXPEED port %u bit %u -> P%c%u "
                             "= %u (pc=0x%" PRIx64 ")", w->a53_bank,
                             w->a53_bit, 'A' + w->mcu_port, w->mcu_pin,
                             level, z63_current_pc());
            }
            w->level = level;
            z63_stm32_gpio_drive(g, w->mcu_pin, level);
        }
    }
}


/* The MCU changed an output pin: on the board that is an edge into the
 * EXPEED's EXT_INT block (nikon-z63-extint.h). The firmware's own line
 * descriptors put EXT_INT_n on port 3 bit n, which is why a bank-3 wire
 * drives line = bit; port 4 has no line named by anything read so far, and
 * its one wired bit (the ACK line) is polled rather than waited on, so it
 * is left to the readable level. z63_mcu_lines() does the same job for the
 * synthetic peer. */
void z63_wires_pin_out(void *opaque, unsigned port, unsigned pin,
                              bool level)
{
    NikonZ63State *s = opaque;

    /* The top LCD's inputs (nikon-z63-toplcd.h). */
    if (port == Z63_TOPLCD_SCS_PORT && pin == Z63_TOPLCD_SCS_PIN) {
        z63_toplcd_scs(&s->toplcd, level);
    } else if (port == Z63_TOPLCD_DISP_PORT && pin == Z63_TOPLCD_DISP_PIN) {
        z63_toplcd_disp(&s->toplcd, level);
    } else if (port == Z63_TOPLCD_START_PORT &&
               pin == Z63_TOPLCD_START_PIN) {
        z63_toplcd_start(&s->toplcd, level);
    }
    /* The lens's power paths A (PB0) and B (PA9), nikon-z63-lens.h. */
    if ((port == 1 && pin == 0) || (port == 0 && pin == 9)) {
        z63_lens_power(&s->lens);
    }
    if (!s->wires_parsed) {
        z63_wires_parse(s);
    }
    for (unsigned i = 0; i < s->n_wires; i++) {
        Z63McuWire *w = &s->wires[i];

        if (w->mcu_port != port || w->mcu_pin != pin) {
            continue;
        }
        if (w->named < Z63_MCU_WIRE_NAMED) {
            w->named++;
            error_report("Z63_MCU_WIRE: P%c%u -> EXPEED port %u bit %u = %u",
                         'A' + port, pin, w->a53_bank, w->a53_bit, level);
        }
        if (w->a53_bank == 3) {
            z63_extint_set(&s->extint, w->a53_bit, level);
        }
    }
}


/* The MCU's buttons changed: the shutter button's contacts on the EXPEED
 * side are edges into EXT_INT_4 and 5 (nikon-z63-mcukeys.h). */
void z63_release_contacts(NikonZ63State *s)
{
    uint16_t closed = z63_mcukeys_contacts(&s->real_mcu);

    z63_extint_set(&s->extint, Z63_RELEASE_HALF_BIT,
                   (closed >> Z63_RELEASE_HALF_BIT) & 1);
    z63_extint_set(&s->extint, Z63_RELEASE_FULL_BIT,
                   (closed >> Z63_RELEASE_FULL_BIT) & 1);
}


uint16_t z63_gpio_board_inputs(NikonZ63State *s, hwaddr addr,
                                      uint16_t value)
{
    if (addr == Z63_BODY_RESUME_WORD) {
        value = (value & ~(1u << Z63_BODY_RESUME_BIT)) |
                ((uint16_t)s->body_resume << Z63_BODY_RESUME_BIT);
    }
    if (addr == Z63_USB_VBUS_WORD) {
        value = (value & ~(1u << Z63_USB_VBUS_BIT)) |
                (s->usb_cable << Z63_USB_VBUS_BIT);
    }
    if (addr == Z63_LENS_RDY_WORD) {
        value = z63_lens_rdy_word(&s->lens, value);     /* pin 41 */
    }
    return value;
}


uint64_t z63_gpio_read(void *opaque, hwaddr addr, unsigned size)
{
    NikonZ63State *s = opaque;

    if (!z63_gpio_offset(addr, size)) {
        z63_stop_read("GPIO_TOP", Z63_GPIO_TOP_BASE + addr, size);
        return 0;
    }
    /*
     * With gpio-input-level set, every bank's input register answers that
     * word instead of what the guest last wrote. This is a MEASUREMENT
     * KNOB, not a model: the real values are per pin and are not known
     * here. It exists because every pin currently reads 0 -- sub_40C15BFC
     * reads a bank base out of the runtime array at 0xa02dc41b8 and returns
     * (*base >> pin[+8]) & 1 -- and camera switches are usually active low,
     * so all-zero may be telling the application that every switch is
     * closed. Flipping the whole word is the cheapest way to find out
     * whether GPIO is the gate on the display coming up. Default 0, which
     * is exactly the previous behaviour.
     */
    if (s->gpio_input_level_set && (addr % 0x100) == 0x010) {
        return s->mcu_peer ? z63_mcu_gpio(&s->mcu, 4, s->gpio_input_level)
                           : s->gpio_input_level;
    }
    /* The pins the MCU drives (nikon-z63-mcu.h): port p's data word is at
     * 4 * p in the first bank. With the real MCU the same wires come from
     * mcu-wires=, which overlays only the bits that are wired. */
    if (s->mcu_peer && (addr == 0x00c || addr == 0x010)) {
        return z63_gpio_board_inputs(s, addr,
            z63_mcu_gpio(&s->mcu, addr / 4, s->gpio_config[0][addr / 4]));
    }
    if (!s->wires_parsed) {
        z63_wires_parse(s);
    }
    if (s->real_mcu_built && addr < 0x100 && !(addr % 4)) {
        return z63_gpio_board_inputs(s, addr,
            z63_wires_mcu_levels(s, addr / 4, s->gpio_config[0][addr / 4]));
    }

    /*
     * Diagnostics for the one lead this block has given. Every register in
     * it reads back what was written, so a register the firmware reads far
     * more often than it writes is a register it expects the outside world
     * to change -- a switch, a door, a battery contact. In a 40-second idle
     * run +0x10 of bank 0 was read 161 times and always answered 0, which is
     * the shape the memory note calls "a guest polling a model that cannot
     * change". This names the reader so the next step is a code address
     * rather than a guess. It is removed once that is known.
     */
    if (addr == 0x010 && ++s->gpio_poll_count[addr / 4] == 20) {
        error_report("Z63_GPIO_TOP: +0x010 read 20 times, last from "
                     "pc=0x%" PRIx64 ", always answering 0x%x -- an input "
                     "this model never changes", z63_current_pc(),
                     s->gpio_config[0][4]);
    }
    return z63_gpio_board_inputs(s, addr,
                                 s->gpio_config[addr / 0x100][(addr % 0x100) / 4]);
}


void z63_power_hold_dropped(NikonZ63State *s)
{
    bool shutdown = !s->power_off || !strcmp(s->power_off, "shutdown");

    error_report("Z63_POWER: the EXPEED dropped its power-hold line (GPIO "
                 "port 3 bit 11, pc=0x%" PRIx64 ") -- %s", z63_current_pc(),
                 shutdown ? "the camera switched itself off; shutting down "
                            "(power-off=shutdown)"
                          : "power-off=continue, the EXPEED idles");
    if (shutdown) {
        qemu_system_shutdown_request(SHUTDOWN_CAUSE_GUEST_SHUTDOWN);
    }
}


void z63_gpio_write(void *opaque, hwaddr addr, uint64_t value,
                           unsigned size)
{
    NikonZ63State *s = opaque;
    uint16_t *config;
    uint16_t mask;

    if (!z63_gpio_offset(addr, size)) {
        z63_stop_write("GPIO_TOP", Z63_GPIO_TOP_BASE + addr, size, value);
        return;
    }
    config = &s->gpio_config[addr / 0x100][(addr % 0x100) / 4];
    mask = value >> 16;
    *config = (*config & ~mask) | ((uint16_t)value & mask);
    if (s->mcu_peer && addr < 0x100 && !(addr % 4)) {
        z63_mcu_gpio_out(&s->mcu, addr / 4, *config);
    }
    if (!s->wires_parsed) {
        z63_wires_parse(s);
    }
    if (addr < 0x100 && !(addr % 4)) {
        z63_wires_drive_mcu(s, addr / 4, *config);
    }
    if (addr == Z63_AUDIO_CS_PORT * 4) {
        z63_audio_cs(&s->audio, *config);
    }
    if (addr == Z63_LENS_REQ_WORD && (mask & (1u << Z63_LENS_REQ_BIT))) {
        z63_lens_request(&s->lens, (*config >> Z63_LENS_REQ_BIT) & 1);
    }
    if (addr == Z63_POWER_HOLD_WORD && (mask & Z63_POWER_HOLD_BIT) &&
        !(value & Z63_POWER_HOLD_BIT)) {
        z63_power_hold_dropped(s);
    }
    if (addr == Z63_TOUCH_POWER_PORT * 4 &&
        (mask & (1u << Z63_TOUCH_POWER_BIT))) {
        z63_touch_power(&s->touch, (*config >> Z63_TOUCH_POWER_BIT) & 1);
    }
    /*
     * 0x0d151404, bank 4 word 1 of this window: the CPU release the boot
     * ROM performs for the Linux core. The image's own copy of the ROM
     * service page (0x401953e0, run from WorkSRAM at 0x082013e0) writes
     * 0x00010001 here and then executes SEV; the caller is the RTOS's
     * Linux loader at 0x40c9ce60, which has just put the kernel entry in
     * x2. On the body this is what actually starts CPU3 -- 0x0d154000 is
     * the cold-boot release the other cores use.
     *
     * Without this the write lands in the pin-config store and nothing
     * happens, which is why share_mem was never published: the RTOS was
     * waiting for a core it had already asked for.
     */
    if (addr == 0x404 && (value & 1)) {
        z63_release_cpu3_from_mailbox(s);
    }
}


const MemoryRegionOps z63_gpio_ops = {
    .read = z63_gpio_read,
    .write = z63_gpio_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
};


/* ------------------------------------------------------------------ */
/* Machine init                                                        */
/* ------------------------------------------------------------------ */

/* The display window's keyboard, as camera buttons (nikon-z63-mcu.h). */
void z63_kbd_event(DeviceState *dev, QemuConsole *src, InputEvent *evt)
{
    NikonZ63State *s = NIKON_Z63(qdev_get_machine());
    InputKeyEvent *key;

    if (evt->type != INPUT_EVENT_KIND_KEY) {
        return;
    }
    key = evt->u.key.data;
    if (s->real_mcu_built) {
        z63_mcukeys_kbd(&s->real_mcu, qemu_input_key_value_to_qcode(key->key),
                        key->down);
        z63_release_contacts(s);
        return;
    }
    if (!s->mcu_peer || !s->mcu.queue) {
        return;
    }
    z63_mcu_kbd(&s->mcu, qemu_input_key_value_to_qcode(key->key), key->down);
}


void z63_prop_get_gpio_input(Object *obj, Visitor *v, const char *name,
                                    void *opaque, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);
    uint64_t value = s->gpio_input_level;

    visit_type_uint64(v, name, &value, errp);
}


void z63_prop_set_gpio_input(Object *obj, Visitor *v, const char *name,
                                    void *opaque, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);
    uint64_t value;

    if (!visit_type_uint64(v, name, &value, errp)) {
        return;
    }
    if (value > UINT32_MAX) {
        error_setg(errp, "gpio-input-level must fit in 32 bits");
        return;
    }
    s->gpio_input_level = value;
    s->gpio_input_level_set = true;
}


void z63_prop_set_mcu_keys(Object *obj, const char *value,
                                  Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    /* Before the machine is built this is the report sent after the boot
     * sequence; afterwards (qom-set) it is sent at once. With the real MCU
     * it is the buttons' levels, applied at once or at machine init. */
    if (s->real_mcu_built) {
        if (!z63_mcukeys_set(&s->real_mcu, value, errp)) {
            return;
        }
        z63_release_contacts(s);
    } else if (s->mcu_peer && s->mcu.queue) {
        if (!z63_mcu_keys(&s->mcu, value, errp)) {
            return;
        }
    } else {
        g_free(s->mcu.keys_at_boot);
        s->mcu.keys_at_boot = g_strdup(value);
    }
    g_free(s->mcu_keys);
    s->mcu_keys = g_strdup(value);
    if (s->movie.path) {
        z63_movie_keys(&s->movie, value);
    }
}


char *z63_prop_get_mcu_wires(Object *obj, Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    return g_strdup(s->mcu_wires);
}


void z63_prop_set_mcu_wires(Object *obj, const char *value,
                                   Error **errp)
{
    NikonZ63State *s = NIKON_Z63(obj);

    g_free(s->mcu_wires);
    s->mcu_wires = g_strdup(value);
}
