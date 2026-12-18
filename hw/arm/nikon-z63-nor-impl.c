// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"

bool z63_nor_config_offset(unsigned off)
{
    switch (off) {
    case 0x00: case 0x04: case 0x08: case 0x0c: case 0x10: case 0x14:
    case 0x1c: case 0x38: case 0x40: case 0x44: case 0x50: case 0x54:
    case 0x58: case 0x78: case 0x7c: case 0x80: case 0x94: case 0xa8:
    case 0xb0: case 0xb4:
        return true;
    default:
        return false;
    }
}

bool z63_nor_known_command(uint32_t command)
{
    switch (command | 1) {
    case 0x06000001: case 0x04000001: case 0x50000001:
    case 0x05930401: case 0x70930401:
    case 0xdc0b0001: case 0x5c0b0001: case 0x210b0001:
        return true;
    default:
        return false;
    }
}

uint8_t *z63_nor_media(Z63Nor *n, uint32_t offset, uint32_t len,
                              const char *what)
{
    if (offset < n->media_offset ||
        offset + (uint64_t)len > n->media_offset + (uint64_t)n->media_size) {
        error_report("Z63_NOR: %s of flash +0x%x (%u bytes) is outside "
                     "SNOR_USER (+0x%x..+0x%x) -- it would rewrite the "
                     "loader or the firmware image; not modelled, stopping",
                     what, offset, len, n->media_offset,
                     n->media_offset + n->media_size);
        qemu_system_shutdown_request_with_code(SHUTDOWN_CAUSE_GUEST_PANIC, 3);
        return NULL;
    }
    if (!*n->media) {
        /* No body loaded: the region reads zero; give the flash its
         * erased state only where it is written. */
        *n->media = g_malloc0(n->media_size);
    }
    return *n->media + (offset - n->media_offset);
}

void z63_nor_log(Z63Nor *n, const char *what)
{
    if (n->logged++ < Z63_NOR_LOG) {
        error_report("Z63_NOR: %s flash +0x%x, %u bytes (erases %" PRIu64
                     ", programs %" PRIu64 ")%s", what, n->offset, n->length,
                     n->erases, n->programs,
                     n->logged == Z63_NOR_LOG ? " -- further operations not "
                     "logged" : "");
    }
}

