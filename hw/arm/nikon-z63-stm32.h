/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_Z63_STM32_PUBLIC_H
#define HW_ARM_NIKON_Z63_STM32_PUBLIC_H

/*
 * Nikon Z 6III -- the body MCU, an STM32F469, running its own firmware.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The camera's external MCU (power, keys, battery, lens contacts, the
 * shoulder display, RTC -- see the object names in its image: PowMgCyc,
 * SwMngCyc, BatCmFlg, LnMngSem, DspTopPA, RtcMgEvF, ...) ships in the
 * firmware package as <mcu-image.bi>: a plain Cortex-M image, a 64 KiB
 * boot loader at 0x08000000 and the application at 0x08020000, vector
 * tables in the clear. Instead of answering the main CPU's frames from a
 * model of what the MCU would say (nikon-z63-mcu.h), this runs that image:
 * what it says is then its own.
 *
 * What has to be modelled is the chip, not the behaviour: a Cortex-M4 with
 * the STM32F469's memories and the peripherals the image uses, in an
 * address space of its own (the A53 cluster's map overlaps it everywhere).
 * The peripheral bases the image's literal pools name -- RCC 0x40023800,
 * FLASH 0x40023c00, GPIO 0x40020000 + 0x400 n, EXTI 0x40013c00, PWR
 * 0x40007000, RTC 0x40002800, TIM1/TIM8, USART1/6, SYSCFG, ADC1, DBGMCU --
 * are the F4 family's; the part is an STM32F469 (2 MiB flash, 320 KiB SRAM
 * plus 64 KiB CCM, over-drive for 180 MHz).
 *
 * Same discipline as the rest of the board: every register here is one the
 * reference manual (RM0386) defines and the image was seen to touch, and
 * any other access in the MCU's space stops the machine with the M4's PC.
 * (0x40013000 was once read as only an anchor for SYSCFG at [base + 0x808].
 * Both are real and both are in the image: 0x0804b8de does use the +0x808
 * form for SYSCFG_EXTICR1, and the trap that stops the image is at offset
 * 0, where it clears bit 6 -- CR1.SPE. See the SPI1 block below.)
 *
 * QEMU's own STM32F4 peripherals (USART, EXTI, SYSCFG, TIM2-5) are
 * added when the image reaches them; the stock stm32f405 SoC is not used
 * because it maps into the global address space and answers its many
 * unimplemented blocks with silent zeros.
 *
 * Declared simplifications, each visible in the code below:
 *  - clocks: SYSCLK is a fixed 180 MHz whatever RCC is programmed to; an
 *    oscillator or PLL reports ready as soon as it is enabled, and the
 *    switch status follows the switch request;
 *  - power: the regulator, over-drive and backup regulator report ready as
 *    soon as they are requested;
 *  - flash: sector/mass erase and programming act on the loaded image at
 *    once (no busy time); nothing is written back to the host file, so
 *    every run starts from the package's image;
 *  - GPIO inputs read their pull-up/pull-down level until something drives
 *    them (nothing does yet).
 */

#ifndef HW_ARM_NIKON_Z63_STM32_H
#define HW_ARM_NIKON_Z63_STM32_H

#include "hw/arm/armv7m.h"
#include "hw/cpu/cluster.h"
#include "hw/qdev-clock.h"
#include "migration/vmstate.h"
#include "hw/timer/stm32f2xx_timer.h"
#include "hw/or-irq.h"
#include "hw/misc/stm32f4xx_exti.h"
#include "hw/char/stm32f2xx_usart.h"
#include "chardev/char.h"
#include "system/rtc.h"

#define Z63_STM32_FLASH_BASE    0x08000000ULL
#define Z63_STM32_FLASH_SIZE    (2 * MiB)
#define Z63_STM32_SRAM_BASE     0x20000000ULL
#define Z63_STM32_SRAM_SIZE     (320 * KiB)     /* SRAM1 160K + SRAM2 32K + SRAM3 128K */
#define Z63_STM32_CCM_BASE      0x10000000ULL
#define Z63_STM32_CCM_SIZE      (64 * KiB)
#define Z63_STM32_BKPSRAM_BASE  0x40024000ULL
#define Z63_STM32_BKPSRAM_SIZE  (4 * KiB)
#define Z63_STM32_SYSCLK_HZ     50000000ULL
#define Z63_STM32_NUM_IRQ       128             /* F4: up to 97 vectors past the core's */

#define Z63_STM32_RCC_BASE      0x40023800ULL
#define Z63_STM32_PWR_BASE      0x40007000ULL
#define Z63_STM32_FLASHIF_BASE  0x40023c00ULL
#define Z63_STM32_GPIO_BASE     0x40020000ULL
#define Z63_STM32_GPIO_PORTS    11              /* A..K */
#define Z63_STM32_SPI_N         6               /* SPI1..SPI6 */

typedef struct Z63Stm32 Z63Stm32;

typedef struct Z63Stm32Gpio {
    Z63Stm32 *mcu;
    unsigned port;
    MemoryRegion mr;
    uint32_t moder, otyper, ospeedr, pupdr, odr, lckr, afr[2];
    uint16_t driven, level;         /* inputs driven from outside */
    bool idr_named;
    unsigned odr_named;
    uint32_t idr_pcs[16];           /* readers named so far */
    unsigned idr_npcs;

} Z63Stm32Gpio;

/* One SPI instance. See the SPI block far below for what is and is not
 * modelled; this struct is up here only because Z63Stm32 embeds them. */
typedef struct Z63Stm32Spi {
    Z63Stm32 *mcu;
    unsigned inst;
    MemoryRegion mr;
    qemu_irq irq;
    uint32_t r[0x24 / 4];           /* CR1 CR2 SR DR CRCPR RXCRCR TXCRCR
                                     * I2SCFGR I2SPR (RM0386 28.5) */
    uint32_t seen;                  /* probe: one bit per register touched */
    uint32_t dr;                    /* last word handed back on a DR read */
    uint64_t words_out, words_in;   /* probe: DR writes / reads */
    unsigned enables;               /* CR1.SPE 0 -> 1, for the log */
    /* The peer on the other end of this bus, if one is wired up. A word
     * written to DR is handed to it and the word it returns is what the
     * next DR read sees -- which is what full duplex means. NULL is an
     * unconnected bus. See the board's mcu-spi-peer=. */
    uint16_t (*peer)(void *opaque, unsigned inst, uint16_t out);
    void *peer_opaque;
    /* A device that only listens -- no MISO -- if the board wired one:
     * every word shifted out is handed to it, and with CR2.TXDMAEN the
     * SPI fetches those words from the DMA itself, at its own bit rate
     * (z63_stm32_spi_tx_dma). The top LCD on SPI2 is one. */
    void (*sink)(void *opaque, unsigned inst, uint16_t out);
    void *sink_opaque;
    QEMUTimer *tx_timer;            /* the DMA words still on the wire */
    uint32_t tx_owed;               /* ... and how many */
} Z63Stm32Spi;

