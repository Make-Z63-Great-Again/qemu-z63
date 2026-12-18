// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"


/* ------------------------------------------------------------------ */
/* nkj-uart, modelled from Nikon's own driver                          */
/*                                                                     */
/* The register map is not inferred. It is the published source:       */
/* nkj_uart.c out of the official OSS release for these bodies (kept   */
/* at reference-from-z8-research/nkj_uart.c, Copyright 2018 Nikon),    */
/* 0x10 bytes per port -- which is also what the device tree says,     */
/* `reg = <0 0xf000000 0 0x10>`, and what UART_PORT_SIZE means.        */
/*                                                                     */
/* The previous stand-in answered every read with 0x62 and treated     */
/* every offset below 9 as a transmit register. Both were wrong: the   */
/* data register is +0x04, and the firmware never writes it at all.    */
/*                                                                     */
/*   0x00 UA_MODE          ENABLE = bit0                               */
/*   0x01 UA_CONTROL       TX_ENABLE=0 RX_ENABLE=1 TX_INT_IDLE=2       */
/*                         TX_INT=3 RX_INT=4 RESET=7                   */
/*   0x02 UA_CONFIG        CS8..CS9, ODD_PARITY=3, PARITY_ENABLE=4      */
/*   0x03 UA_STATUS        TX_BUSY=0 TX_EMPTY=1 RX_READY=2             */
/*                         OVERRUN_ERR=3 FRAME_ERR=4 PARITY_ERR=5      */
/*                         ERR_CLR=7                                   */
/*   0x04 UA_DATA          transmit (driver uses writew) / receive     */
/*   0x06/0x07 UA_BAUD     16-bit, divisor = uartclk / baud - 1        */
/*   0x0C UA_FIFO_CONTROL  16-bit; FIFO1_ENABLE=0 FIFO2_ENABLE=1       */
/*                         FIFO1_RESET=2 FIFO2_RESET=3                 */
/*                         TX_INT_ENABLE=9 TX_REQUESTED=10             */
/*                         RX_IDLE_ENABLE=11                           */
/*   0x0E UA_FIFO_BYTE     high byte = capacity, low byte = occupancy  */
/*                                                                     */
/* Every config write is a latch, and that is not a shortcut: the       */
/* driver read-modify-writes UA_CONTROL (start_tx sets TX_ENABLE and    */
/* TX_INT, stop_tx clears TX_INT) and reads UA_FIFO_CONTROL back        */
/* before OR-ing into it, so those two must return what was written.    */
/*                                                                     */
/* Transmit is instantaneous here, so TX_BUSY reads 0 and TX_EMPTY      */
/* reads 1 -- which is what both the driver's spin loops and the        */
/* firmware's own +0x03 poll are waiting for. The baud register is      */
/* kept but not interpreted: the driver computes 120000000/115200 - 1   */
/* = 1040 = 0x410 itself and simply stores it, and the firmware's       */
/* uart_init writes exactly that same 0x410, so nothing in the guest    */
/* depends on the model knowing the clock.                             */
/*                                                                     */
/* The TX interrupt is a level the driver clears itself: start_tx sets  */
/* TX_INT, TX_INT_ENABLE and TX_REQUESTED, the ISR drains the buffer,   */
/* and stop_tx clears TX_INT and TX_INT_ENABLE, so the line falls       */
/* again and cannot storm. Without it the tty write path would never    */
/* drain. Kernel printk does not need it at all: nkj_console_putchar    */
/* polls UA_STATUS and writes UA_DATA directly.                        */
/*                                                                     */
/* RX is a 128-byte FIFO, which is the fifosize the driver declares.    */
/* RX_READY is level, and the driver's rx_chars loop clears it by       */
/* reading UA_DATA, so the line falls when the FIFO empties. A byte     */
/* arriving with no room sets OVERRUN_ERR, the bit the driver already   */
/* watches for.                                                        */
/*                                                                     */
/* One write is deliberately left unexplained rather than guessed at:   */
/* the firmware's uart_init does `+0x03 <- 1`, writing TX_BUSY into     */
/* UA_STATUS, while the official driver only ever writes ERR_CLR there. */
/* What bit 0 means on a status write is not documented anywhere, so    */
/* it is accepted and given no effect.                                 */
/*                                                                     */
/* Console output needs no interrupt; console *input* does -- and the   */
/* device tree is in the way. `console = "disabled"` makes nkj_uart_    */
/* probe set is_real_serial = false, which skips request_irq entirely   */
/* and turns start_tx into a discard. nkj_console_putchar ignores that  */
/* flag, so TX still works and RX silently does not. A device tree      */
/* carrying that property has to have it removed before a prompt can    */
/* be answered, which is presumably what the Z8 project ended up doing  */
/* to get RX and TX counts in /proc/interrupts.                        */
/* ------------------------------------------------------------------ */

