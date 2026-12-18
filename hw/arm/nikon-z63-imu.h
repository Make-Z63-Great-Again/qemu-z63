/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_Z63_IMU_PUBLIC_H
#define HW_ARM_NIKON_Z63_IMU_PUBLIC_H

/*
 * Nikon Z 6III -- the posture sensor on I2C bank 3, and the bus's router.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The posture service (task POSTSERV, 0x40c8945c) reads the body's
 * orientation. Its constructor (sub_40C8A214) takes bus handle 7 -- bank 3,
 * 0x00030080 -- and sets 0xa02f84e1c = 1, which selects the second of the
 * two sensors the code supports: slave 0x68, read as "write 0x1f, repeated
 * START, read six bytes" (sub_40C8ACA4), three 16-bit axes scaled by
 * 1/16384 g. The other branch, slave 0x1d with 1/1024 g, is the
 * MMA8452Q path ../n-research/z8-qemu modelled on the Z 8, where a strap
 * GPIO chose between them; this image hard-codes the 0x68 one. Before
 * sampling, the task writes its configuration one register at a time
 * through sub_40C8C798 (bank select 0x76, then 0x7c, 0x7a, 0x13, 0x11,
 * 0x4c, 3, 4, 5, 0x51..0x53, 0x50, 0x4e), and it only needs each write
 * ACKed. Those addresses and the 0x1f data block are an InvenSense
 * ICM-426xx's bank-0 map, so that is what this answers to. The values come
 * from SNOR adjustment record 0x16 ("ACCEL", pointer 0xa02f850d8): soft
 * reset (0x11 = 1), INTF_CONFIG0 0x4c = 0x22 (sensor data little-endian,
 * FIFO count big-endian -- sub_40C8ACA4 copies the six bytes without a
 * swap on this branch), ACCEL_CONFIG0 0x50 = 0x66 then 0x6b (+/-2 g) and
 * PWR_MGMT0 0x4e = 0x23: accelerometer low-noise, gyroscope OFF. The stock
 * firmware never powers the gyroscope or touches the FIFO.
 *
 * What is modelled -- a declared, compatible subset, not the body's part:
 * a 128-byte register file per bank (0x76 selects among eight), writes
 * stored with a pointer that auto-increments, reads returning the file,
 * soft reset (0x11 bit 0) restoring the bank-0 reset values this model
 * uses, and the data block filled at each read from the inputs:
 *   - accelerometer 0x1f..0x24 from a milligravity input (-machine
 *     imu-mg=x:y:z; default a body at rest, 1 g along Z), scaled by
 *     ACCEL_CONFIG0's full scale;
 *   - gyroscope 0x25..0x2a from an angular-rate input (-machine
 *     imu-dps=x:y:z in millidegrees per second, or "sine", the default: a
 *     declared synthetic motion, x 20 deg/s at 1.3 Hz, y 12 deg/s at
 *     0.7 Hz, z 6 deg/s at 2.9 Hz plus 0.5 deg/s), scaled by
 *     GYRO_CONFIG0's full scale, and -32768 while PWR_MGMT0 has the gyro
 *     off or for the first 30 ms after it is switched on;
 *   - temperature 0x1d..0x1e, 25 C.
 * Byte order follows INTF_CONFIG0: bit 4 for sensor data (registers and
 * FIFO), bit 5 for the FIFO count; reset value 0x30, both big-endian.
 *
 * The FIFO (2048 bytes) is filled at the faster enabled sensor's ODR
 * (GYRO_CONFIG0 / ACCEL_CONFIG0 bits 3:0) in the sensor's own time base,
 * which runs -machine imu-clock-ppm= parts per million fast against the
 * virtual clock (default 0) -- a real part's ODR is off by up to about a
 * percent. FIFO_CONFIG 0x16 bits 7:6 pick bypass / stream (oldest packets
 * dropped, INT_STATUS 0x2d bit 1 raised) / stop-on-full; FIFO_CONFIG1 0x5f
 * bits 0/1 put accel / gyro in: packet 1 (accel+temp, 8 bytes, header
 * 0x40), packet 2 (gyro+temp, 8 bytes, 0x20) or packet 3 (accel, gyro,
 * temp, 16-bit ODR timestamp in TMST_CONFIG 0x54 bit 3's unit, 16 bytes,
 * 0x68). FIFO_COUNTH/L 0x2e/0x2f (bytes, or packets with INTF_CONFIG0
 * bit 6) are latched when a read starts there; a read of FIFO_DATA 0x30
 * pops a byte and does not advance the pointer, 0xff when empty;
 * SIGNAL_PATH_RESET 0x4b bit 1 flushes. Packets are made lazily, at each
 * transfer, for the ODR ticks that have passed. No interrupt pins,
 * watermark, high-resolution packets, FSYNC, filters or self-test.
 * WHO_AM_I (0x75) answers 0x47, the ICM-42688-P value, which the stock
 * firmware never reads.
 *
 * Every other bank/address NACKs, as an empty bus does, and is named once.
 */

#ifndef HW_ARM_NIKON_Z63_IMU_H
#define HW_ARM_NIKON_Z63_IMU_H

#include <math.h>
#include "qemu/timer.h"