struct Z63Stm32 {
    MemoryRegion mem;               /* the MCU's own 4 GiB space */
    MemoryRegion flash, flash_alias, sram, ccm, bkpsram;
    MemoryRegion rcc_mr, pwr_mr, flashif_mr, trap;
    qemu_irq flash_irq;
    /* The M4 is a cluster of its own (cluster-id 1), as zynqmp does for its
     * R5s: QEMU's gdbstub then shows it as a second inferior (process 2)
     * beside the A53s, so it can be stopped, stepped and walked by itself,
     * and TCG never shares a translation between the two. */
    CPUClusterState cluster;
    ARMv7MState armv7m;
    Clock *sysclk, *refclk;
    QEMUTimer *dbg_timer;           /* TEMPORARY PROBE (remove) */
    MemoryRegion aircr_mr;          /* 4-byte window on SCB->AIRCR */
    MemoryRegion *scb_mr;           /* the region behind it */
    hwaddr scb_off;
    QEMUBH *mcu_reset_bh;           /* SYSRESETREQ -> MCU-only */
    bool dbg_pins;                  /* TEMPORARY PROBE (remove) */

    /* Whatever the board wired to a DMA stream: called when one is armed,
     * and by z63_stm32_dma_kick(). The chip knows nothing about it. */
    void (*link_kick)(void *opaque);
    void *link_kick_opaque;

    /* Also the board's: called when an output pin's level changes, which is
     * an edge on whatever the other chip wired to it. The chip does not
     * know what that is either. */
    void (*pin_out)(void *opaque, unsigned port, unsigned pin, bool level);
    void *pin_out_opaque;

    uint32_t rcc[0x98 / 4];
    uint32_t pwr_cr, pwr_csr;
    uint32_t flash_acr, flash_cr, flash_sr, flash_optcr, flash_optcr1;
    unsigned flash_key;
    bool flash_ignored_named;           /* the not-programming-mode write */

    Z63Stm32Gpio gpio[Z63_STM32_GPIO_PORTS];
    STM32F2XXTimerState tim[4];         /* TIM2..TIM5, QEMU's model */
    STM32F2XXTimerState tim_more[10];   /* TIM1, 8, 9-14, 6, 7 */
    OrIRQState tim_or[2];               /* vectors 25 and 44 are shared */
    STM32F2XXUsartState usart[6];       /* USART1-3, UART4-5, USART6 */
    STM32F4xxExtiState exti;            /* QEMU's model, lines 0..15 */
    struct {                            /* z63_stm32_shutter_tick */
        QEMUTimer *timer;
        uint8_t pos;                    /* 0..3, the table at 0x8058670 */
        int8_t dir;                     /* +1 forward, -1 reverse, 0 */
        int64_t driven_ns;              /* drive since the last step */
        uint64_t steps;
        unsigned named;
    } shutter;
    MemoryRegion syscfg_mr;
    uint32_t syscfg[0x30 / 4];          /* MEMRMP PMC EXTICR1-4 .. CMPCR, +0x24.. */
    Z63Stm32Spi spi[Z63_STM32_SPI_N];

    struct Z63Stm32I2cDev {
        uint8_t bus, addr;              /* bus 0..2 = I2C1..3, 3 = FMPI2C1 */
        uint8_t regs[256], ptr;
        bool ptr_set;
        uint64_t writes, reads;
        /* The two button expanders (below z63_stm32_i2c_dev_at): input
         * levels, 1 = released; logged, the last levels reported. */
        bool expander;
        uint32_t inputs, logged;
        /* The clock chip at I2C1 0x32 (below z63_stm32_i2c_dev_at). */
        bool clock;
        int64_t clock_base_s;           /* seconds since 2000 at epoch */
        int64_t clock_epoch_ns;
    } i2c_dev[5];

    struct Z63Stm32I2c {
        Z63Stm32 *mcu;
        unsigned bus;
        struct Z63Stm32I2cDev *dev;
        bool last_sent;                 /* the NACKed byte has come */
        uint8_t sh;                     /* the shift register's byte */
        bool sh_full;
        MemoryRegion mr;
        qemu_irq ev_irq, er_irq;
        uint32_t cr1, cr2, oar1, oar2, ccr, trise, fltr;
        uint32_t sr1, sr2;
        uint8_t dr, addr;
        bool sb_seen, addr_seen, selected, reading;
        uint8_t nack_named[128 / 8];
    } i2c[3];

    struct {
        MemoryRegion mr;
        qemu_irq ev_irq, er_irq;
        uint32_t cr1, cr2, oar1, oar2, timingr, timeoutr, isr;
        struct Z63Stm32I2cDev *dev;
        unsigned left;
        uint8_t rxdr;
        uint8_t nack_named[128 / 8];
    } fmpi2c;

    struct Z63Stm32Dma {
        Z63Stm32 *mcu;
        unsigned ctrl;
        MemoryRegion mr;
        uint32_t isr[2];                /* LISR, HISR */
        struct {
            uint32_t cr, ndtr, par, m0ar, m1ar, fcr;
            uint32_t cur_m, cur_p, ndtr_init;   /* latched at enable */
            qemu_irq irq;
            bool named;
        } s[8];
    } dma[2];

    struct {
        MemoryRegion mr;
        qemu_irq irq;
        uint32_t r[3][0x50 / 4];        /* ADC1..3 register files */
        uint32_t ccr;
        uint16_t input[3][19];          /* declared channel levels */
        bool dma_named;
    } adc;

