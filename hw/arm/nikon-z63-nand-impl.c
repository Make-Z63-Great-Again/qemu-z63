// SPDX-License-Identifier: GPL-2.0-or-later
#include "hw/arm/nikon-z63-internal.h"

bool z63_nand_known(hwaddr off)
{
    for (unsigned i = 0; i < ARRAY_SIZE(z63_nand_offsets); i++) {
        if (z63_nand_offsets[i] == off) {
            return true;
        }
    }
    return false;
}

void z63_nand_update_irq(Z63Nand *n)
{
    uint32_t *r = n->regs;
    bool level = (r[Z63_NAND_INTR_ENABLE / 4] & Z63_NAND_INTR_EN) &&
        ((r[Z63_NAND_TRD_COMP / 4] & 1) ||
         (r[Z63_NAND_TRD_ERR / 4] & r[Z63_NAND_TRD_ERR_EN / 4]) ||
         (r[Z63_NAND_TRD_TO / 4] & r[Z63_NAND_TRD_TO_EN / 4]) ||
         (r[Z63_NAND_INTR_STATUS / 4] & r[Z63_NAND_INTR_ENABLE / 4] &
          ~Z63_NAND_INTR_EN));

    z63_set_irq(n->irq, level, "nand");
}

uint8_t *z63_nand_page(Z63Nand *n, uint32_t row, bool alloc)
{
    unsigned blk = row / Z63_NAND_PPB;

    if (!n->block[blk]) {
        if (!alloc) {
            return NULL;
        }
        n->block[blk] = g_malloc(Z63_NAND_BLOCK);
        memset(n->block[blk], 0xff, Z63_NAND_BLOCK);
    }
    return n->block[blk] + (row % Z63_NAND_PPB) * Z63_NAND_PAGE;
}

#ifdef _WIN32
ssize_t pwrite(int fd, const void *buf, size_t count, int64_t offset)
{
    if (_lseeki64(fd, offset, SEEK_SET) < 0) {
        return -1;
    }
    return write(fd, buf, count);
}
#endif

#ifdef _WIN32
ssize_t pread(int fd, void *buf, size_t count, int64_t offset)
{
    if (_lseeki64(fd, offset, SEEK_SET) < 0) {
        return -1;
    }
    return read(fd, buf, count);
}
#endif

void z63_nand_writeback(Z63Nand *n, uint32_t row)
{
    uint64_t off = (uint64_t)row * Z63_NAND_PAGE;
    uint8_t *p = z63_nand_page(n, row, true);

    if (n->fd >= 0 && pwrite(n->fd, p, Z63_NAND_PAGE, off) != Z63_NAND_PAGE) {
        error_report("Z63_NAND: write-back of row 0x%x failed: %s", row,
                     strerror(errno));
    }
}

bool z63_nand_bus(uint64_t bus, unsigned len, hwaddr *pa)
{
    if (bus < Z63_NAND_BUS_DRAM ||
        bus + len > Z63_NAND_BUS_DRAM + Z63_DRAM_SIZE) {
        return false;
    }
    *pa = Z63_DRAM_BASE + (bus - Z63_NAND_BUS_DRAM);
    return true;
}

void z63_nand_first(Z63Nand *n, unsigned op, const char *what,
                           uint32_t row)
{
    if (!(n->reported[op / 32] & (1u << (op % 32)))) {
        n->reported[op / 32] |= 1u << (op % 32);
        error_report("Z63_NAND: first %s (row 0x%x). Synchronous; see "
                     "nikon-z63-nand.h.", what, row);
    }
}

bool z63_nand_transfer(Z63Nand *n, uint32_t row, bool program)
{
    uint32_t *r = n->regs;
    unsigned secs = r[Z63_NAND_TRAN_CFG_0 / 4] & 0xff;
    unsigned sec = r[Z63_NAND_TRAN_CFG_1 / 4] & 0xffff;
    unsigned last = r[Z63_NAND_TRAN_CFG_1 / 4] >> 16;
    unsigned ctrl, len;
    hwaddr pa;
    uint8_t *page;
    g_autofree uint8_t *buf = NULL;

    /* sub_40C5E738: two 1024-byte sectors, the last one longer by the
     * control data. Anything else is a layout this model has not seen. */
    if ((r[Z63_NAND_TRAN_CFG_0 / 4] >> 16) != 0 || secs == 0 ||
        secs * sec != Z63_NAND_MAIN || last < sec ||
        last - sec > Z63_NAND_SPARE - Z63_NAND_MARKER) {
        return false;
    }
    ctrl = last - sec;
    len = Z63_NAND_MAIN + ctrl;
    if (!z63_nand_bus(r[Z63_NAND_CMD_REG2 / 4], len, &pa)) {
        return false;
    }
    buf = g_malloc(len);
    if (program) {
        page = z63_nand_page(n, row, true);
        cpu_physical_memory_read(pa, buf, len);
        /* Programming only clears bits; a page is set back to 1s by erase. */
        for (unsigned i = 0; i < Z63_NAND_MAIN; i++) {
            page[i] &= buf[i];
        }
        for (unsigned i = 0; i < ctrl; i++) {
            page[Z63_NAND_MAIN + Z63_NAND_MARKER + i] &= buf[Z63_NAND_MAIN + i];
        }
        z63_nand_writeback(n, row);
    } else {
        page = z63_nand_page(n, row, false);
        if (page) {
            memcpy(buf, page, Z63_NAND_MAIN);
            memcpy(buf + Z63_NAND_MAIN, page + Z63_NAND_MAIN + Z63_NAND_MARKER,
                   ctrl);
        } else {
            memset(buf, 0xff, len);
        }
        cpu_physical_memory_write(pa, buf, len);
    }
    return true;
}

