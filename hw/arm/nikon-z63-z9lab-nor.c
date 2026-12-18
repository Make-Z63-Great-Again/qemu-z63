// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-z9lab-internal.h"


/* Functional controller contract recovered from the original copied helper.
 * 1 us command and 200 us media latency are explicit simulation choices.
 * Unsupported commands/registers still reach the board's strict stop. */
void nor_media_complete(void *opaque)
{
    NikonZ9State *s = opaque;
    uint8_t *media = memory_region_get_ram_ptr(&s->image_ram);
    if (s->nor_erase_length) {
        memset(media + s->nor_offset, 0xff, s->nor_erase_length);
        memory_region_set_dirty(&s->image_ram, s->nor_offset, s->nor_erase_length);
        s->nor_erases++;
        s->nor_bytes += s->nor_erase_length;
        s->nor_erase_length = 0;
    } else if (s->nor_program_active && s->nor_received == s->nor_length) {
        for (unsigned i = 0; i < s->nor_length; i++) {
            media[s->nor_offset + i] &= s->nor_program[i];
        }
        memory_region_set_dirty(&s->image_ram, s->nor_offset, s->nor_length);
        s->nor_programs++;
        s->nor_bytes += s->nor_length;
        s->nor_program_active = false;
        s->nor_regs[0x70 / 4] |= 0x20;
    }
    s->nor_busy = false;
    s->nor_wel = false;
    s->nor_flags |= 0x80;
    fprintf(stderr, "Z9_NOR media offset=%08x bytes=%u erases=%" PRIu64
            " programs=%" PRIu64 " flags=%02x\n", s->nor_offset,
            s->nor_length, s->nor_erases, s->nor_programs, s->nor_flags);
}


void nor_command_complete(void *opaque)
{
    NikonZ9State *s = opaque;
    uint32_t command = s->nor_command;
    unsigned bytes;
    switch (command) {
    case 0x06000001: s->nor_wel = true; break;
    case 0x04000001: s->nor_wel = false; break;
    case 0x50000001: s->nor_flags = s->nor_busy ? 0 : 0x80; break;
    case 0x05930401:
        s->nor_response = s->nor_busy | (s->nor_wel ? 2 : 0);
        break;
    case 0x70930401: s->nor_response = s->nor_flags; break;
    case 0xdc0b0001:
    case 0x5c0b0001:
    case 0x210b0001:
        bytes = command == 0xdc0b0001 ? 65536 :
                command == 0x5c0b0001 ? 32768 : 4096;
        if (!s->nor_wel || s->nor_busy ||
            (s->nor_command_address & (bytes - 1)) || s->nor_command_address > 128 * MiB - bytes) {
            s->nor_flags |= 0x20;
            s->nor_errors++;
            break;
        }
        s->nor_wel = false;
        s->nor_busy = true;
        s->nor_offset = s->nor_command_address;
        s->nor_flags &= ~0x80;
        s->nor_erase_length = s->nor_length = bytes;
        timer_mod(s->nor_media_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 200000);
        break;
    default: g_assert_not_reached();
    }
    s->nor_regs[0x90 / 4] = command & ~3u;
    s->nor_commands++;
    if (s->nor_commands <= 100 || !(s->nor_commands % 1024)) {
        fprintf(stderr, "Z9_NOR command=%08x response=%08x wel=%u busy=%u flags=%02x\n",
                command, s->nor_response, s->nor_wel, s->nor_busy, s->nor_flags);
    }
}


bool nor_known_command(uint32_t command)
{
    switch (command | 1) {
    case 0x06000001: case 0x04000001: case 0x50000001:
    case 0x05930401: case 0x70930401:
    case 0xdc0b0001: case 0x5c0b0001: case 0x210b0001:
        return true;
    default: return false;
    }
}


bool nor_config_offset(unsigned off)
{
    switch (off) {
    case 0: case 4: case 8: case 0x0c: case 0x10: case 0x14:
    case 0x1c: case 0x38: case 0x40: case 0x44:
    case 0x50: case 0x54: case 0x58: case 0x78: case 0x7c:
    case 0x80: case 0x94: case 0xa8: case 0xb0: case 0xb4:
        return true;
    default: return false;
    }
}


bool nor_register_read(NikonZ9State *s, hwaddr addr, unsigned size,
                              uint64_t *value)
{
    if (!s->nor_model || size != 4 || (addr & 3) ||
        addr < 0x0e007000 || addr >= 0x0e0070b8) {
        return false;
    }
    unsigned off = addr - 0x0e007000;
    if (nor_config_offset(off) || off == 0x90 || off == 0x70) {
        *value = s->nor_regs[off / 4];
    } else if (off == 0xa0) {
        *value = s->nor_response;
    } else {
        return false;
    }
    return true;
}


bool nor_register_write(NikonZ9State *s, hwaddr addr, unsigned size,
                               uint64_t value)
{
    if (!s->nor_model || size != 4 || (addr & 3) ||
        addr < 0x0e007000 || addr >= 0x0e0070b8) {
        return false;
    }
    unsigned off = addr - 0x0e007000;
    if (off == 0x90) {
        if (!nor_known_command(value) || timer_pending(s->nor_command_timer)) {
            return false;
        }
        s->nor_regs[off / 4] = value;
        if (value & 1) {
            s->nor_command = value;
            s->nor_command_address = s->nor_regs[0x94 / 4];
            s->nor_regs[off / 4] = (value & ~1u) | 2;
            timer_mod(s->nor_command_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 1000);
        }
    } else if (off == 0x70) {
        if (value & ~0x21u) {
            return false;
        }
        if (value & 0x20) {
            s->nor_regs[off / 4] &= ~0x20u;
        }
        if (value & 1) {
            uint32_t offset = s->nor_regs[0x78 / 4];
            uint32_t length = s->nor_regs[0x7c / 4];
            /* This exact CPU-produced page-program configuration enables
             * the functional automatic WREN/program operation per chunk.
             * Its physical bitfield/timing is not reconstructed. */
            if (s->nor_busy || s->nor_program_active || !length || length > 256 ||
                (length & 3) || (offset & 3) || (offset & 255) + length > 256 ||
                offset > 128 * MiB - length || offset != s->nor_regs[0x1c / 4] ||
                s->nor_regs[0] != 0x010000c9 || s->nor_regs[0x38 / 4] != 0x0c010005 ||
                s->nor_regs[0x44 / 4] != 4 || s->nor_regs[0x58 / 4] != 0 ||
                s->nor_regs[0x80 / 4] != 6) {
                return false;
            }
            s->nor_program_active = s->nor_busy = true;
            s->nor_wel = true;
            s->nor_offset = offset;
            s->nor_length = length;
            s->nor_received = 0;
            s->nor_flags &= ~0x80;
            s->nor_regs[off / 4] &= ~0x20u;
        }
    } else if (nor_config_offset(off)) {
        if (s->nor_busy && (off == 0x94 || off == 0x78 || off == 0x7c || off == 0x1c)) {
            return false;
        }
        s->nor_regs[off / 4] = value;
    } else {
        return false;
    }
    return true;
}


void nor_window_write(void *opaque, hwaddr addr, uint64_t value, unsigned size)
{
    NikonZ9State *s = opaque;
    if (!s->nor_program_active || size != 4 ||
        s->nor_received >= s->nor_length || addr != s->nor_offset + s->nor_received) {
        unknown_access(s, 0x40000000 + addr, value, size, true);
        return;
    }
    stl_le_p(s->nor_program + s->nor_received, value);
    s->nor_received += 4;
    if (s->nor_received == s->nor_length) {
        timer_mod(s->nor_media_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 200000);
    }
}