    MemoryRegion rtc_mr;
    uint32_t rtc[0xa0 / 4];
    int64_t rtc_base_s;             /* calendar seconds at rtc_epoch_ns */
    int64_t rtc_epoch_ns;
    unsigned rtc_wpr;               /* 0, 1 (0xca seen), 2 (unlocked) */
    bool rtc_named_timer;
    bool rtc_running;               /* mcu-rtc=: the calendar kept time */
    int64_t rtc_start_s;            /* ... and read this at power-on */
};

/* TIM2..5: general-purpose 32/16-bit timers, QEMU's stm32f2xx model.
 * Their kernel clock on this part: APB1 at 45 MHz, timers x2 = 90 MHz
 * (the image sets APB1 = HCLK / 4). The application reads TIM5 first
 * (pc 0x080522ca). */
static const hwaddr z63_stm32_tim_base[4] = {
    0x40000000, 0x40000400, 0x40000800, 0x40000c00,
};
static const int z63_stm32_tim_irq[4] = { 28, 29, 30, 50 };
#define Z63_STM32_TIM_HZ 50000000

/* The other timers, QEMU's general-purpose model for each (the advanced
 * TIM1/TIM8 extras -- RCR, BDTR, complementary outputs -- are not
 * modelled). APB2 timers run at 180 MHz, APB1 ones at 90 MHz. irq < 0
 * names a shared vector: -1 is 25 (TIM1_UP/TIM10), -2 is 44 (TIM8_UP/
 * TIM13). The application reads TIM11 at pc 0x080522ca. cc is TIM1's and
 * TIM8's separate capture/compare vector (27, 46): the SbCtl task's 5000-
 * tick transfer timeout is a TIM1 channel 2 match, which on the update
 * vector reached nobody. */
static const struct {
    const char *name;
    hwaddr base;
    int irq;
    uint64_t hz;
    int cc;
} z63_stm32_tim_more[10] = {
    { "tim1",  0x40010000, -1, 50000000, 27 },
    { "tim8",  0x40010400, -2, 50000000, 46 },
    { "tim9",  0x40014000, 24, 50000000 },
    { "tim10", 0x40014400, -1, 50000000 },
    { "tim11", 0x40014800, 26, 50000000 },
    { "tim12", 0x40001800, 43, 50000000 },
    { "tim13", 0x40001c00, -2, 50000000 },
    { "tim14", 0x40002000, 45, 50000000 },
    { "tim6",  0x40001000, 54, 50000000 },
    { "tim7",  0x40001400, 55, 50000000 },
};

/* DMA requests from a peripheral whose data register is at `par`: give it
 * the next item (memory to peripheral) or take one (peripheral to memory).
 * False when no enabled stream serves it. Defined with the DMA model. */
bool z63_stm32_dma_tx(Z63Stm32 *m, uint32_t par, uint32_t *value);
bool z63_stm32_dma_rx(Z63Stm32 *m, uint32_t par, uint32_t value);
void z63_stm32_dma_kick(Z63Stm32 *m);
uint32_t z63_stm32_dma_left(Z63Stm32 *m, uint32_t par, bool to_periph);

uint32_t z63_stm32_pc(void);

void z63_stm32_stop(const char *block, hwaddr addr, unsigned size,
                         bool write, uint64_t value);

/* ------------------------------------------------------------------ */
/* Everything the image was not seen to need.                          */
/* ------------------------------------------------------------------ */

uint64_t z63_stm32_trap_read(void *opaque, hwaddr addr, unsigned size);

void z63_stm32_trap_write(void *opaque, hwaddr addr, uint64_t value,
                               unsigned size);

static const MemoryRegionOps z63_stm32_trap_ops = {
    .read = z63_stm32_trap_read,
    .write = z63_stm32_trap_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4 },
};

/* ------------------------------------------------------------------ */
/* RCC (RM0386 section 6). Ready bits follow their enables.            */
/* ------------------------------------------------------------------ */

#define Z63_RCC_CR        0x00
#define Z63_RCC_CFGR      0x08
#define Z63_RCC_CIR       0x0c
#define Z63_RCC_BDCR      0x70
#define Z63_RCC_CSR       0x74

bool z63_stm32_rcc_valid(hwaddr off);

void z63_stm32_rcc_reset(Z63Stm32 *m);

uint64_t z63_stm32_rcc_read(void *opaque, hwaddr off, unsigned size);

void z63_stm32_rcc_write(void *opaque, hwaddr off, uint64_t value,
                              unsigned size);

static const MemoryRegionOps z63_stm32_rcc_ops = {
    .read = z63_stm32_rcc_read,
    .write = z63_stm32_rcc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4 },
};

/* ------------------------------------------------------------------ */
/* PWR (RM0386 section 5): regulator, over-drive, backup regulator.    */
/* ------------------------------------------------------------------ */

uint64_t z63_stm32_pwr_read(void *opaque, hwaddr off, unsigned size);

void z63_stm32_pwr_write(void *opaque, hwaddr off, uint64_t value,
                              unsigned size);

static const MemoryRegionOps z63_stm32_pwr_ops = {
    .read = z63_stm32_pwr_read,
    .write = z63_stm32_pwr_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4 },
};

/* ------------------------------------------------------------------ */
/* FLASH interface (RM0386 section 3.9): latency, caches, the lock.    */
/* ------------------------------------------------------------------ */

/* Sector n of a bank: 4 x 16K, 64K, 7 x 128K (RM0386 3.4); SNB bit 4
 * selects bank 2, 1 MiB up. */
void z63_stm32_flash_sector(unsigned snb, hwaddr *base, uint32_t *len);

void z63_stm32_flash_erase(Z63Stm32 *m, hwaddr base, uint32_t len);

void z63_stm32_flash_done(Z63Stm32 *m);

uint64_t z63_stm32_flashif_read(void *opaque, hwaddr off, unsigned size);

void z63_stm32_flashif_write(void *opaque, hwaddr off, uint64_t value,
                                  unsigned size);

static const MemoryRegionOps z63_stm32_flashif_ops = {
    .read = z63_stm32_flashif_read,
    .write = z63_stm32_flashif_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4 },
};

/* Writes to the flash array itself are programming: with CR.PG set and
 * the interface unlocked, bits go from 1 to 0 (new & old). Anything else
 * is a programming error on the part, and stops here. */
void z63_stm32_flash_write(void *opaque, hwaddr off, uint64_t value,
                                  unsigned size);

static const MemoryRegionOps z63_stm32_flash_ops = {
    .write = z63_stm32_flash_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4 },
};