void z63_uart_update_irqs(NikonZ63State *s, unsigned port)
{
    uint8_t ctl = s->uart_reg[port][0x01];
    uint16_t fc = s->uart_reg[port][0x0c] |
                  ((uint16_t)s->uart_reg[port][0x0d] << 8);
    /* Only port 0 has a backend, so only port 0 can have a byte waiting. */
    bool rx = port == 0 && s->uart_rx_count != 0;

    /* RX: held while a byte is waiting and the driver asked for it. */
    z63_set_irq(s->uart_irq[port],
                rx && (ctl & 0x02) && (ctl & 0x10),
                port == 0 ? "uart0-rx" :
                port == 1 ? "uart1-rx" : "uart2-rx");

    /* TX: held while the driver wants room. It clears both enables in
     * stop_tx, which is what makes this self-terminating. */
    z63_set_irq(s->uart_tx_irq[port],
                (ctl & 0x08) && (fc & 0x0200) && (fc & 0x0400),
                port == 0 ? "uart0-tx" :
                port == 1 ? "uart1-tx" : "uart2-tx");
}


int z63_uart_can_receive(void *opaque)
{
    NikonZ63State *s = opaque;
    return (int)sizeof(s->uart_rx) - (int)s->uart_rx_count;
}


void z63_uart_receive(void *opaque, const uint8_t *buf, int size)
{
    NikonZ63State *s = opaque;

    for (int i = 0; i < size; i++) {
        if (s->uart_rx_count == sizeof(s->uart_rx)) {
            s->uart_reg[0][0x03] |= 0x08; /* UA_STATUS_OVERRUN_ERR */
            continue;
        }
        s->uart_rx[(s->uart_rx_head + s->uart_rx_count) % sizeof(s->uart_rx)] =
            buf[i];
        s->uart_rx_count++;
    }
    z63_uart_update_irqs(s, 0);
}


void z63_uart_event(void *opaque, QEMUChrEvent event)
{
}


uint64_t z63_uart_read(void *opaque, hwaddr addr, unsigned size)
{
    NikonZ63State *s = opaque;

    unsigned port = addr / Z63_UART_PORT_SIZE;
    hwaddr off = addr % Z63_UART_PORT_SIZE;

    if (port >= Z63_UART_PORTS) {
        z63_stop_read("UART", Z63_UART_BASE + addr, size);
        return 0;
    }

    switch (off) {
    case 0x03: {
        uint8_t st = s->uart_reg[port][0x03] & ~0x01; /* TX_BUSY never true */

        st |= 0x02;                             /* TX_EMPTY: instant TX */
        if (port == 0 && s->uart_rx_count) {
            st |= 0x04;
        } else {
            st &= ~0x04;
        }
        return st;
    }
    case 0x04:
        if (port != 0 || !s->uart_rx_count) {
            /* The driver only reads the data register once RX_READY is
             * set, so this is an access the hardware would not see. No
             * meaning is claimed for the value. Ports 1 and 2 have no
             * backend, so RX_READY is never set for them. */
            return 0;
        }
        {
            uint8_t ch = s->uart_rx[s->uart_rx_head % sizeof(s->uart_rx)];

            s->uart_rx_head = (s->uart_rx_head + 1) % sizeof(s->uart_rx);
            s->uart_rx_count--;
            z63_uart_update_irqs(s, 0);
            qemu_chr_fe_accept_input(&s->serial);
            return ch;
        }
    case 0x0e:
        /* Capacity in the high byte, occupancy in the low byte. Transmit
         * is instantaneous, so nothing is ever queued. */
        return (uint64_t)s->uart_reg[port][0x0f] << 8;
    default:
        return s->uart_reg[port][off];
    }
}