void z63_nand_command(Z63Nand *n, uint32_t cmd, hwaddr off)
{
    uint32_t *r = n->regs;
    unsigned type = cmd >> 30, thread = (cmd >> 24) & 0xf;
    unsigned op = (cmd >> 8) & 0xff, count = (cmd & 0xff) + 1;
    uint32_t reg1 = r[Z63_NAND_CMD_REG1 / 4];
    uint32_t row = reg1 & 0xffffff;
    unsigned chip = reg1 >> 24;
    bool ok = true;

    /* One thread and one chip are all the firmware uses (header). */
    if (type != 1 || thread != 0 || count != 1) {
        z63_stop_write("NAND (command)", Z63_NAND_BASE + off, 4, cmd);
        return;
    }
    switch (op) {
    case 0x01:                                  /* SET FEATURES */
        n->features[reg1 & 0xff] = r[Z63_NAND_CMD_REG2 / 4];
        z63_nand_first(n, op, "SET FEATURES", row);
        break;
    case 0x11:                                  /* RESET */
        ok = chip == 0;
        z63_nand_first(n, op, "RESET", row);
        break;
    case 0x10:                                  /* ERASE */
        ok = chip == 0 && row % Z63_NAND_PPB == 0 &&
             row / Z63_NAND_PPB < Z63_NAND_BLOCKS;
        if (ok) {
            unsigned blk = row / Z63_NAND_PPB;

            g_free(n->block[blk]);
            n->block[blk] = NULL;
            if (n->fd >= 0) {
                g_autofree uint8_t *erased = g_malloc(Z63_NAND_BLOCK);

                memset(erased, 0xff, Z63_NAND_BLOCK);
                if (pwrite(n->fd, erased, Z63_NAND_BLOCK,
                           (off_t)blk * Z63_NAND_BLOCK) != Z63_NAND_BLOCK) {
                    error_report("Z63_NAND: write-back of block %u failed: "
                                 "%s", blk, strerror(errno));
                }
            }
        }
        z63_nand_first(n, op, "ERASE", row);
        break;
    case 0x21:                                  /* PROGRAM */
    case 0x22:                                  /* READ */
        ok = chip == 0 && row < Z63_NAND_BLOCKS * Z63_NAND_PPB &&
             (cmd & Z63_NAND_CMD_DMA) &&
             z63_nand_transfer(n, row, op == 0x21);
        z63_nand_first(n, op, op == 0x21 ? "PROGRAM" : "READ", row);
        break;
    default:
        ok = false;
        break;
    }
    if (!ok) {
        z63_stop_write("NAND (command)", Z63_NAND_BASE + off, 4, cmd);
        return;
    }
    r[Z63_NAND_CMD_STATUS / 4] = Z63_NAND_CS_COMP;
    if (cmd & Z63_NAND_CMD_INT) {
        r[Z63_NAND_TRD_COMP / 4] |= 1u << thread;
        z63_nand_update_irq(n);
    }
}

uint64_t z63_nand_read(void *opaque, hwaddr off, unsigned size)
{
    Z63Nand *n = opaque;

    if (size != 4 || (off & 3) || !z63_nand_known(off)) {
        z63_stop_read("NAND", Z63_NAND_BASE + off, size);
        return 0;
    }
    switch (off) {
    case Z63_NAND_CTRL_STATUS:
        return Z63_NAND_INIT_COMP;      /* initialised, never busy */
    case Z63_NAND_TRD_STATUS:
        return 0;                       /* commands complete at once */
    case Z63_NAND_IDS:
        return 0x98 | (0xf1 << 16);     /* [7:0] maker, [23:16] device */
    case Z63_NAND_DEV_TYPE:
        return 1u << 30;                /* ONFI: `>> 30 == 1`, 0x40c5e0b4 */
    case Z63_NAND_DEV_FEAT:
    case Z63_NAND_DEV_81C:
        return 0;
    case Z63_NAND_DEV_BLOCKS:
        return Z63_NAND_BLOCKS;         /* per LUN */
    case Z63_NAND_DLL_PHY:
        return n->regs[off / 4] & ~Z63_NAND_DLL_REQ;
    default:
        return n->regs[off / 4];
    }
}

