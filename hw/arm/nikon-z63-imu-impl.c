// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"

int64_t z63_imu_now(void)
{
    return qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
}

int64_t z63_imu_odr_ns(unsigned code)
{
    static const int64_t ns[16] = {
        0, 31250, 62500, 125000, 250000, 500000, 1000000, 5000000,
        10000000, 20000000, 40000000, 80000000, 160000000, 320000000,
        640000000, 2000000,
    };
    return ns[code & 15];
}

bool z63_imu_big(Z63Imu *m)
{
    return m->regs[0][Z63_IMU_INTF_CONFIG0] & 0x10;
}

void z63_imu_put16(Z63Imu *m, uint8_t *p, int16_t v)
{
    if (z63_imu_big(m)) {
        p[0] = (uint16_t)v >> 8;
        p[1] = (uint16_t)v;
    } else {
        p[0] = (uint16_t)v;
        p[1] = (uint16_t)v >> 8;
    }
}

int16_t z63_imu_clamp(int64_t v)
{
    return v > INT16_MAX ? INT16_MAX : v < -INT16_MAX ? -INT16_MAX : v;
}

bool z63_imu_gyro_on(Z63Imu *m)
{
    return ((m->regs[0][Z63_IMU_PWR_MGMT0] >> 2) & 3) == 3;
}

void z63_imu_sample(Z63Imu *m, int64_t t_ns, int16_t accel[3],
                           int16_t gyro[3])
{
    unsigned afs = m->regs[0][Z63_IMU_ACCEL_CONFIG0] >> 5;   /* 16 g >> n */
    unsigned gfs = m->regs[0][Z63_IMU_GYRO_CONFIG0] >> 5;    /* 2000 >> n */
    double t = t_ns / 1e9;

    for (unsigned i = 0; i < 3; i++) {
        /* 32768 / (16 >> afs) counts per g */
        accel[i] = z63_imu_clamp((int64_t)m->mg[i] * (2048 << (afs & 3)) /
                                 1000);
    }
    if (!z63_imu_gyro_on(m) || t_ns - m->gyro_on_ns < Z63_IMU_GYRO_START_NS) {
        gyro[0] = gyro[1] = gyro[2] = INT16_MIN;
        return;
    }
    double dps[3];
    if (m->mdps_set) {
        for (unsigned i = 0; i < 3; i++) {
            dps[i] = m->mdps[i] / 1000.0;
        }
    } else {
        dps[0] = 20.0 * sin(2 * M_PI * 1.3 * t);
        dps[1] = 12.0 * sin(2 * M_PI * 0.7 * t + 1.0);
        dps[2] = 6.0 * sin(2 * M_PI * 2.9 * t + 2.0) + 0.5;
    }
    /* 32768 / (2000 >> gfs) counts per deg/s */
    double per_dps = 32768.0 / (2000.0 / (1 << gfs));
    for (unsigned i = 0; i < 3; i++) {
        gyro[i] = z63_imu_clamp(llround(dps[i] * per_dps));
    }
}

void z63_imu_fill(Z63Imu *m)
{
    int16_t accel[3], gyro[3];

    z63_imu_sample(m, z63_imu_now(), accel, gyro);
    z63_imu_put16(m, &m->regs[0][Z63_IMU_TEMP_DATA1], 0);   /* 25 C */
    for (unsigned i = 0; i < 3; i++) {
        z63_imu_put16(m, &m->regs[0][Z63_IMU_ACCEL_DATA_X1 + 2 * i], accel[i]);
        z63_imu_put16(m, &m->regs[0][Z63_IMU_GYRO_DATA_X1 + 2 * i], gyro[i]);
    }
}

void z63_imu_fifo_flush(Z63Imu *m)
{
    m->fifo_head = m->fifo_len = m->head_left = 0;
}

unsigned z63_imu_packet_bytes(uint8_t header)
{
    return (header & 0x60) == 0x60 ? 16 : 8;
}