void z63_uart_write(void *opaque, hwaddr addr, uint64_t value,
                           unsigned size)
{
    NikonZ63State *s = opaque;
    uint8_t v = value & 0xff;

    unsigned port = addr / Z63_UART_PORT_SIZE;
    hwaddr off = addr % Z63_UART_PORT_SIZE;

    if (port >= Z63_UART_PORTS) {
        z63_stop_write("UART", Z63_UART_BASE + addr, size, value);
        return;
    }

    switch (off) {
    case 0x01:
        if (v & 0x80) {
            /* UA_CONTROL_RESET is "reset & disable all" in the driver, and
             * it is treated as a command bit: the bit reads back zero.
             *
             * It clears the block except UA_MODE (+0x00). Clearing that too
             * was the first choice here, on the grounds that it could not be
             * observed from either guest; that turned out to be wrong and is
             * the reason this comment exists. The RTOS resets the port from
             * 0x4017a014 while the LI payload holds the console, and the LI
             * nkj driver never writes UA_MODE again -- it inherits a port the
             * RTOS has already enabled. With UA_MODE cleared, every console
             * character the kernel wrote to +0x04 was dropped by the transmit
             * gate below, so Linux booted to userspace with a completely
             * silent console. Preserving UA_MODE across the reset is the
             * conservative choice: it keeps a port that one guest enabled
             * usable by the other. Which registers the real block actually
             * clears is still unmeasured. */
            uint8_t mode = s->uart_reg[port][0x00];

            memset(s->uart_reg[port], 0, Z63_UART_PORT_SIZE);
            s->uart_reg[port][0x00] = mode;
            break;
        }
        s->uart_reg[port][0x01] = v;
        break;
    case 0x03:
        if (v & 0x80) {
            s->uart_reg[port][0x03] &= ~0x38; /* UA_STATUS_ERR_CLR */
        }
        /* Bit 0 is written by the firmware's uart_init and has no
         * documented meaning on a status write. No effect is claimed. */
        break;
    case 0x04:
        if (!(s->uart_reg[port][0x00] & 0x01)) {
            /* UA_MODE_ENABLE gates transmit. */
            if (!s->uart_drop_reported[port]) {
                s->uart_drop_reported[port] = true;
                error_report("Z63_UART%u: transmit of 0x%02x from pc=0x%"
                             PRIx64 " dropped because UA_MODE_ENABLE is clear"
                             " (mode=0x%02x control=0x%02x)", port,
                             (unsigned)(v & 0xff), z63_current_pc(),
                             s->uart_reg[port][0x00], s->uart_reg[port][0x01]);
            }
        } else if (port == 0) {
            uint8_t ch = v;

            qemu_chr_fe_write(&s->serial, &ch, 1);
        } else if (!s->uart_drop_reported[port]) {
            /*
             * Ports 1 and 2 have no backend. On a body they go somewhere --
             * the name table says they exist and sub_40C1A604 enables one --
             * but what is on the far end is not known here, and this machine
             * offers one chardev. Discarding the byte is a DECLARED CHOICE:
             * it is what a port with nothing attached does for transmit, and
             * it is reported once per port so a guest that is talking to a
             * peripheral this way cannot do it unnoticed.
             */
            s->uart_drop_reported[port] = true;
            error_report("Z63_UART%u: transmit of 0x%02x from pc=0x%" PRIx64
                         " discarded -- this port has no backend, see the "
                         "comment in z63_uart_write", port,
                         (unsigned)(v & 0xff), z63_current_pc());
        }
        break;
    default:
        s->uart_reg[port][off] = v;
        break;
    }

    z63_uart_update_irqs(s, port);
}


const MemoryRegionOps z63_uart_ops = {
    .read = z63_uart_read,
    .write = z63_uart_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4 },
    /* The driver mixes readb/writeb with readw/writew, and UA_BAUD and
     * UA_FIFO_CONTROL are 16-bit registers reached as two byte halves.
     * Doing this at byte granularity lets the core split any access. */
    .impl = { .min_access_size = 1, .max_access_size = 1 },
};