void z63_nand_write(void *opaque, hwaddr off, uint64_t value,
                           unsigned size)
{
    Z63Nand *n = opaque;

    if (size != 4 || (off & 3) || !z63_nand_known(off)) {
        z63_stop_write("NAND", Z63_NAND_BASE + off, size, value);
        return;
    }
    switch (off) {
    case Z63_NAND_CTRL_STATUS:
    case Z63_NAND_TRD_STATUS:
    case Z63_NAND_CMD_STATUS:
    case Z63_NAND_IDS:
    case Z63_NAND_DEV_TYPE:
    case Z63_NAND_DEV_FEAT:
    case Z63_NAND_DEV_BLOCKS:
    case Z63_NAND_DEV_81C:
        /* The driver only reads these; a write is news. */
        z63_stop_write("NAND (read-only)", Z63_NAND_BASE + off, size, value);
        return;
    case Z63_NAND_INTR_STATUS:
    case Z63_NAND_TRD_ERR:
    case Z63_NAND_TRD_COMP:
    case Z63_NAND_TRD_TO:
        /* Write one to clear: the ISR writes back what it read. */
        n->regs[off / 4] &= ~(uint32_t)value;
        z63_nand_update_irq(n);
        return;
    case Z63_NAND_CMD_REG0:
        n->regs[off / 4] = value;
        z63_nand_command(n, value, off);
        return;
    default:
        n->regs[off / 4] = value;
        if (off == Z63_NAND_INTR_ENABLE || off == Z63_NAND_TRD_ERR_EN ||
            off == Z63_NAND_TRD_TO_EN) {
            z63_nand_update_irq(n);
        }
        return;
    }
}

void z63_nand_open(Z63Nand *n, const char *path)
{
    struct stat st;
    int fd = qemu_open_old(path, O_RDWR | O_CREAT | O_BINARY, 0644);

    if (fd < 0 || fstat(fd, &st) < 0) {
        error_report("Z63: cannot open NAND image '%s': %s", path,
                     strerror(errno));
        exit(1);
    }
    if (st.st_size == 0) {
        g_autofree uint8_t *erased = g_malloc(Z63_NAND_BLOCK);

        memset(erased, 0xff, Z63_NAND_BLOCK);
        for (unsigned b = 0; b < Z63_NAND_BLOCKS; b++) {
            if (pwrite(fd, erased, Z63_NAND_BLOCK,
                       (off_t)b * Z63_NAND_BLOCK) != Z63_NAND_BLOCK) {
                error_report("Z63: cannot initialise NAND image '%s': %s",
                             path, strerror(errno));
                exit(1);
            }
        }
        error_report("Z63: NAND image '%s' created, erased (0x%" PRIx64
                     " bytes; layout in nikon-z63-nand.h)", path,
                     Z63_NAND_CHIP);
    } else if ((uint64_t)st.st_size != Z63_NAND_CHIP) {
        error_report("Z63: NAND image '%s' is %" PRId64 " bytes; this chip "
                     "is 0x%" PRIx64 " (1024 blocks x 64 pages x 2112)",
                     path, (int64_t)st.st_size, Z63_NAND_CHIP);
        exit(1);
    } else {
        g_autofree uint8_t *buf = g_malloc(Z63_NAND_BLOCK);
        unsigned used = 0;

        for (unsigned b = 0; b < Z63_NAND_BLOCKS; b++) {
            bool erased = true;

            if (pread(fd, buf, Z63_NAND_BLOCK,
                      (off_t)b * Z63_NAND_BLOCK) != Z63_NAND_BLOCK) {
                error_report("Z63: cannot read NAND image '%s': %s", path,
                             strerror(errno));
                exit(1);
            }
            for (unsigned i = 0; i < Z63_NAND_BLOCK && erased; i++) {
                erased = buf[i] == 0xff;
            }
            if (!erased) {
                n->block[b] = g_memdup2(buf, Z63_NAND_BLOCK);
                used++;
            }
        }
        error_report("Z63: NAND image '%s': %u of %u blocks hold data", path,
                     used, Z63_NAND_BLOCKS);
    }
    n->fd = fd;
}

void z63_nand_init(Object *owner, MemoryRegion *sysmem,
                          DeviceState *gic, Z63Nand *n, const char *path)
{
    n->fd = -1;
    n->irq = qdev_get_gpio_in(gic, Z63_GIC_SPI(Z63_SPI_EXS_NF));
    /* Discovered geometry, writable (sub_40C5E028 would override it):
     * [15:0] pages per block, [23:20] LUNs; [15:0] main, [31:16] spare. */
    n->regs[Z63_NAND_DEV_LAYOUT / 4] = Z63_NAND_PPB | (1u << 20);
    n->regs[Z63_NAND_DEV_AREAS / 4] = Z63_NAND_MAIN | (Z63_NAND_SPARE << 16);
    if (path) {
        z63_nand_open(n, path);
    }
    memory_region_init_io(&n->mr, owner, &z63_nand_ops, n, "NAND",
                          Z63_NAND_SIZE);
    memory_region_add_subregion(sysmem, Z63_NAND_BASE, &n->mr);
}