/* ------------------------------------------------------------------ */
/* GPIO A..K (RM0386 section 8).                                       */
/* ------------------------------------------------------------------ */

uint16_t z63_stm32_gpio_idr(Z63Stm32Gpio *g);

/* Drive an input from outside (a switch, a peer's handshake line). An
 * input whose level changes reaches EXTI through SYSCFG's routing, as on
 * the part. */
void z63_stm32_gpio_drive(Z63Stm32Gpio *g, unsigned pin, bool level);

/* Press (active) or release one input of a button expander (addr 0x22 or
 * 0x23, bit 0..23); the MCU sees it at its next poll. */
bool z63_stm32_expander_set(Z63Stm32 *m, uint8_t addr, unsigned bit,
                                   bool active);

/* "G7=1,C5=0": drive those inputs. */
bool z63_stm32_pins(Z63Stm32 *m, const char *spec, Error **errp);

uint64_t z63_stm32_gpio_read(void *opaque, hwaddr off, unsigned size);

void z63_stm32_gpio_set_odr(Z63Stm32Gpio *g, uint32_t odr);

void z63_stm32_gpio_write(void *opaque, hwaddr off, uint64_t value,
                               unsigned size);

static const MemoryRegionOps z63_stm32_gpio_ops = {
    .read = z63_stm32_gpio_read,
    .write = z63_stm32_gpio_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4 },
};

void z63_stm32_gpio_reset(Z63Stm32Gpio *g);

/* ------------------------------------------------------------------ */
/* RTC (RM0386 section 25): the camera's clock.                        */
/* ------------------------------------------------------------------ */
/*
 * The calendar runs on QEMU's virtual clock from the value the firmware
 * last wrote in initialisation mode (RM0386 25.3.5: set INIT, wait INITF,
 * write TR/DR, clear INIT). Shadow registers are always synchronised (RSF
 * reads 1). Alarms, wake-up timer, time stamp, tamper and calibration are
 * stored but do nothing; enabling one is reported once. Backup registers
 * BKP0R..BKP19R are storage.
 */
#define Z63_STM32_RTC_BASE 0x40002800ULL
#define Z63_RTC_TR   0x00
#define Z63_RTC_DR   0x04
#define Z63_RTC_CR   0x08
#define Z63_RTC_ISR  0x0c
#define Z63_RTC_WPR  0x24
#define Z63_RTC_SSR  0x28

unsigned z63_bcd(unsigned v);
unsigned z63_unbcd(unsigned v);

/* TR/DR (BCD, 24-hour) <-> seconds since 2000-01-01, the RTC's century. */
int64_t z63_stm32_rtc_to_s(uint32_t tr, uint32_t dr);

void z63_stm32_rtc_from_s(int64_t s, uint32_t *tr, uint32_t *dr);

int64_t z63_stm32_rtc_now_s(Z63Stm32 *m);

bool z63_stm32_rtc_valid(hwaddr off);

uint64_t z63_stm32_rtc_read(void *opaque, hwaddr off, unsigned size);

void z63_stm32_rtc_write(void *opaque, hwaddr off, uint64_t value,
                                unsigned size);

static const MemoryRegionOps z63_stm32_rtc_ops = {
    .read = z63_stm32_rtc_read,
    .write = z63_stm32_rtc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4 },
};

/* mcu-rtc=: "host" -- QEMU's RTC time at machine start (the host's clock,
 * or -rtc base=), "unset", or YYYY-MM-DDTHH:MM:SS, 2000..2099. The
 * calendar is taken as UTC, as the RTOS's own reports print it. */
bool z63_stm32_rtc_option(Z63Stm32 *m, const char *value,
                                 Error **errp);

void z63_stm32_rtc_reset(Z63Stm32 *m);

/* ------------------------------------------------------------------ */
/* I2C1..3 (RM0386 section 27): the v1 master, polled or interrupt.    */
/* ------------------------------------------------------------------ */
/*
 * Master mode only, which is all the image was seen to use. The bus has
 * no devices yet: every address NACKs (SR1.AF), and each is named once,
 * which is how the parts the MCU talks to are found. Clock stretching,
 * arbitration, 10-bit addressing, PEC, SMBus and DMA are not modelled.
 */
typedef struct Z63Stm32I2c Z63Stm32I2c;

static const hwaddr z63_stm32_i2c_base[3] = {
    0x40005400, 0x40005800, 0x40005c00,
};
static const int z63_stm32_i2c_irqn[3][2] = { { 31, 32 }, { 33, 34 }, { 72, 73 } };

#define Z63_I2C_SR1_SB    (1u << 0)
#define Z63_I2C_SR1_ADDR  (1u << 1)
#define Z63_I2C_SR1_BTF   (1u << 2)
#define Z63_I2C_SR1_RXNE  (1u << 6)
#define Z63_I2C_SR1_TXE   (1u << 7)
#define Z63_I2C_SR1_AF    (1u << 10)
#define Z63_I2C_SR1_ERR   0xdf00u       /* BERR ARLO AF OVR PECERR TIMEOUT SMBALERT */

void z63_stm32_i2c_irq(Z63Stm32I2c *c);

/*
 * The devices on the MCU's buses. Their parts are not identified yet; each
 * is a declared register file, the same choice the main board makes for an
 * unidentified block: 256 byte registers, the first byte written after the
 * address sets the pointer, data auto-increments. What the firmware needs
 * from them at boot is that a write reads back -- sub_803B724 writes the
 * device at 0x61 (registers 2, 5, 8) and checks it three times, and resets
 * the MCU (power state 11, sub_804A6A8) when the check fails. Every other
 * address NACKs and is named once.
 */
typedef struct Z63Stm32I2cDev Z63Stm32I2cDev;

static const struct { uint8_t bus, addr; } z63_stm32_i2c_dev_at[5] = {
    { 0, 0x32 }, { 0, 0x61 }, { 0, 0x69 },      /* I2C1 */
    { 3, 0x22 }, { 3, 0x23 },                   /* FMPI2C1 */
};