void z63_imu_fifo_push(Z63Imu *m, const uint8_t *p, unsigned n)
{
    unsigned mode = m->regs[0][Z63_IMU_FIFO_CONFIG] >> 6;

    while (m->fifo_len + n > Z63_IMU_FIFO) {
        if (mode != 1) {                /* stop-on-full: the new one is lost */
            m->fifo_dropped++;
            m->regs[0][Z63_IMU_INT_STATUS] |= 0x02;
            return;
        }
        /* the oldest packet, or what is left of one being read */
        unsigned old = m->head_left ? m->head_left
                                    : z63_imu_packet_bytes(m->fifo[m->fifo_head]);
        old = MIN(old, m->fifo_len);
        m->head_left = 0;
        m->fifo_head = (m->fifo_head + old) % Z63_IMU_FIFO;
        m->fifo_len -= old;
        m->fifo_dropped++;
        m->regs[0][Z63_IMU_INT_STATUS] |= 0x02;
    }
    for (unsigned i = 0; i < n; i++) {
        m->fifo[(m->fifo_head + m->fifo_len + i) % Z63_IMU_FIFO] = p[i];
    }
    m->fifo_len += n;
    m->fifo_packets++;
}

uint32_t z63_imu_fifo_key(Z63Imu *m)
{
    uint8_t *r = m->regs[0];
    unsigned mode = r[Z63_IMU_FIFO_CONFIG] >> 6;
    unsigned what = r[Z63_IMU_FIFO_CONFIG1] & 3;
    bool accel = (what & 1) && (r[Z63_IMU_PWR_MGMT0] & 3) >= 2;
    bool gyro = (what & 2) && z63_imu_gyro_on(m);

    if (mode == 0 || (!accel && !gyro)) {
        return 0;
    }
    return 1u | what << 1 | (uint32_t)r[Z63_IMU_GYRO_CONFIG0] << 8 |
           (uint32_t)r[Z63_IMU_ACCEL_CONFIG0] << 16 |
           (uint32_t)(r[Z63_IMU_PWR_MGMT0] & 0xf) << 24;
}

void z63_imu_make_packet(Z63Imu *m, int64_t t_ns)
{
    uint8_t *r = m->regs[0];
    unsigned what = r[Z63_IMU_FIFO_CONFIG1] & 3;
    int16_t accel[3], gyro[3];
    uint8_t p[16];
    unsigned n;

    z63_imu_sample(m, t_ns, accel, gyro);
    if (what == 3) {
        /* the sensor's own clock, in TMST_CONFIG's unit */
        int64_t sensor_ns = t_ns + t_ns / 1000000 * m->clock_ppm;
        uint64_t us = sensor_ns / 1000;
        uint16_t ts = (r[Z63_IMU_TMST_CONFIG] & 0x08) ? us / 16 : us;

        p[0] = 0x68;
        for (unsigned i = 0; i < 3; i++) {
            z63_imu_put16(m, &p[1 + 2 * i], accel[i]);
            z63_imu_put16(m, &p[7 + 2 * i], gyro[i]);
        }
        p[13] = 0;                                  /* 25 C */
        z63_imu_put16(m, &p[14], (int16_t)ts);
        n = 16;
    } else {
        const int16_t *v = what == 1 ? accel : gyro;

        p[0] = what == 1 ? 0x40 : 0x20;
        for (unsigned i = 0; i < 3; i++) {
            z63_imu_put16(m, &p[1 + 2 * i], v[i]);
        }
        p[7] = 0;
        n = 8;
    }
    z63_imu_fifo_push(m, p, n);
}

