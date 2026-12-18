// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


/* Diagnostic peer inferred from the original 40c8b278/40c8c98c consumers:
 * ch3/address 1d, status bit3 and six big-endian left-justified 12-bit samples.
 * It is NOT an identified or cycle-accurate sensor. Configuration bytes retain
 * only the ranges written by this firmware path. One stationary raw vector
 * (0,0,1024) is supplied; no sample clock, data-ready GPIO or self-test modeled.
 */
bool orientation_config_byte(unsigned reg)
{
    return reg == 0x0e || reg == 0x0f || reg == 0x11 || reg == 0x15 ||
           reg == 0x17 || reg == 0x18 || (reg >= 0x1d && reg <= 0x20) ||
           (reg >= 0x23 && reg <= 0x31);
}


bool orientation_transfer(NikonZ9State *s, unsigned ch)
{
    uint32_t *r = s->i2c[ch];
    /* Native 40c16c74 sets bit5 for every master transaction, including
     * RX. With actual payload queued this must perform the transfer and
     * produce COMP: 40c16cf8 explicitly masks SLV_RDY (IER=2e7).
     * Address-only monitoring is retained as a separate diagnostic case.
     */
    if ((r[0] & 0x21) == 0x20 && !s->i2c_tx_count[ch]) {
        s->i2c_monitor[ch] = true;
        s->orientation_monitors++;
        r[4] |= 0x10; /* addressed peer ACK observed by native monitor ISR */
        return true;
    }
    if (r[0] & 1) {
        unsigned n = r[5], start = s->orientation_pointer;
        if (!n || n > 16 || start + n > sizeof(s->orientation_regs) ||
            s->i2c_rx_count[ch]) {
            return false;
        }
        for (unsigned i = start; i < start + n; i++) {
            if (i > 6 && !(s->orientation_written & (UINT64_C(1) << i))) {
                return false;
            }
        }
        for (unsigned i = 0; i < n; i++) {
            unsigned reg = start + i;
            s->i2c_rx[ch][i] = reg ? s->orientation_regs[reg] :
                                      ((s->orientation_regs[0x2a] & 1) ? 8 : 0);
        }
        s->i2c_rx_count[ch] = n;
        s->i2c_rx_head[ch] = 0;
        s->orientation_pointer += n;
        s->orientation_reads++;
        r[5] = 0; /* all requested bytes reached provisioned RX FIFO */
    } else {
        unsigned n = s->i2c_tx_count[ch];
        if (!n) {
            return false;
        }
        unsigned start = s->i2c_tx[ch][0];
        if (start >= sizeof(s->orientation_regs) || start + n - 1 > sizeof(s->orientation_regs)) {
            return false;
        }
        for (unsigned i = 1; i < n; i++) {
            if (!orientation_config_byte(start + i - 1)) {
                return false;
            }
        }
        for (unsigned i = 1; i < n; i++) {
            unsigned reg = start + i - 1;
            s->orientation_regs[reg] = s->i2c_tx[ch][i];
            s->orientation_written |= UINT64_C(1) << reg;
        }
        s->orientation_pointer = start + n - 1;
        s->orientation_writes++;
        s->i2c_tx_count[ch] = 0;
    }
    r[4] |= 1; /* complete this bounded FIFO transaction only */
    return true;
}