/*
 * The two FMPI2C1 devices are the body's button expanders. The switch
 * service reads each one's three input ports (sub_80352C4 -> sub_8034800:
 * 8-bit addresses 0x44 and 0x46, register 0, 3 bytes, table 0x80583c8)
 * and takes a button as pressed when its input bit is 0 and it is enabled
 * (sub_803D998 / sub_803DA14: ~input & mask) -- active low. MENU, PLAY,
 * OK, the multi-selector, the sub-selector, DISP, i, DELETE, the zoom
 * buttons, Fn1/Fn2, the movie-record button and more are here (the map is
 * in nikon-z63-mcukeys.h). While the camera is on, the expander task
 * ("IoExpCyc", sub_8034D18) reads both every ~12 ms (sub_803505C ->
 * sub_80352C4) and hands the bytes to the key task (sub_80449F4 ->
 * sub_8044960), so no interrupt line is needed for a press to be seen.
 * Which MCU pins the parts' INT outputs reach is not known; asserting one
 * on a guessed pin is worse than none (PC7 is a shutter position sensor,
 * and EXTI7/PG7 reset the MCU), so INT is not modelled.
 *
 * Read as the plain register file above, every input was 0: every one of
 * those buttons held, for ever. So these two answer their input ports
 * (registers 0..2) from pin levels instead -- 1, released, unless the board
 * presses a button (z63_stm32_expander_set). That is the input port of a
 * 24-bit I/O expander of the TCA6424A kind, whose two addresses these
 * are; the part is not identified, and everything else in it is still the
 * register file. DECLARED: released = 1 (the firmware's active-low
 * reading).
 */
static const uint8_t z63_stm32_expander_at[2] = { 0x22, 0x23 };

Z63Stm32I2cDev *z63_stm32_i2c_find(Z63Stm32 *m, unsigned bus,
                                          uint8_t addr, bool read,
                                          uint8_t *nack_named);

/*
 * The clock chip. At power-on the MCU's clock task reads the time from
 * I2C1 address 0x32 -- sub_803F714 -> sub_803F3FE -> sub_803EEC4 ->
 * sub_803F090: HAL_I2C_Mem_Read of 7 bytes from register 0x10, BCD, the
 * bytes taken as seconds, minutes, hours, (one skipped), day, month, year
 * -- and hands it on as message 0x42040001 (sub_803FF9C), which sets the
 * MCU's own RTC from it (sub_803FA7C, event 0x8000000 -> sub_803EE1C)
 * and so becomes the time the MCU reports to the EXPEED (family 7 kind
 * 1). That register map, at that address, is a battery-backed real-time
 * clock of the Epson RX-8010SJ kind (0x10 SEC .. 0x16 YEAR, 0x13 a
 * one-hot weekday). As a plain register file it read all zeros, so every
 * start set the MCU to 2000-00-00, the EXPEED replaced that with its
 * default (2024-01-01, family 7 kind 5) and showed the clock as not set.
 * Here registers 0x10..0x16 count from mcu-rtc's moment (nikon-z63.c) on
 * QEMU's virtual clock, and a write to them sets the count; the rest of
 * the chip (alarm, timer, flags, control) is still the register file.
 * DECLARED: the part, and that its clock ran while the camera was off.
 */
#define Z63_CLOCK_SEC   0x10
#define Z63_CLOCK_YEAR  0x16

void z63_stm32_clock_regs(Z63Stm32I2cDev *d);

void z63_stm32_clock_set(Z63Stm32I2cDev *d);

void z63_stm32_i2c_dev_write(Z63Stm32I2cDev *d, uint8_t b);

uint8_t z63_stm32_i2c_dev_read(Z63Stm32I2cDev *d);

/*
 * I2C v1 receive: DR and, behind it, the shift register (RM0402 24.3.3).
 * The peripheral receives while there is room -- into DR, then into the
 * shift register, where it stalls with BTF set -- and a byte received
 * while ACK is clear (with POS, the byte after the first) is NACKed and is
 * the last. Reading DR moves the shift register's byte up and lets the
 * next one in. HAL's endings depend on that pipeline: for the last three
 * bytes it waits for BTF, clears ACK, reads N-2 (byte N then arrives
 * NACKed), sets STOP and reads N-1 and N -- with one stage the model
 * NACKed N-1 and handed it out twice (a 7-byte read of the clock chip at
 * I2C1 0x32 returned its month register in place of its year).
 */
void z63_stm32_i2c_rx(Z63Stm32I2c *c, bool first);

/* The ARM side took DR: the shift register's byte moves up. */
void z63_stm32_i2c_pop(Z63Stm32I2c *c);

/* I2C v1 with CR2.DMAEN: TXE and RXNE are DMA requests (RM0402 24.3.7).
 * The bytes move at once; with LAST the final received byte is NACKed. */
void z63_stm32_i2c_pump(Z63Stm32I2c *c);

uint64_t z63_stm32_i2c_read(void *opaque, hwaddr off, unsigned size);

void z63_stm32_i2c_write(void *opaque, hwaddr off, uint64_t value,
                                unsigned size);

static const MemoryRegionOps z63_stm32_i2c_ops = {
    .read = z63_stm32_i2c_read,
    .write = z63_stm32_i2c_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4 },
};

void z63_stm32_i2c_reset(Z63Stm32I2c *c);

/* ------------------------------------------------------------------ */
/* FMPI2C1 at 0x40006000: the v2 (F7/L4-style) I2C, master only.       */
/* ------------------------------------------------------------------ */
/*
 * The block the F410/F412/F413/F446 carry; the image reaches it at
 * pc 0x0804b0f6. As on I2C1..3 no device answers yet: a START sets NACKF
 * and, the master then stopping, STOPF; each address is named once.
 */
#define Z63_STM32_FMPI2C_BASE 0x40006000ULL
#define Z63_FMP_ISR_TXE   (1u << 0)
#define Z63_FMP_ISR_NACKF (1u << 4)
#define Z63_FMP_ISR_STOPF (1u << 5)
#define Z63_FMP_ISR_BUSY  (1u << 15)

/* Event sources (RM0402 FMPI2C_CR1): TXIE/TXIS, RXIE/RXNE, NACKIE/NACKF,
 * STOPIE/STOPF and TCIE with TC or TCR. Polled and DMA transfers never
 * set the first two enables; the button expanders' interrupt-driven reads
 * (nikon-z63-mcukeys.h) wait on RXNE and TC, and without them a read began
 * and never finished. No error source is ever raised here. */
void z63_stm32_fmpi2c_irq(Z63Stm32 *m);

/* Advance a v2 transfer: ask for (TXIS) or present (RXNE) the next byte,
 * or end it -- TCR with RELOAD, STOPF with AUTOEND, else TC. */