#define Z63_IMU_BANK      3
#define Z63_IMU_ADDRESS   0x68
#define Z63_IMU_FIFO      2048
#define Z63_IMU_GYRO_START_NS (30 * 1000 * 1000)

/* Bank-0 registers this model gives a meaning to. */
#define Z63_IMU_DEVICE_CONFIG   0x11
#define Z63_IMU_FIFO_CONFIG     0x16
#define Z63_IMU_TEMP_DATA1      0x1d
#define Z63_IMU_ACCEL_DATA_X1   0x1f
#define Z63_IMU_GYRO_DATA_X1    0x25
#define Z63_IMU_INT_STATUS      0x2d
#define Z63_IMU_FIFO_COUNTH     0x2e
#define Z63_IMU_FIFO_COUNTL     0x2f
#define Z63_IMU_FIFO_DATA       0x30
#define Z63_IMU_SIGNAL_PATH_RESET 0x4b
#define Z63_IMU_INTF_CONFIG0    0x4c
#define Z63_IMU_PWR_MGMT0       0x4e
#define Z63_IMU_GYRO_CONFIG0    0x4f
#define Z63_IMU_ACCEL_CONFIG0   0x50
#define Z63_IMU_TMST_CONFIG     0x54
#define Z63_IMU_FIFO_CONFIG1    0x5f
#define Z63_IMU_WHO_AM_I        0x75

typedef struct Z63Imu {
    uint8_t regs[8][128];
    unsigned bank_sel;
    uint8_t pointer;
    bool selected, receive, pointer_set;
    int32_t mg[3];
    bool mg_set;                    /* -machine imu-mg= given */
    int32_t mdps[3];                /* imu-dps constant input */
    bool mdps_set;                  /* false: the synthetic motion */
    int32_t clock_ppm;              /* sensor time base vs virtual clock */
    uint64_t writes, reads;
    uint8_t nack_reported[Z63_I2C_BANKS][128 / 8];
    /* FIFO */
    uint8_t fifo[Z63_IMU_FIFO];
    unsigned fifo_head, fifo_len;
    unsigned head_left;             /* unread bytes of a packet begun */
    uint32_t fifo_key;              /* configuration the schedule is for */
    int64_t next_ns;                /* next ODR tick, virtual ns; 0 none */
    int64_t gyro_on_ns;             /* when PWR_MGMT0 last switched it on */
    uint64_t fifo_packets, fifo_dropped;
} Z63Imu;

int64_t z63_imu_now(void);

/* ODR code (bits 3:0 of GYRO/ACCEL_CONFIG0) -> period in ns, 0 if none. */
int64_t z63_imu_odr_ns(unsigned code);

bool z63_imu_big(Z63Imu *m);

void z63_imu_put16(Z63Imu *m, uint8_t *p, int16_t v);

int16_t z63_imu_clamp(int64_t v);

bool z63_imu_gyro_on(Z63Imu *m);

/* The inputs at virtual time t_ns, as raw counts. */
void z63_imu_sample(Z63Imu *m, int64_t t_ns, int16_t accel[3],
                           int16_t gyro[3]);

void z63_imu_fill(Z63Imu *m);

void z63_imu_fifo_flush(Z63Imu *m);

unsigned z63_imu_packet_bytes(uint8_t header);

void z63_imu_fifo_push(Z63Imu *m, const uint8_t *p, unsigned n);

/* What the FIFO is filling with: 0 when nothing goes in. */
uint32_t z63_imu_fifo_key(Z63Imu *m);

void z63_imu_make_packet(Z63Imu *m, int64_t t_ns);

/* Fill the FIFO up to now: one packet per ODR tick since the last call. */
void z63_imu_advance(Z63Imu *m);

void z63_imu_latch_count(Z63Imu *m);

/* The bank-0 reset values the model gives a meaning to. */
void z63_imu_reset_bank0(Z63Imu *m);

bool z63_imu_start(void *opaque, unsigned bank, uint16_t address,
                          bool receive, bool repeated);

bool z63_imu_write(void *opaque, unsigned bank, uint8_t byte);

bool z63_imu_read(void *opaque, unsigned bank, uint8_t *byte);

void z63_imu_stop(void *opaque, unsigned bank);

/* "x:y:z" -> v[3]; false with errp set when it is not three numbers in
 * [lo, hi]. */
bool z63_imu_parse3(const char *text, int64_t lo, int64_t hi,
                           const char *what, int32_t out[3], Error **errp);

/* "x:y:z" in milligravity. */
bool z63_imu_set_mg(Z63Imu *m, const char *text, Error **errp);

/* "x:y:z" in millidegrees per second, or "sine" for the synthetic motion. */
bool z63_imu_set_dps(Z63Imu *m, const char *text, Error **errp);

static const Z63I2cEndpoint z63_imu_endpoint = {
    .start = z63_imu_start,
    .write = z63_imu_write,
    .read = z63_imu_read,
    .stop = z63_imu_stop,
};

void z63_imu_init(Z63Imu *m);

#endif /* HW_ARM_NIKON_Z63_IMU_H */

#endif /* HW_ARM_NIKON_Z63_IMU_PUBLIC_H */