void z63_imu_advance(Z63Imu *m)
{
    uint32_t key = z63_imu_fifo_key(m);
    int64_t now = z63_imu_now();
    uint8_t *r = m->regs[0];

    if (key != m->fifo_key) {
        m->fifo_key = key;
        m->next_ns = 0;
    }
    if (!key) {
        return;
    }
    int64_t gyro_ns = (r[Z63_IMU_FIFO_CONFIG1] & 2) && z63_imu_gyro_on(m)
                      ? z63_imu_odr_ns(r[Z63_IMU_GYRO_CONFIG0]) : 0;
    int64_t accel_ns = (r[Z63_IMU_FIFO_CONFIG1] & 1) &&
                       (r[Z63_IMU_PWR_MGMT0] & 3) >= 2
                       ? z63_imu_odr_ns(r[Z63_IMU_ACCEL_CONFIG0]) : 0;
    int64_t period = gyro_ns && accel_ns ? MIN(gyro_ns, accel_ns)
                                         : gyro_ns ? gyro_ns : accel_ns;
    if (!period) {
        return;
    }
    /* a fast sensor clock means a short period on the virtual clock */
    period = period * 1000000 / (1000000 + m->clock_ppm);
    if (!m->next_ns) {
        m->next_ns = now + period;
        return;
    }
    /* nothing older than a FIFO's worth can still be in it */
    int64_t keep = (int64_t)(Z63_IMU_FIFO / 8 + 2) * period;
    if (now - m->next_ns > keep) {
        int64_t skip = (now - m->next_ns - keep) / period + 1;

        m->fifo_dropped += skip;
        m->next_ns += skip * period;
        if (r[Z63_IMU_FIFO_CONFIG] >> 6 == 1) {
            r[Z63_IMU_INT_STATUS] |= 0x02;
        }
    }
    while (m->next_ns <= now) {
        z63_imu_make_packet(m, m->next_ns);
        m->next_ns += period;
    }
}

void z63_imu_latch_count(Z63Imu *m)
{
    uint8_t *r = m->regs[0];
    unsigned count = m->fifo_len;

    if (r[Z63_IMU_INTF_CONFIG0] & 0x40) {               /* in packets */
        unsigned size = (r[Z63_IMU_FIFO_CONFIG1] & 3) == 3 ? 16 : 8;
        count /= size;
    }
    if (r[Z63_IMU_INTF_CONFIG0] & 0x20) {
        r[Z63_IMU_FIFO_COUNTH] = count >> 8;
        r[Z63_IMU_FIFO_COUNTL] = count;
    } else {
        r[Z63_IMU_FIFO_COUNTH] = count;
        r[Z63_IMU_FIFO_COUNTL] = count >> 8;
    }
}

void z63_imu_reset_bank0(Z63Imu *m)
{
    uint8_t *r = m->regs[0];

    r[Z63_IMU_FIFO_CONFIG] = 0x00;
    r[Z63_IMU_INT_STATUS] = 0x10;           /* RESET_DONE */
    r[Z63_IMU_INTF_CONFIG0] = 0x30;
    r[Z63_IMU_PWR_MGMT0] = 0x00;
    r[Z63_IMU_GYRO_CONFIG0] = 0x06;
    r[Z63_IMU_ACCEL_CONFIG0] = 0x06;
    r[Z63_IMU_TMST_CONFIG] = 0x23;
    r[Z63_IMU_FIFO_CONFIG1] = 0x00;
    r[Z63_IMU_WHO_AM_I] = 0x47;
    z63_imu_fifo_flush(m);
    m->fifo_key = 0;
    m->next_ns = 0;
}

bool z63_imu_start(void *opaque, unsigned bank, uint16_t address,
                          bool receive, bool repeated)
{
    Z63Imu *m = opaque;

    if (bank != Z63_IMU_BANK || address != Z63_IMU_ADDRESS) {
        if (address < 128 &&
            !(m->nack_reported[bank][address / 8] & (1u << (address % 8)))) {
            m->nack_reported[bank][address / 8] |= 1u << (address % 8);
            error_report("Z63_I2C: bank %u, address 0x%02x: no device -- "
                         "NACK (see nikon-z63-imu.h)", bank, address);
        }
        return false;
    }
    m->selected = true;
    m->receive = receive;
    z63_imu_advance(m);
    if (!receive) {
        m->pointer_set = false;
    }
    if (receive) {
        z63_imu_fill(m);
        if (m->bank_sel == 0 && (m->pointer == Z63_IMU_FIFO_COUNTH ||
                                 m->pointer == Z63_IMU_FIFO_COUNTL)) {
            z63_imu_latch_count(m);
        }
    }
    return true;
}