void z63_stm32_fmpi2c_step(Z63Stm32 *m);

uint64_t z63_stm32_fmpi2c_read(void *opaque, hwaddr off, unsigned size);

void z63_stm32_fmpi2c_write(void *opaque, hwaddr off, uint64_t value,
                                   unsigned size);

static const MemoryRegionOps z63_stm32_fmpi2c_ops = {
    .read = z63_stm32_fmpi2c_read,
    .write = z63_stm32_fmpi2c_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4 },
};

/* ------------------------------------------------------------------ */
/* SYSCFG (RM0402 section 7): memory remap, EXTI line routing.         */
/* ------------------------------------------------------------------ */
/*
 * Own model: QEMU's stm32f4xx-syscfg routes only port A correctly (its
 * set_irq indexes EXTICR and its outputs with port*16+pin unreduced).
 * EXTICR1-4 select, per EXTI line n, which port's pin n drives it;
 * z63_stm32_gpio_drive() consults them. +0x24 is read-modify-written by
 * the image (bit 0, pc 0x0804b002) and has no meaning in the manuals at
 * hand (F412 CFGR is +0x2c); storage, like CMPCR.
 */
#define Z63_STM32_SYSCFG_BASE 0x40013800ULL

uint64_t z63_stm32_syscfg_read(void *opaque, hwaddr off, unsigned size);

void z63_stm32_syscfg_write(void *opaque, hwaddr off, uint64_t value,
                                   unsigned size);

static const MemoryRegionOps z63_stm32_syscfg_ops = {
    .read = z63_stm32_syscfg_read,
    .write = z63_stm32_syscfg_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4 },
};

/* ------------------------------------------------------------------ */
/* SPI1 at 0x40013000                                                  */
/* ------------------------------------------------------------------ */
/*
 * The first peripheral the image reaches past the timer work: pc
 * 0x0804d122 loads the register at offset 0, clears bit 6 and stores it
 * back. On SPI that is CR1.SPE (enable), and the surrounding code is
 * HAL_SPI's deinit shape (handle->State at +0x51, Instance at +0). The
 * alternative reading -- that 0x40013000 is only an anchor for SYSCFG at
 * +0x808 -- is wrong at this site: the offset here is 0. (Both exist:
 * 0x0804b8de does use [r1, #0x808] for SYSCFG_EXTICR1, from the same
 * pool constant. The two need not share an author's intent.)
 *
 * REGISTER FILE PLUS, not behaviour: SR reports TXE|RXNE so the driver's
 * polls succeed and the transfer path is reached. What a transfer
 * actually does is the link question, and it is not answered here -- see
 * the note at the bottom of this block. Every offset touched is named
 * once, with its accessor, because which offsets the image uses is the
 * evidence that identifies the device.
 */
/* The SPI family (RM0386 28.5): SPI1 at 0x40013000, SPI2 0x40003800,
 * SPI3 0x40003c00, SPI4 0x40013400, SPI5 0x40015000, SPI6 0x40015400.
 *
 * This is the link. The first peripheral the image reaches past the timer
 * work is SPI1: pc 0x0804d122 loads offset 0, clears bit 6 and stores it
 * back -- CR1.SPE, the enable -- and the surrounding code is HAL_SPI's
 * deinit shape (handle->State at +0x51, Instance at +0). Then the running
 * module at 0x0803922x, the one §9b could not get to run, touches CR2,
 * DR and SR in that order: a transfer. An MCU that is the SPI master is
 * also exactly what the other side describes -- "the MCU, not the EXPEED,
 * supplies the clock". (0x40013000 also appears as an anchor for SYSCFG
 * at [base + 0x808]; 0x0804b8de does use that form. Both readings are
 * real, at different sites.)
 *
 * REGISTER FILE PLUS, not behaviour. SR reports TXE|RXNE so the driver's
 * polls succeed and its transfer loop is reached; a word written to DR is
 * held, and a DR read hands back whatever was last put there (0 until
 * something does). What a transfer *means* -- which words go to which
 * SIO instance on the EXPEED, and what the EXPEED sends back -- is the
 * wiring step, and is deliberately not invented here. Every register the
 * image touches is named once, with its accessor, because which registers
 * it uses is the evidence that identifies the device.
 */
static const hwaddr z63_stm32_spi_base[Z63_STM32_SPI_N] = {
    0x40013000,     /* SPI1 */
    0x40003800,     /* SPI2 */
    0x40003c00,     /* SPI3 */
    0x40013400,     /* SPI4 */
    0x40015000,     /* SPI5 */
    0x40015400,     /* SPI6 */
};
static const int z63_stm32_spi_irq[Z63_STM32_SPI_N] = {
    35, 36, 51, 84, 85, 86,
};

#define Z63_SPI_CR1     0x00
#define Z63_SPI_CR2     0x04
#define Z63_SPI_SR      0x08
#define Z63_SPI_DR      0x0c

/* SR bits the driver tests (RM0386 28.5.5). */
#define Z63_SPI_SR_RXNE (1 << 0)
#define Z63_SPI_SR_TXE  (1 << 1)
#define Z63_SPI_SR_BSY  (1 << 7)

void z63_stm32_spi_note(Z63Stm32Spi *sp, hwaddr off, bool write);

/* The SPI's interrupt (RM0386 26.3.11), level-sensitive as on the part:
 * TXE with CR2.TXEIE or RXNE with CR2.RXNEIE, while CR1.SPE is set. Both
 * flags always read set here (see the SR read below), so enabling either
 * interrupt enters the handler at once and a HAL interrupt-driven transfer
 * moves one word per entry until it disables the interrupt again. That is
 * how the SbCtl task's transfers on SPI3 finish; without the line its HAL
 * send waited for a TXE interrupt that never came. No error is ever
 * raised, so ERRIE alone asserts nothing -- which matters for SPI1/2/4,
 * whose CR2 holds ERRIE beside their DMA enables. */
void z63_stm32_spi_irq_update(Z63Stm32Spi *sp);

uint64_t z63_stm32_spi_read(void *opaque, hwaddr off, unsigned size);

/* How long one word takes on the wire: CR1.BR divides the bus clock by
 * 2^(BR+1), and CR1.DFF picks 8- or 16-bit frames (RM0386 28.5.1). SPI2
 * and SPI3 hang off APB1 (45 MHz here), the rest off APB2 (90 MHz). */