void z63_nor_writeback(Z63Nor *n, uint32_t flash_offset,
                              const uint8_t *data, uint32_t len,
                              const char *what)
{
    int64_t off = (int64_t)flash_offset - n->media_offset;

    if (n->fd < 0) {
        return;
    }
#ifdef _WIN32
    if (_lseeki64(n->fd, off, SEEK_SET) < 0 ||
        write(n->fd, data, len) != (int)len) {
#else
    if (lseek(n->fd, off, SEEK_SET) < 0 ||
        write(n->fd, data, len) != (ssize_t)len) {
#endif
        error_report("Z63_NOR: %s write-back at +0x%" PRIx64 " failed: %s",
                     what, off, strerror(errno));
    }
}

void z63_nor_media_complete(void *opaque)
{
    Z63Nor *n = opaque;
    uint8_t *m;

    if (n->erase_length) {
        m = z63_nor_media(n, n->offset, n->erase_length, "erase");
        if (m) {
            memset(m, 0xff, n->erase_length);
            z63_nor_writeback(n, n->offset, m, n->erase_length, "erase");
        }
        n->erases++;
        z63_nor_log(n, "erased");
        n->erase_length = 0;
    } else if (n->program_active && n->received == n->length) {
        m = z63_nor_media(n, n->offset, n->length, "program");
        if (m) {
            for (unsigned i = 0; i < n->length; i++) {
                m[i] &= n->program[i];
            }
            z63_nor_writeback(n, n->offset, m, n->length, "program");
        }
        n->programs++;
        if (n->programs == 1 || !(n->programs % 256)) {
            z63_nor_log(n, "programmed");
        }
        n->program_active = false;
        n->regs[0x70 / 4] |= 0x20;
    }
    n->busy = false;
    n->wel = false;
    n->flags |= 0x80;
}

void z63_nor_command_complete(void *opaque)
{
    Z63Nor *n = opaque;
    uint32_t command = n->command;
    unsigned bytes;

    switch (command) {
    case 0x06000001:
        n->wel = true;
        break;
    case 0x04000001:
        n->wel = false;
        break;
    case 0x50000001:
        n->flags = n->busy ? 0 : 0x80;
        break;
    case 0x05930401:
        n->response = n->busy | (n->wel ? 2 : 0);
        break;
    case 0x70930401:
        n->response = n->flags;
        break;
    case 0xdc0b0001:
    case 0x5c0b0001:
    case 0x210b0001:
        bytes = command == 0xdc0b0001 ? 64 * KiB :
                command == 0x5c0b0001 ? 32 * KiB : 4 * KiB;
        if (!n->wel || n->busy || (n->cmd_address & (bytes - 1)) ||
            n->cmd_address > Z63_NOR_FLASH_SIZE - bytes) {
            n->flags |= 0x20;
            break;
        }
        n->wel = false;
        n->busy = true;
        n->offset = n->cmd_address;
        n->flags &= ~0x80;
        n->erase_length = n->length = bytes;
        timer_mod(n->media_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                  Z63_NOR_MEDIA_NS);
        break;
    default:
        g_assert_not_reached();
    }
    n->regs[0x90 / 4] = command & ~3u;
    n->commands++;
}

uint64_t z63_nor_read(void *opaque, hwaddr off, unsigned size)
{
    Z63Nor *n = opaque;

    if (size == 4 && !(off & 3) &&
        (z63_nor_config_offset(off) || off == 0x70 || off == 0x90)) {
        return n->regs[off / 4];
    }
    if (size == 4 && off == 0xa0) {
        return n->response;
    }
    z63_stop_read("NOR controller", Z63_NOR_BASE + off, size);
    return 0;
}

void z63_nor_write(void *opaque, hwaddr off, uint64_t value,
                          unsigned size)
{
    Z63Nor *n = opaque;

    if (size != 4 || (off & 3)) {
        goto refuse;
    }
    if (off == 0x90) {
        if (!z63_nor_known_command(value) || timer_pending(n->cmd_timer)) {
            goto refuse;
        }
        n->regs[off / 4] = value;
        if (value & 1) {
            n->command = value;
            n->cmd_address = n->regs[0x94 / 4];
            n->regs[off / 4] = (value & ~1u) | 2;      /* taken: busy */
            timer_mod(n->cmd_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                      Z63_NOR_CMD_NS);
        }
        return;
    }
    if (off == 0x70) {
        uint32_t offset = n->regs[0x78 / 4], length = n->regs[0x7c / 4];

        if (value & ~0x21u) {
            goto refuse;
        }
        if (value & 0x20) {
            n->regs[off / 4] &= ~0x20u;
        }
        if (!(value & 1)) {
            return;
        }
        /* The page-program set-up sub_455CBCD0 makes, and nothing else. */
        if (n->busy || n->program_active || !length || length > 256 ||
            (length & 3) || (offset & 3) || (offset & 255) + length > 256 ||
            offset > Z63_NOR_FLASH_SIZE - length ||
            offset != n->regs[0x1c / 4] || n->regs[0] != 0x010000c9 ||
            n->regs[0x38 / 4] != 0x0c010005 || n->regs[0x44 / 4] != 4 ||
            n->regs[0x58 / 4] != 0 || n->regs[0x80 / 4] != 6) {
            goto refuse;
        }
        n->program_active = n->busy = n->wel = true;
        n->offset = offset;
        n->length = length;
        n->received = 0;
        n->flags &= ~0x80;
        n->regs[off / 4] &= ~0x20u;
        return;
    }
    if (z63_nor_config_offset(off)) {
        if (n->busy &&
            (off == 0x94 || off == 0x78 || off == 0x7c || off == 0x1c)) {
            goto refuse;
        }
        n->regs[off / 4] = value;
        return;
    }
refuse:
    z63_stop_write("NOR controller", Z63_NOR_BASE + off, size, value);
}

bool z63_nor_window_write(Z63Nor *n, uint32_t offset, uint64_t value,
                                 unsigned size)
{
    if (!n->program_active || size != 4 || n->received >= n->length ||
        offset != n->offset + n->received) {
        return false;
    }
    stl_le_p(n->program + n->received, value);
    n->received += 4;
    if (n->received == n->length) {
        timer_mod(n->media_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) +
                  Z63_NOR_MEDIA_NS);
    }
    return true;
}

void z63_nor_init(Object *owner, MemoryRegion *sysmem, Z63Nor *n,
                         uint8_t **media, uint32_t media_offset,
                         uint32_t media_size)
{
    n->media = media;
    n->media_offset = media_offset;
    n->media_size = media_size;
    n->fd = -1;
    n->flags = 0x80;
    n->cmd_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, z63_nor_command_complete,
                                n);
    n->media_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, z63_nor_media_complete,
                                  n);
    memory_region_init_io(&n->mr, owner, &z63_nor_ops, n, "z63-nor-ctrl",
                          Z63_NOR_SIZE);
    memory_region_add_subregion(sysmem, Z63_NOR_BASE, &n->mr);
}
