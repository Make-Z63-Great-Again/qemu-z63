/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_Z63_NOR_PUBLIC_H
#define HW_ARM_NIKON_Z63_NOR_PUBLIC_H

/*
 * Nikon Z 6III -- the serial-NOR controller at 0x0e007000, for writes.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The RTOS reads the NOR through its memory window (the image at
 * 0x40160000, SNOR_USER at 0x45980000) and never touches the controller
 * until it saves something. Then it runs helpers it keeps in RAM
 * (`.data`, flat 0x455cb01c..0x455cd1d8, executed at 0xa02bda01c..) --
 * the window is unusable while the flash is busy -- and those drive the
 * controller with SPI-NOR opcodes in the top byte of +0x90:
 *
 *   0x06000001 write enable          0x04000001 write disable
 *   0x50000001 clear flag status     0x05930401 read status (+0xa0 bit 0
 *   0x70930401 read flag status                 busy, bit 1 write-enabled)
 *              (+0xa0 bit 7 ready, bit 5 erase error)
 *   0xdc0b0001 / 0x5c0b0001 / 0x210b0001  erase 64 / 32 / 4 KiB at +0x94
 *
 * each followed by polling +0x90 bit 1 until the controller has taken it
 * (sub_455CBF44, erase; sub_455CC0F4, the 4/32 KiB variant). A page
 * program (sub_455CBCD0) sets the controller up (+0x00 = 0x010000c9,
 * +0x38 = 0x0c010005, +0x44 = 4, +0x58 = 0), puts the flash offset in +0x1c
 * and +0x78, the byte count (at most 256, inside one page) in +0x7c and 6
 * in +0x80, writes +0x70 = 1, stores the words through the memory window at
 * 0x40000000 + offset, waits for +0x70 bit 5 and clears it by writing it.
 *
 * This is ../z9-qemu's NOR model (WonderLantern, GPL-2.0-or-later; its
 * nor-model, "functional controller contract recovered from the original
 * copied helper"), whose firmware runs the same helpers; the contract was
 * re-read from this image (the program set-up above is word for word the
 * same check) and is moved into the board, which owns the window. The z9
 * attachment still refuses its nor-model.
 *
 * What it writes: the SNOR_USER body (-machine snor-user=), in memory --
 * the file is never written back. An erase or program anywhere else in the
 * 128 MiB (the loader or the firmware image) stops the machine: nothing
 * here has been seen to want it, and it would rewrite the image.
 *
 * DECLARED CHOICES, all z9's: a command is taken 1 us after it is written,
 * an erase or a page program completes 200 us later, and the flash is
 * otherwise ideal (no failures). Opcodes not listed above, and the
 * controller's other registers (+0xb8, +0xbc: a calibration sequence in
 * sub_455CB8CC, not reached so far), still stop with their PC.
 */

#ifndef HW_ARM_NIKON_Z63_NOR_H
#define HW_ARM_NIKON_Z63_NOR_H

#ifdef _WIN32
#include <io.h>     /* _lseeki64 for the write-back */
#endif

#define Z63_NOR_BASE        0x0e007000ULL
#define Z63_NOR_SIZE        0x100
#define Z63_NOR_FLASH_VA    0x40000000ULL    /* the memory window */
#define Z63_NOR_FLASH_SIZE  (128 * MiB)
#define Z63_NOR_CMD_NS      1000
#define Z63_NOR_MEDIA_NS    200000
#define Z63_NOR_LOG         32

typedef struct Z63Nor {
    MemoryRegion mr;
    uint32_t regs[Z63_NOR_SIZE / 4];
    QEMUTimer *cmd_timer, *media_timer;
    /* The writable part of the flash: SNOR_USER's body. */
    uint8_t **media;
    uint32_t media_offset, media_size;
    int fd;                     /* -machine snor-user-save=on: the body file */
    bool wel, busy, program_active;
    uint32_t flags, response, command, cmd_address;
    uint32_t offset, length, received, erase_length;
    uint8_t program[256];
    uint64_t commands, erases, programs, logged;
} Z63Nor;

bool z63_nor_config_offset(unsigned off);

bool z63_nor_known_command(uint32_t command);

/* The SNOR_USER bytes behind flash [offset, offset + len), or NULL with a
 * stop if the range is anywhere else. */
uint8_t *z63_nor_media(Z63Nor *n, uint32_t offset, uint32_t len,
                              const char *what);

void z63_nor_log(Z63Nor *n, const char *what);

/* -machine snor-user-save=on: a finished erase or program also goes into the
 * body file, whose only content is SNOR_USER, so the offset inside the file
 * is the flash offset minus the partition base. Without the option fd is -1
 * and the writes stay in memory, as they always were. */
void z63_nor_writeback(Z63Nor *n, uint32_t flash_offset,
                              const uint8_t *data, uint32_t len,
                              const char *what);

void z63_nor_media_complete(void *opaque);

void z63_nor_command_complete(void *opaque);

uint64_t z63_nor_read(void *opaque, hwaddr off, unsigned size);

void z63_nor_write(void *opaque, hwaddr off, uint64_t value,
                          unsigned size);

static const MemoryRegionOps z63_nor_ops = {
    .read = z63_nor_read,
    .write = z63_nor_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = { .min_access_size = 1, .max_access_size = 4 },
};

/* A write through the memory window at flash offset `offset`: taken only
 * as the next word of an active page program. */
bool z63_nor_window_write(Z63Nor *n, uint32_t offset, uint64_t value,
                                 unsigned size);

void z63_nor_init(Object *owner, MemoryRegion *sysmem, Z63Nor *n,
                         uint8_t **media, uint32_t media_offset,
                         uint32_t media_size);

#endif /* HW_ARM_NIKON_Z63_NOR_H */

#endif /* HW_ARM_NIKON_Z63_NOR_PUBLIC_H */