int64_t z63_stm32_spi_word_ns(Z63Stm32Spi *sp);

/*
 * A transmit by DMA to a listening device (sp->sink). On the part, TXE
 * with CR2.TXDMAEN is a request, and the stream answers it as fast as the
 * shift register empties; here the words armed when the transfer starts
 * leave together, once the time they would take has passed -- so the
 * stream's TC, and whatever the firmware does on it (chip select back
 * down), come when they would. Only an SPI with a sink does this: the
 * link's SPI1/SPI4 are clocked by the board (z63_mcu_link_pump).
 */
void z63_stm32_spi_tx_dma(Z63Stm32Spi *sp);

void z63_stm32_spi_tx_done(void *opaque);

void z63_stm32_spi_write(void *opaque, hwaddr off, uint64_t value,
                                unsigned size);

static const MemoryRegionOps z63_stm32_spi_ops = {
    .read = z63_stm32_spi_read,
    .write = z63_stm32_spi_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4 },
};

/* Wire a peer onto SPI `inst` (0 = SPI1, 3 = SPI4). The board calls this
 * from mcu-spi-peer=; nothing else in the model assumes a peer exists. */
void z63_stm32_spi_peer(Z63Stm32 *m, unsigned inst,
                               uint16_t (*fn)(void *, unsigned, uint16_t),
                               void *opaque);

/* Wire a listening device onto SPI `inst` (1 = SPI2). See sp->sink. */
void z63_stm32_spi_sink(Z63Stm32 *m, unsigned inst,
                               void (*fn)(void *, unsigned, uint16_t),
                               void *opaque);

/* USART1, USART2, USART3, UART4, UART5, USART6 (QEMU's stm32f2xx model).
 * The application programs USART1 first (pc 0x0804e292). */
static const hwaddr z63_stm32_usart_base[6] = {
    0x40011000, 0x40004400, 0x40004800, 0x40004c00, 0x40005000, 0x40011400,
};
static const int z63_stm32_usart_irq[6] = { 37, 38, 39, 52, 53, 71 };

/* EXTI lines 0..15 to the NVIC (lines 5-9 and 10-15 share a vector). */
static const int z63_stm32_exti_irq[16] = {
    6, 7, 8, 9, 10, 23, 23, 23, 23, 23, 40, 40, 40, 40, 40, 40,
};

/* ------------------------------------------------------------------ */
/* DMA1/DMA2 (RM0386 section 9): two controllers, eight streams each.  */
/* ------------------------------------------------------------------ */
/*
 * Registers, flags and interrupts as the manual has them. A memory-to-
 * memory stream (DIR = 10) runs to completion the moment it is enabled.
 * A peripheral stream is armed and named once; nothing yet issues the
 * peripheral's requests, so it waits -- which says which peripheral the
 * image drives by DMA, the next thing to connect.
 */
typedef struct Z63Stm32Dma Z63Stm32Dma;

static const hwaddr z63_stm32_dma_base[2] = { 0x40026000, 0x40026400 };
static const int z63_stm32_dma_irqn[2][8] = {
    { 11, 12, 13, 14, 15, 16, 17, 47 },
    { 56, 57, 58, 59, 60, 68, 69, 70 },
};

/* Stream n's four flag bits sit at these positions in LISR/HISR. */
unsigned z63_stm32_dma_shift(unsigned n);

void z63_stm32_dma_irq(Z63Stm32Dma *d, unsigned n);

void z63_stm32_dma_m2m(Z63Stm32Dma *d, unsigned n);

/* One item between a peripheral and memory for stream n of controller d.
 * Peripheral and memory widths must match (the image's do); a mismatch
 * stops, as an unmodelled packing mode. */
bool z63_stm32_dma_item(Z63Stm32Dma *d, unsigned n, bool to_periph,
                               uint32_t *value);

bool z63_stm32_dma_serve(Z63Stm32 *m, uint32_t par, bool to_periph,
                                uint32_t *value);

/* How wide the items of the stream armed on this register are, in bytes
 * (0 = nothing armed that way). The link needs it because the two chips
 * count differently: the EXPEED clocks 16-bit words, an 8-bit SPI on this
 * side moves one byte per frame, and the firmware's stream is sized for
 * the latter. */
unsigned z63_stm32_dma_item_bytes(Z63Stm32 *m, uint32_t par,
                                         bool to_periph);

uint64_t z63_stm32_dma_read(void *opaque, hwaddr off, unsigned size);

void z63_stm32_dma_write(void *opaque, hwaddr off, uint64_t value,
                                unsigned size);

static const MemoryRegionOps z63_stm32_dma_ops = {
    .read = z63_stm32_dma_read,
    .write = z63_stm32_dma_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4 },
};

void z63_stm32_dma_reset(Z63Stm32Dma *d);

/* ------------------------------------------------------------------ */
/* ADC1..3 and the common block (RM0386 section 13).                   */
/* ------------------------------------------------------------------ */
/*
 * Software-started conversions only. A regular conversion converts the
 * first channel of the sequence (SQR3[4:0]) into DR; an injected one fills
 * JDR1..4 from JSQR. The level of every channel is a declared input,
 * mid-scale (0x800 of 12 bits) unless set -- not a measured voltage. DMA
 * and scan of a longer sequence are named once and not modelled.
 */
#define Z63_STM32_ADC_BASE 0x40012000ULL
#define Z63_ADC_SR    0x00
#define Z63_ADC_CR1   0x04
#define Z63_ADC_CR2   0x08
#define Z63_ADC_SQR3  0x34
#define Z63_ADC_JSQR  0x38
#define Z63_ADC_DR    0x4c

void z63_stm32_adc_irq(Z63Stm32 *m);

uint64_t z63_stm32_adc_read(void *opaque, hwaddr off, unsigned size);

void z63_stm32_adc_write(void *opaque, hwaddr off, uint64_t value,
                                unsigned size);

static const MemoryRegionOps z63_stm32_adc_ops = {
    .read = z63_stm32_adc_read,
    .write = z63_stm32_adc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4 },
};

/* ------------------------------------------------------------------ */
/* Assembly.                                                           */
/* ------------------------------------------------------------------ */

void z63_stm32_reset(void *opaque);

void z63_stm32_map(Z63Stm32 *m, MemoryRegion *mr, Object *owner,
                        const MemoryRegionOps *ops, void *opaque,
                        const char *name, hwaddr base, uint64_t size);

