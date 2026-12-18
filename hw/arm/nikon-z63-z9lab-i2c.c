// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


/* Cadence-compatible I2C subset, native 40c16c74/40c16cf8/40c16e68.
 * Explicit empty-bus fixture: no attached camera parts and no successful
 * transfer or receive data. Normal master addressing NACKs; slave monitoring
 * waits for an absent ACK without synthesizing completion or a NACK IRQ.
 * Monitor polling is abstract (idle between attempts), not wire timing. */
int i2c_channel(NikonZ9State *s, hwaddr addr, unsigned size)
{
    if (!s->i2c_fixture || size != 4 || (addr & 3) ||
        addr < 0x0e005000 || addr >= 0x0e006000 ||
        ((addr - 0x0e005000) & 0x3ff) > 0x28) {
        return -1;
    }
    return (addr - 0x0e005000) / 0x400;
}


void i2c_update_irq(NikonZ9State *s, unsigned ch)
{
    qemu_set_irq(s->i2c_irq[ch], !!(s->i2c[ch][4] & ~s->i2c[ch][8] & 0x2ff));
}


bool i2c_read(NikonZ9State *s, hwaddr addr, unsigned size, uint64_t *value)
{
    int ch = i2c_channel(s, addr, size);
    if (ch < 0) {
        return false;
    }
    unsigned off = addr & 0x3ff;
    if (off == 0xc && s->i2c_rx_count[ch]) {
        *value = s->i2c_rx[ch][s->i2c_rx_head[ch]++];
        s->i2c_rx_count[ch]--;
        return true;
    }
    if (((s->orientation_fixture && ch == 3 && s->i2c[ch][2] == 0x1d) ||
         (zr_orientation_enabled(s) && ch == 3 && s->i2c[ch][2] == 0x68) ||
         (zr_lcd_control_enabled(s) && ch == 0 && s->i2c[ch][2] == 0x11)) &&
        (off == 0x24 || off == 0x28)) {
        *value = 0; /* diagnostic write-only readback assumption for native ISR */
        return true;
    }
    if (off == 0xc || off == 0x24 || off == 0x28) {
        return false; /* no RX source; write-only enables not guessed readable */
    }
    if (off == 4) {
        *value = (s->i2c_tx_count[ch] ? 0x40 : 0) |
                 (s->i2c_rx_count[ch] ? 0x20 : 0);
    } else if (off == 0x14 && !(s->i2c[ch][0] & 1)) {
        *value = s->i2c_tx_count[ch];
    } else {
        *value = s->i2c[ch][off / 4];
    }
    return true;
}


bool i2c_write(NikonZ9State *s, hwaddr addr, uint64_t value, unsigned size)
{
    int ch = i2c_channel(s, addr, size);
    if (ch < 0) {
        return false;
    }
    uint32_t *r = s->i2c[ch];
    unsigned off = addr & 0x3ff;
    switch (off) {
    case 0:
        if (value & ~UINT32_C(0xff7f)) {
            return false; /* native optional bit 7 not identified for this part */
        }
        if (value & 0x40) {
            s->i2c_tx_count[ch] = 0;
            s->i2c_rx_count[ch] = s->i2c_rx_head[ch] = 0;
            r[5] = 0;
        }
        r[0] = value & ~0x40u; /* CLR_FIFO self clears */
        if (!(value & 0x20)) {
            s->i2c_monitor[ch] = false;
        }
        break;
    case 8:
        if (value > ((r[0] & 4) ? 0x7f : 0x3ff) ||
            (((r[0] & 0x23) == 0x23) &&
             !(s->orientation_fixture && ch == 3 && value == 0x1d) &&
             !(zr_orientation_enabled(s) && ch == 3 && value == 0x68))) {
            return false; /* bit5 RX supported only for the provided peer */
        }
        r[2] = value;
        if (r[0] & 2) {
            if (zr_lcd_control_enabled(s) && ch == 0 && value == 0x11) {
                if (!zr_lcd_control_transfer(s, ch)) {
                    return false;
                }
            } else if (s->orientation_fixture && ch == 3 && value == 0x1d) {
                if (!orientation_transfer(s, ch)) {
                    return false;
                }
            } else if (zr_orientation_enabled(s) && ch == 3 && value == 0x68) {
                if (!zr_orientation_transfer(s, ch)) {
                    return false;
                }
            } else if (r[0] & 0x20) {
                s->i2c_monitor[ch] = true;
                fprintf(stderr, "Z9_I2C monitor ch=%d addr=%x waits for absent slave; no IRQ\n", ch, (uint32_t)value);
            } else {
                r[4] |= 4; /* missing slave address NACK, never COMP/DATA */
                fprintf(stderr, "Z9_I2C NACK ch=%d addr=%x direction=%s\n", ch, (uint32_t)value, r[0] & 1 ? "read" : "write");
            }
        }
        break;
    case 0xc:
        if (value > 255 || (r[0] & 1)) {
            return false;
        }
        if (s->i2c_tx_count[ch] == 16) {
            r[4] |= 0x40; /* real provisioned FIFO overflow, no data consumed */
        } else {
            s->i2c_tx[ch][s->i2c_tx_count[ch]++] = value;
        }
        break;
    case 0x10:
    case 0x24:
    case 0x28:
        if (value & ~UINT32_C(0x2ff)) {
            return false;
        }
        if (off == 0x10) {
            r[4] &= ~value;
        } else if (off == 0x24) {
            r[8] &= ~value;
        } else {
            r[8] |= value;
        }
        break;
    case 0x14:
    case 0x18:
    case 0x1c:
        if (value > 255) {
            return false;
        }
        r[off / 4] = value;
        break;
    default:
        return false;
    }
    i2c_update_irq(s, ch);
    return true;
}