bool z63_imu_write(void *opaque, unsigned bank, uint8_t byte)
{
    Z63Imu *m = opaque;

    if (!m->selected) {
        return false;
    }
    if (!m->pointer_set) {
        m->pointer = byte & 0x7f;
        m->pointer_set = true;
        return true;
    }
    if (m->pointer == 0x76) {
        m->bank_sel = byte & 7;
    }
    unsigned b = m->pointer == 0x76 ? 0 : m->bank_sel;
    bool gyro_was = z63_imu_gyro_on(m);

    m->regs[b][m->pointer] = byte;
    if (b == 0) {
        switch (m->pointer) {
        case Z63_IMU_DEVICE_CONFIG:
            if (byte & 1) {
                z63_imu_reset_bank0(m);
                m->regs[0][Z63_IMU_DEVICE_CONFIG] = 0;
            }
            break;
        case Z63_IMU_SIGNAL_PATH_RESET:
            if (byte & 0x02) {
                z63_imu_fifo_flush(m);
            }
            m->regs[0][Z63_IMU_SIGNAL_PATH_RESET] = 0;  /* self-clearing */
            break;
        case Z63_IMU_FIFO_CONFIG:
            if ((byte >> 6) == 0) {
                z63_imu_fifo_flush(m);              /* bypass: no FIFO */
            }
            break;
        case Z63_IMU_PWR_MGMT0:
            if (!gyro_was && z63_imu_gyro_on(m)) {
                m->gyro_on_ns = z63_imu_now();
            }
            break;
        }
    }
    m->pointer = (m->pointer + 1) & 0x7f;
    m->writes++;
    return true;
}

bool z63_imu_read(void *opaque, unsigned bank, uint8_t *byte)
{
    Z63Imu *m = opaque;

    if (!m->selected) {
        return false;
    }
    if (m->bank_sel == 0 && m->pointer == Z63_IMU_FIFO_DATA) {
        if (m->fifo_len) {
            if (!m->head_left) {
                m->head_left = z63_imu_packet_bytes(m->fifo[m->fifo_head]);
            }
            *byte = m->fifo[m->fifo_head];
            m->fifo_head = (m->fifo_head + 1) % Z63_IMU_FIFO;
            m->fifo_len--;
            m->head_left--;
        } else {
            *byte = 0xff;
        }
        m->reads++;
        return true;                        /* FIFO_DATA does not advance */
    }
    *byte = m->regs[m->bank_sel][m->pointer];
    if (m->bank_sel == 0 && m->pointer == Z63_IMU_INT_STATUS) {
        m->regs[0][Z63_IMU_INT_STATUS] = 0;         /* clear on read */
    }
    m->pointer = (m->pointer + 1) & 0x7f;
    m->reads++;
    return true;
}

void z63_imu_stop(void *opaque, unsigned bank)
{
    Z63Imu *m = opaque;

    m->selected = false;
}

bool z63_imu_parse3(const char *text, int64_t lo, int64_t hi,
                           const char *what, int32_t out[3], Error **errp)
{
    g_auto(GStrv) parts = g_strsplit_set(text ? text : "", ":,", -1);
    int64_t v[3];

    if (g_strv_length(parts) != 3) {
        error_setg(errp, "%s wants x:y:z", what);
        return false;
    }
    for (unsigned i = 0; i < 3; i++) {
        if (qemu_strtoi64(parts[i], NULL, 0, &v[i]) || v[i] < lo || v[i] > hi) {
            error_setg(errp, "%s: '%s' is not a value in %" PRId64 "..%" PRId64,
                       what, parts[i], lo, hi);
            return false;
        }
    }
    for (unsigned i = 0; i < 3; i++) {
        out[i] = v[i];
    }
    return true;
}

bool z63_imu_set_mg(Z63Imu *m, const char *text, Error **errp)
{
    if (!z63_imu_parse3(text, -16000, 16000, "imu-mg", m->mg, errp)) {
        return false;
    }
    m->mg_set = true;
    z63_imu_fill(m);
    return true;
}

bool z63_imu_set_dps(Z63Imu *m, const char *text, Error **errp)
{
    if (text && !strcmp(text, "sine")) {
        m->mdps_set = false;
        return true;
    }
    if (!z63_imu_parse3(text, -2000000, 2000000, "imu-dps", m->mdps, errp)) {
        return false;
    }
    m->mdps_set = true;
    return true;
}

void z63_imu_init(Z63Imu *m)
{
    z63_imu_reset_bank0(m);
    m->regs[0][Z63_IMU_INT_STATUS] = 0;
    if (!m->mg_set) {
        m->mg[2] = 1000;
    }
    z63_imu_fill(m);
}