/* TEMPORARY PROBE (remove): print the core's PC and xPSR, the NVIC's
 * enabled-IRQ sets and its active bits every two seconds of virtual time,
 * plus the DMA streams' state. Answers "is it stuck, and on what". */
/* TEMPORARY PROBE (remove): read one peripheral register. */
uint32_t z63_stm32_reg_read(AddressSpace *as, hwaddr addr);


/* ---- SCB->AIRCR: SYSRESETREQ resets this MCU, not the machine ----------
 * QEMU's NVIC turns AIRCR.SYSRESETREQ into qemu_system_reset_request(), i.e. a
 * machine-wide reset: the four A53s are reset too. On the part the request
 * resets the MCU alone. The M4 firmware's abnormal-restart path ends with
 * exactly that write (0x08051a54, SCB->AIRCR = 0x05fa0004), and resetting the
 * A53s underneath itself is what turns it into F-12/F-13: the A53 then runs
 * from a half-initialised state and dereferences a device window whose base is
 * still 0 (0x000010000/0x00001000c/0x000010010/0x000010014), which stops the
 * run. Evidence: work/20261119-插卡启动稳定修复/out/root_cause_cardboot.md.
 *
 * The window is four bytes wide, forwards everything else untouched, and the
 * reset itself runs from a bottom half so no CPU state is changed from inside
 * an MMIO handler. */
#define Z63_SCB_AIRCR_ADDR     0xe000ed0cULL
#define Z63_AIRCR_SYSRESETREQ  0x4u

MemTxResult z63_stm32_aircr_read(void *opaque, hwaddr off,
                                        uint64_t *data, unsigned size,
                                        MemTxAttrs attrs);

/* ---- 0063: read-only fault probe (Z63_KEYPROBE=1) ----------------------
 * Every access below is a read: no core register, no memory word, no NVIC
 * bit and no timer is written. The probe exists to answer "what fault made
 * the M4 ask for a reset, and what was the core doing" without guessing.
 * The record lives in the MCU's own SRAM, which is a separate AddressSpace
 * from the A53's, so address_space_read() on the CPU's AS is the only way
 * to see it. */
#define Z63_KEYPROBE_FAULT_ADDR  0x2003aa6cULL
#define Z63_KEYPROBE_FAULT_WORDS 18             /* 0x00..0x47 */

bool z63_keyprobe_on(void);

void z63_keyprobe_core(const char *when, Z63Stm32 *m);

void z63_keyprobe_fault(const char *when, Z63Stm32 *m);

void z63_stm32_mcu_reset_bh(void *opaque);

MemTxResult z63_stm32_aircr_write(void *opaque, hwaddr off,
                                         uint64_t value, unsigned size,
                                         MemTxAttrs attrs);

static const MemoryRegionOps z63_stm32_aircr_ops = {
    .read_with_attrs = z63_stm32_aircr_read,
    .write_with_attrs = z63_stm32_aircr_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 4, .max_access_size = 4 },
    .impl = { .min_access_size = 4, .max_access_size = 4 },
};

void z63_stm32_debug(void *opaque);

/* Build the MCU and load its image (a raw dump of flash from 0x08000000).
 * The core starts at reset, from the vector table at 0 -- the flash alias,
 * BOOT0 low. */
/*
 * The shutter mechanism: a motor the MCU drives and the two position
 * sensors it reads back. The live-view start (and every mode change) waits
 * on it: the EXPEED's capture-sync request (pin 43, PF4 here) is answered
 * on PD7 only once the shutter has moved (sub_803B194 -> sub_803A820), and
 * without a mechanism the motor ran into its drive timeout at every
 * request and the EXPEED's mode-0 request never completed (error 0x35 on
 * the next one).
 *
 * What the firmware does, all on this image:
 *   - power: PA11 high before a move (sub_8042864's caller, byte 0x2001a407
 *     ticks of settling);
 *   - drive: TIM2, PWM mode 1 on CH1 (PA15, AF1) and CH3 (PB10, AF1), ARR
 *     0x897; sub_803AA48 puts the duty on one channel and 0 on the other,
 *     or 0 on both to stop. At the live-view start CCR1 = 0x1b8, CCR3 = 0,
 *     the move sub_8042B0C counts as +1: CH1 is forward;
 *   - sensors: PC6 and PC7 (AF2, TIM3 TI1 and TI2), read as a two-bit
 *     position through the table at 0x8058670 -- 0 HH, 1 LH, 2 LL, 3 HL,
 *     (PC6, PC7) -- a quadrature pair, one bit changing per step. The MCU
 *     arms an input capture on the sensor the next step will change
 *     (TIM3 CCMR1 0x101, CCER 0x121 for PC6 rising), debounces, re-reads
 *     the pins and steps its own count (sub_80421A0 -> sub_8042654).
 *     sub_8041C54 wants position 2, both low, before a move from closed.
 *
 * So: while the motor has power and one channel has duty, the shutter
 * advances one position per Z63_SHUTTER_STEP_NS of drive, forward on CH1
 * and back on CH3, and each step changes one sensor pin, which is an edge
 * on that TIM3 input (stm32f2xx_timer_input). It stops where it is when the
 * drive stops. DECLARED: the start at position 2 and the step time -- 10 ms,
 * inside the firmware's own drive timeout (~110 ms for a two-step move at
 * the live-view start); the duty is not modelled as speed, nor inertia,
 * bounce or the brake. A body would replace both numbers.
 */
#define Z63_SHUTTER_TICK_NS     (500 * SCALE_US)
#define Z63_SHUTTER_STEP_NS     (10 * SCALE_MS)
#define Z63_SHUTTER_START       2
#define Z63_SHUTTER_NAMED       24

static const uint8_t z63_shutter_pins[4] = {
    3, 2, 0, 1,         /* bit 0 PC6, bit 1 PC7: HH LH LL HL */
};

void z63_stm32_shutter_pins(Z63Stm32 *m, bool edges);

void z63_stm32_shutter_tick(void *opaque);

void z63_stm32_init(Z63Stm32 *m, Object *owner, const char *image,
                           Chardev **serial, Error **errp);

#endif /* HW_ARM_NIKON_Z63_STM32_H */

#endif /* HW_ARM_NIKON_Z63_STM32_PUBLIC_H */
