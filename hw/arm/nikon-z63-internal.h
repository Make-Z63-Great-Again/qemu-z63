/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef HW_ARM_NIKON_Z63_INTERNAL_PUBLIC_H
#define HW_ARM_NIKON_Z63_INTERNAL_PUBLIC_H

// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Nikon Z 6III (EXPEED 7) research machine — RTOS side bring-up.
 *
 * TCG-only. Boots the decrypted factory RTOS image ("eg"), which starts at
 * EL3 and drops to EL1 by itself, so rvbar is pointed straight at its entry.
 *
 * The address plan below is not inferred from other bodies: it comes from
 * this project's own analysis (docs/knowledge/z63-memory-map.md,
 * analysis/rtos/00-topology.md) and the Z 6III Linux device trees
 * (analysis/linux/10-devicetree.md):
 *
 *   0x0A00000000  DRAM base (PHYS_OFFSET on the Linux side)
 *   0x0A00000000  RTOS private area (120 MiB)
 *   0x0A07800000  Linux RAM start (not used by this machine yet)
 *   0x40000000    RTOS image window (boot header; module lands at 0x40160000)
 *   0x0821F000    boot mailbox (secondary-core entry points)
 *   0x0D000000    GICv3 distributor
 *   0x0D080000    GICv3 redistributor (four 0x20000 frames, CPU3 at 0x0D0E0000)
 *   0x0D154000    CPU release controller
 *   0x0F000000    nkj-uart console (register map from Nikon's own driver)
 *   0x155C0000    main DMA, bank 0 (banks at 0x15600000, 0x15680000)
 *
 * Everything outside an explicitly modeled region is an "unmodeled" trap:
 * the access is logged with its PC and the VM stops instead of inventing a
 * device response. Iterating on those stops is the modeling workflow.
 */
#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qapi/error.h"
#include "ui/console.h"
#include "ui/input.h"
#include "qapi/visitor.h"
#include "qemu/cutils.h"
#include "qemu/error-report.h"
#include "system/reset.h"
#include "system/runstate.h"
#include "target/arm/arm-powerctl.h"
#include "hw/boards.h"
#include "hw/arm/machines-qom.h"
#include "hw/arm/boot.h"
#include "hw/loader.h"
#include "hw/intc/arm_gicv3.h"
#include "hw/qdev-properties.h"
#include "hw/irq.h"
#include "qobject/qlist.h"
#include "chardev/char-fe.h"
#include "system/system.h"
#include "target/arm/cpu.h"
#include "target/arm/gtimer.h"
/* Only for the LI payload's device tree, which ships as an FDT inside the
 * container and has to be patched before it is handed to Linux. QEMU's own
 * system/device_tree.c includes it the same way, and CONFIG_FDT is set in
 * this build (verified in build/config-host.h). */
#include <libfdt.h>

#define TYPE_NIKON_Z63 MACHINE_TYPE_NAME("nikon-z63")
#define NIKON_Z63(obj) OBJECT_CHECK(NikonZ63State, (obj), TYPE_NIKON_Z63)

/* Virtual SoC identity defaults. These are declared board choices, not
 * values measured from this body -- see the note above z63_top_read. The
 * revision nibble is 1 so the BSP variant path ((id >> 28) - 1) stores a
 * plausible variant and the identity getter takes its revision < 3
 * selector branch; neither is asserted to be what real silicon reports. */
#define Z63_SOC_REVISION_DEFAULT 1
#define Z63_SOC_CHIP_ID_DEFAULT  0

/* Physical layout (real values, see header comment) */
#define Z63_GIC_DIST_BASE   0x0D000000ULL
/* Redistributor base from the runtime dump's per-CPU pointer table at
 * 0x40164000: four 0x20000 frames starting at 0xd080000, so CPU3's frame
 * lands at 0xd0e0000 -- which is the base the Linux DTB reports (Linux runs
 * on CPU3). The EL3 boot code wakes CPU3's SGI frame at 0xd140000. */
#define Z63_GIC_REDIST_BASE 0x0D080000ULL
#define Z63_NUM_CPU         4
/* num-irq = internal(32) + SPI lines, a multiple of 32. The image's own
 * interrupt-name table (nikon-z63-spi.h) runs to SPI 278 (VMAP, INTID 310);
 * the Linux DTB only reaches 216, which is what 256 was sized from, and
 * that left the capture blocks' lines (MIPU 0x10d, MVD 0x134, ...) past
 * the SPI range, where QEMU takes a line for a PPI and asserts on it. */
#define Z63_GIC_NUM_IRQ     320

/* GIC GPIO line arithmetic. QEMU's gicv3_set_irq (hw/intc/arm_gicv3.c)
 * gives the layout itself:
 *
 *     [0..N-1]        SPI, delivered as INTID line + 32
 *     [N..N+31]       PPI/SGI for CPU 0
 *     [N+32..N+63]    PPI/SGI for CPU 1   ...
 *
 * with N = num-irq - GIC_INTERNAL, i.e. 320 - 32 = 288 here. So an SPI n
 * is line n (not n + 32), and a PPI p of CPU i is line N + i * 32 + p.
 *
 * Both of those were wrong until a WFI deadlock exposed them: the boot
 * armed the virtual timer at 40179df0 and then every CPU sat in the idle
 * loop forever, because PPI 27 was being delivered on line 59 -- SPI 27,
 * a line nothing raises -- instead of line N + i * 32 + 27. The UART
 * SPI was wrong the same way, off by 32. */
#define Z63_GIC_INTERNAL    32
#define Z63_GIC_SPI(irq)    (irq)
#define Z63_GIC_PPI(cpu, ppi) \
    ((Z63_GIC_NUM_IRQ - Z63_GIC_INTERNAL) + (cpu) * Z63_GIC_INTERNAL + (ppi))

#define Z63_UART_BASE       0x0F000000ULL
#define Z63_UART_SIZE       0x1000
/* The device tree gives serial@f000000 two interrupts, <0 0xAD 4> and
 * <0 0xB0 4>, which is SPI 173 and SPI 176. Nikon's driver requests them
 * as the port's rx irq and tx irq in that order, and the Z8 project's
 * verified Linux /proc/interrupts shows the same pair as INTID 205
 * nkj-uart-rx and INTID 208 nkj-uart-tx (INTID = SPI + 32). */
#define Z63_UART_IRQ_SPI    173  /* RX */
#define Z63_UART_TX_IRQ_SPI 176  /* TX */
#define Z63_UART_PORT_SIZE  0x10 /* UART_PORT_SIZE in the official driver */
/*
 * Three ports, 0x10 apart. The count is the firmware's own: its interrupt
 * name table at rodata 0x41847000 holds UART_0_RX, UART_1_RX, UART_2_RX at
 * SPI 173-175 and UART_0_TX, UART_1_TX, UART_2_TX at 176-178, and nothing
 * for a fourth. The region table gives the band 0x0f000000-0x0f200000.
 *
 * This model used to assert "UART_NR is 1: there is exactly one port, and
 * the firmware's uart_init only ever touches it". The machine falsified it:
 * sub_40C1A604 takes a second port's base out of a descriptor and brings it
 * up -- read-modify-write of the 16-bit UA_FIFO_CONTROL at +0x0c, then
 * UA_CONTROL bit 7, then UA_MODE bit 0 -- which stopped on 0x0f00001c, port
 * 1's +0x0c. The old claim came from the Linux driver's UART_NR, which says
 * how many ports Linux uses, not how many the SoC has.
 */
#define Z63_UART_PORTS      3
#define Z63_UART_RX_FIFO    128  /* the driver's declared fifosize */

/* Boot mailbox: the RTOS writes a 0x0400a151 block here describing each
 * secondary core's entry point, then rings the release controller. The
 * guest itself revealed the layout during boot (magic at +0xfc0, entries at
 * +0xfd8 + (cpu-1)*8) and the Z8 sibling machine models the same 4 KiB page. */
#define Z63_MAILBOX_BASE    0x0821F000ULL
#define Z63_MAILBOX_SIZE    0x1000
#define Z63_BOOT_MAGIC      0x0400A151
#define Z63_MAILBOX_MAGIC   (Z63_MAILBOX_BASE + 0xFC0)
#define Z63_MAILBOX_ENTRY   (Z63_MAILBOX_BASE + 0xFD8)

/* The 0x0820_0000 region: a service page the image does not contain.
 *
 * Once the GIC wiring below was fixed the boot ran far enough to call into
 * 0x08201000, which this machine does not map, and stopped on the fetch.
 * Six veneers in the whole 88 MB module build an address in that region, and
 * all six land in the one page 0x08201000..0x08201fff:
 *
 *   41668468  -> 082012f4      416684d0  -> 08201000
 *   416684a8  -> 08201350      416684e0  -> 082013e0
 *   416684f0  -> 0820102c      41668560  -> 082013f8
 *
 * each of them `adrp x16, #0x8201000 ; add x16, x16, #imm ; br x16`. That is
 * the shape of a call into a fixed service block, not of a relocation.
 *
 * The block is real: the image's own SOLID memory-region table at
 * 0x455c3810 declares [0x08201000, 0x08202000), and 0x455c3830 declares
 * [0x0821e000, 0x0821f000) -- the page below the boot mailbox above. The
 * region-name table next to it (image 0x455c39a8) is the SOLID list
 * OCROM / WorkSRAM / PCIe_mem / CoreSight / SNAP / PERI / UART / DDR / NoC /
 * ISP_APB / ... / EXS / DSP / LOADER / SOLID / SNOR_USER / CSRAM / ... /
 * SUB_PROC / ...
 *
 * But nothing in the image ever populates it. A store there would trap --
 * the region is unmapped -- and no such trap occurred; a read there would
 * trap too, and none occurred before the branch; and the main DMA engine,
 * the one silent writer, performed zero transfers for the whole boot. So
 * the contents come from a stage that runs before `eg`, which is the same
 * boot ROM already documented at Z63_CPU_TABLE_ADDR below.
 *
 * Unmapped is therefore the honest model: the page stays as it is and the
 * boot stops there. Mapping it as RAM would only move the stop to the first
 * instruction of whatever zeros happened to be there.
 *
 * What the boot is doing when it gets there, traced afterwards from three
 * QEMU runs. `-d exec` over the whole boot shows 41668468 executed exactly
 * once, as the last branch before the stop, and its caller is the method at
 * 0x40d70a54 reached through a `blr` from 0x40d6fbd8. That method is short:
 *
 *   add x0, sp, #0xc ; bl 0x40188e90      read a per-CPU/per-die value
 *   w0 = 0x0003000f  ; bl 0x40c012f8      config lookup: 0x40c012f8 indexes
 *                                         a table pointed at by 0xa02c2f350
 *                                         with (id - 0x30000), so 0x3000f is
 *                                         entry 15 of a config table
 *   bl 0x4018c198                         consume both values
 *   loop 313 times calling 0x40c0a0c4     a delay
 *   cmp w19, #1 ; msr daifset, #3         mask IRQ/FIQ
 *   bl 0x41668468 if w19 == 1, else 0x416684a8
 *
 * So this is the reset/shutdown half of the pair: a delay, interrupts off, and
 * a call into the ROM page. It is not an init path that wandered off.
 *
 * Where the argument comes from. 0x40d6fbd8 sits inside a small dispatcher at
 * 0x40d6fb64, which walks a table of 0x308-byte records:
 *
 *   x25 = 0x4408d798 + phase * 0x100
 *   for (x24 = 0; x24 != 7; x24++) {
 *       for (x23 = 0; x23 != 0x100; x23 += 8)      // 32 callbacks per record
 *           if (x25[x23]) x25[x23](phase);         // w0 = phase
 *       x25 += 0x308;
 *   }
 *
 * Each record is 0x100 bytes of callback slots, 0x200 of other data, and a
 * name pointer at +0x300. The seven names are PreparePhase, DataReadPhase,
 * FastbootPhase, ReleasePhase, NonReleasePhase and WaitShutdownPhase twice
 * (the last two share the string "NonReleasePhase" at 0x4408edbb; ReleasePhase
 * is the same address + 3, which is GCC suffix merging, not a second string).
 * The reset method is slot 0 of channel 6, the WaitShutdownPhase channel, for
 * phase 1 and phase 2; phase 0's channel 6 holds 0x40d709fc instead, which is
 * a near-copy of 0x40d70a54 ending in a different veneer. Channel 5 is the
 * other WaitShutdownPhase and reaches 0x416684d0. Every veneer in the page is
 * therefore a different ROM shutdown service, and the page is the reset
 * service block, not a register bank.
 *
 * All three running CPUs reach it, each with its own phase:
 *
 *   -d cpu -dfilter 0x40d6fb64+0x10 gives, at 0x40d6fb64's entry,
 *   CPU1 X00=1, CPU2 X00=2, CPU0 X00=0, and X01 = the target address in all
 *   three, which is the signature of `br x1` rather than a `bl`. So the three
 *   CPUs independently enter the same dispatcher with phases 0, 1 and 2, and
 *   CPU1 finishes its walk first: it reaches channel 6 with w19 == 1, takes the
 *   313-iteration delay, masks interrupts, calls 0x41668468, and the machine
 *   stops on the fetch at 0x082012f4. The other two CPUs are still part-way
 *   through their walks when the machine stops.
 *
 * That last point is the one worth carrying forward: the stop is not a device
 * that failed to answer during init. The image reached a deliberate, orderly,
 * system-wide shutdown -- delay, `daifset #3`, ROM reset call -- executed by
 * every CPU at once, gated on a config value read through 0x40c012f8. Whether
 * that shutdown is this stage's designed terminus (hand back to the ROM to
 * boot the next stage, which this machine does not supply) or the result of a
 * condition still mis-modelled is the open question; the config id 0x0003000f
 * and the value 0x40d70a54 passes to 0x4018c198 are where to look next. */

/* CPU release controller (Z8 sibling: "cpu-release" at 0x0d154000).
 *   +0x044 status: bit N set once CPU N has been released
 *   +0x244 write 1<<N to release CPU N, reading the mailbox above
 *   +0x248 clock control: plain storage (the GPU helper read-modify-writes it) */
#define Z63_RELEASE_BASE    0x0D154000ULL
#define Z63_RELEASE_SIZE    0x400
#define Z63_CPUSTAT_BASE    0x0C86A000ULL /* the cores' WFI status page */
#define Z63_CPUSTAT_SIZE    0x1000

#define Z63_IMAGE_WINDOW_BASE 0x40000000ULL /* RTOS image window (boot header) */
#define Z63_IMAGE_WINDOW_SIZE (128 * MiB)   /* header declares 0x08200000 */
/* The eg module itself is loaded at 0x40160000, not at the window base: the
 * runtime dump has the boot header at 0x40000000 and is byte-identical to the
 * factory module from 0x40160000 onward (verified: 65536/65536 bytes of the
 * first 64 KiB match). The header names 0x40160000 as its load/entry address
 * (three times), so the module is linked for that base and self-references
 * depend on it. */
#define Z63_IMAGE_LOAD_BASE  0x40160000ULL

/*
 * Where the loader leaves the image in DRAM.
 *
 * The firmware's *initial* translation tables do not map all of its text
 * flat. Three windows of it are mapped into DRAM off a base 0xa15c00000,
 * and the tables say so before any firmware code installs them: walking
 * TTBR0_EL1 (0xa04f08000, TCR 0x280193519 -- 4 KiB granule, T0SZ 25) on a
 * running machine gives, inside 0x40000000-0x451f8fff,
 *
 *     0x40000000-0x40167fff   identity
 *     0x40168000-0x40194fff   -> PA 0xa17200000      0x2d000
 *     0x40195000-0x40bfffff   identity
 *     0x40c00000-0x417fffff   -> PA 0xa16600000     0xc00000
 *     0x41800000-0x451f8fff   identity
 *
 * `sub_41189490`, which installs exactly these three windows, and
 * `sub_411893F8`, which bulk-copies 0x182b000 bytes from VA 0x40200000 into
 * the base, are never executed on the way to this state -- so the mapping
 * is the starting condition and the image is *expected to already be in
 * DRAM*. That is the loader's doing: its strings include "Program Load to
 * 0x" next to the serial-NOR and card read paths.
 *
 * The content rule is not guessed. The firmware re-copies the first window
 * itself -- `sub_411896D8` calls memcpy(0xa17200000, 0x40168000, 0x2d000)
 * at 0x4163aa38 -- and a dump of that DRAM afterwards is 45/45 pages
 * byte-identical to the image at the same VA. So each window holds the
 * image's own bytes for its VA, and that is what this places.
 *
 * Declared choice: that the real loader wrote these three windows and
 * nothing else of the image into DRAM. What is unmeasured is whether it
 * also placed the rest (the identity-mapped span needs no copy, so the
 * machine cannot tell) and what it left in the 0xa15c00000+0xa00000 gap
 * below the second window. Turn this off with -machine image-in-dram=off
 * to get the previous behaviour, in which those windows read as zeros and
 * every branch into them fetches 0x00000000.
 */
typedef struct Z63ImagePlacement {
    uint64_t va;        /* the image VA the window covers */
    uint64_t len;
    uint64_t pa;        /* where the firmware's tables expect to find it */
} Z63ImagePlacement;
extern const Z63ImagePlacement z63_image_in_dram[3];
#define Z63_IMAGE_ENTRY      Z63_IMAGE_LOAD_BASE
#define Z63_BOOT_HEADER      Z63_IMAGE_WINDOW_BASE

/* DRAM. The size is not guessed: the RTOS builds its memory-region
 * descriptors at 40caa5fc, and that list gives this window twice, in two
 * groups of four, each group naming 0xa00000000 and 0xa20000000 with a
 * size of 0x20000000:
 *
 *   id 12: base a00000000 size 20000000     id 18: same base and size
 *   id 13: base a20000000 size 20000000     id 19: same base and size
 *   id 14: base 800000000 size 20000000     id 1a: same base and size
 *   id 15: base 860000000 size 20000000     id 1b: same base and size
 *
 * The two 0xa00000000 entries are why this is 1 GiB and not 512 MiB. The
 * 0x800000000 pair is a second, 8 GiB-spaced view of the same memory; no
 * access through it has been observed, so it is deliberately NOT mapped --
 * reaching it should stop and say so rather than quietly alias. */
/*
 * DSP local memory, 0x1b000000-0x1b800000.
 *
 * The crank stopped on sequential writes 0x1b200000, +4, +8 ... all from
 * pc 0x04163aa38, which is the image's memcpy -- the firmware is copying a
 * block in, which is what loading a DSP looks like. The driver cluster
 * 0x40c2dee0-0x40c2e340 names 0x1b000000 and 0x1b200000 as bases but an
 * offset scan finds only +0x000 at either, while the third base it names,
 * 0x1b800000, has a real eleven-register file (nikon-z63-dsp1b80.h). A base
 * with no register offsets that memcpy writes through is memory.
 *
 * Declared choice: the extent. 0x1b000000 is where the firmware's own
 * region table starts DSP, and 0x1b800000 is the next base this driver
 * names, so that is the span used here. Nothing measures the real size, and
 * nothing here knows whether this is one memory or two (the two bases are
 * 2 MiB apart). The cost of the choice is specific: .data also holds
 * 0x1b110000 and 0x1b1b0000, which fall inside this span -- if those are
 * registers rather than memory, this RAM hides them instead of stopping,
 * so they are the first thing to suspect if the DSP misbehaves.
 */
#define Z63_DSPMEM_BASE     0x1B000000ULL
#define Z63_DSPMEM_SIZE     0x00800000
extern const hwaddr z63_dspmem_more[3];

#define Z63_DRAM_BASE       0xA00000000ULL
#define Z63_DRAM_SIZE       (1024 * MiB)

/* ------------------------------------------------------------------ */
/* Where the LI (Linux) payload goes                                  */
/*                                                                    */
/* Not a guess: the running image's own SOLID region table at         */
/* 0x455C3810 declares its Linux window, and the container's device   */
/* tree declares the same window. See z63_load_li for the full        */
/* derivation, including why the kernel, the initramfs and the device */
/* tree are placed in this order and why nothing here overlaps         */
/* share_mem.                                                          */
/* ------------------------------------------------------------------ */
#define Z63_LI_KERNEL_ADDR  0x0A07800000ULL  /* base of the Linux window */
#define Z63_LI_DTB_ADDR     0x0A08000000ULL  /* 32 MiB up, 2 MiB aligned */
#define Z63_LI_DTB_RESERVE  0x40000          /* room for the patched tree */
#define Z63_LI_INITRD_ADDR  0x0A09000000ULL  /* above the device tree */
#define Z63_LI_BLOCK_SHIFT  11               /* container blocks are 0x800 */

/*
 * share_mem, and why the Linux hand-off waits for it.
 *
 * The RTOS and the camera application talk through a reserved DRAM window
 * the device tree calls `share_mem`. The RTOS builds a named-object
 * directory at its base, and the application attaches to it by checking
 * for the header: `sub_405B08` in LaMainApp does
 * `memcmp(page + 8, "MASTER", 7)` and returns NULL on mismatch, at which
 * point `CIpcPorting_Initialize` prints `...[105], error.` and the whole
 * IPC layer is dead for that run. No IPC means no display mode set, no
 * menus, nothing.
 *
 * On the body the RTOS boots first and has published the directory long
 * before Linux userspace exists. Here the stand-in used to start Linux at
 * machine reset, so Linux -- which reaches userspace in about 3 seconds --
 * always lost the race against an emulated RTOS that needs tens of
 * seconds. Measured: the error appears at 3.1 s, and killing LaMainApp and
 * re-running it after the RTOS is up makes the error disappear entirely.
 *
 * So the hand-off now waits for the firmware's own signal: the appearance
 * of that header. This is still a stand-in for whatever the body really
 * does, but it is ordered by the firmware's progress instead of by machine
 * reset, which is the part that was wrong.
 *
 * The address is the device tree's: /reserved-memory/share_mem, which the
 * li container carries and which a running body confirms at
 * 0xA14C00000. -machine li-wait-ipc=off restores the old immediate
 * hand-off.
 */
#define Z63_SHARE_MEM_BASE  0x0A14C00000ULL
#define Z63_SHARE_MEM_POLL_NS  (10 * 1000 * 1000)   /* 10 ms */

/* The EL3 boot code dereferences a per-CPU pointer table at this address
 * (ldr x9, [0x40164000 + cpu*8]) to find each redistributor's TYPER, then
 * zeroes word 0 there to clear ProcessorSleep. The boot ROM patches the table
 * in after copying the image; the module's own bytes at that offset are
 * unrelated. */
#define Z63_CPU_TABLE_ADDR  0x40164000ULL

/* ------------------------------------------------------------------ */
/* Main DMA ("resources 17a..17f" on the Z8 sibling)                   */
/*                                                                    */
/* Three banks of two channels, channel stride 0x80. Found by trapping */
/* the first unmodeled access during boot: the EL3 code at 0x40160c38 */
/* (fill) and 0x40160b94 (copy) program it before the RTOS main entry. */
/* Register semantics were recovered from our own disassembly and then */
/* matched against the independent Z8 work (n-research,              */
/* z8-qemu/docs/native-main-dma.md), which documents the same protocol */
/* register for register -- including the completion status at +0x08.  */
/*                                                                    */
/*   +00 channel control (write 0 = reset, +10 <- 2 when idle)        */
/*   +04 IRQ mask, +08 IRQ/completion status (bit0 set when finished) */
/*   +14 transfer mode: 0x20 = copy, 0x21 = fill                       */
/*   +18 fill byte (copy requires 0)                                  */
/*   +1c source pitch, +20 destination pitch (bytes per row)          */
/*   +24 row bytes (0 encodes 0x8000), +28 row count (0 encodes 0x4000)*/
/*   +30/+34 source address low 32 / high 4 bits (copy only)          */
/*   +38/+3c destination address low 32 / high 4 bits                 */
/*   +10 write 1 = start                                              */
/* ------------------------------------------------------------------ */

#define Z63_DMA_BANKS       3
#define Z63_DMA_CHANNELS    (Z63_DMA_BANKS * 2)
#define Z63_DMA_BANK_SIZE   0x100 /* two channels of 0x80 */
#define Z63_DMA_CH_STRIDE   0x80
#define Z63_DMA_MAX_SPAN    (64 * MiB)

/* Pin configuration block ("gpio-top"): five banks of 16-bit registers. */
#define Z63_GPIO_TOP_BASE   0x0D151000ULL
#define Z63_GPIO_BANKS      5
#define Z63_GPIO_WORDS      25 /* registers 0x00..0x60 in each bank */

/* TOP block: identity word at offset 0, configuration words above it. */
#define Z63_TOP_BASE        0x0D150000ULL
#define Z63_TOP_SIZE        0x250

/* Clock/power configuration bank (CGN in the Linux DTB). */
#define Z63_CGN_BASE        0x0D152000ULL
#define Z63_CGN_SIZE        0x100

/* Peripheral control words, 0x00..0x24. */
#define Z63_PCTL_BASE       0x0D150300ULL
#define Z63_PCTL_WORDS      10

/* Configuration sequencer at 0x0d158000. */
#define Z63_SEQ_BASE        0x0D158000ULL
#define Z63_SEQ_SIZE        0x0A0

/* Identification/diagnostic block at 0x0d153000. */
#define Z63_ID_BASE         0x0D153000ULL
#define Z63_ID_SIZE         0x44

/* Configuration bank at 0x0d157000. */
#define Z63_CFG7_BASE       0x0D157000ULL
#define Z63_CFG7_SIZE       0x800

/* SPI controller at 0x0e700000, one 0x100 window per chip select. */
#define Z63_SPI_BASE        0x0E700000ULL
#define Z63_SPI_STRIDE      0x100
#define Z63_SPI_INST        12


/* Three flat register windows in 0x0e000000..0x0e210000. Each is sized to
 * the span the firmware's own bases bound: E0 by the six bases 0x0e000000 +
 * n*0x1000, E1 by the three bases 0x0e100000 + n*0x10000, E2 by the six
 * bases 0x0e200000 + n*0x100. */
#define Z63_EMIO_E0_BASE    0x0E000000ULL
#define Z63_EMIO_E0_SIZE    0x6000
#define Z63_EMIO_E1_BASE    0x0E100000ULL
#define Z63_EMIO_E1_SIZE    0x30000
#define Z63_EMIO_E2_BASE    0x0E200000ULL
#define Z63_EMIO_E2_SIZE    0x600

/* Two-instance register bank pair at 0x0c850000 and 0x16808000.
 *
 * 40c1b454 is the ninth call of the driver-init chain at 40c13f98. It sets
 * bit 28 of both banks and then walks eight DRAM descriptors at
 * 0x0a0280d388 (0x40 bytes each):
 *
 *   x8  = 0x0c850000  ldr w9, [x8]  ; orr w9, w9, #0x10000000 ; str w9, [x8]
 *   x10 = 0x16808000  ldr w8, [x10] ; orr w8, w8, #0x10000000 ; str w8, [x10]
 *
 * 40c1b598(w0, w1) and 40c1b5d0(w0, w1) reach the same pair through a csel
 * and set a single bit of the same word:
 *
 *   base = (w0 == 0) ? 0x0c850000 : 0x16808000
 *   *(u32 *)base = bfi(*(u32 *)base, w1, 24, 1)     -- bit 24
 *   *(u32 *)base = bfi(*(u32 *)base, w1, 20, 1)     -- bit 20
 *
 * So the two addresses are two instances of one bank, chosen by an index,
 * and the bank's first word carries bit 28 plus at least two bits written
 * by dedicated setters. No meaning is claimed for any of those bits.
 *
 * The per-channel registers sit at 0x0c850010 + n * 0x30, n = 0..7, and
 * 40c1b398 shows that they too are per-instance: it enters with
 * x21 = 0x0c850010, advances x21 by 0x30 and its descriptor cursor by 0x40
 * for eight iterations, and stores the resulting address into descriptor
 * +8. The same function reaches 0x16808000 + n * 0x30 through the madd at
 * 40c1b3f0, which is why 0x16808000 is treated as the second instance
 * rather than as a separate block.
 *
 * What the block is has NOT been established. It is not the IPCU: both
 * device trees put the ipcu node at 0x0c851000 with a size of 0x1000, the
 * page above, and neither device tree of any of the five revisions lists
 * 0x0c850000 or 0x16808000 at all. 0x16807f00, one page below the second
 * instance, is built by 40cab650 and 40cab89c -- outside the init chain --
 * and is included because it falls in the same two pages; it is reached as
 * a base with a scaled index (add x21, x8, w0, uxtw #3), so the entries
 * below it cannot be enumerated either. Modelling therefore follows the
 * auxiliary pair: exactly what the code addresses, plain storage, and no
 * claimed semantics. */
#define Z63_PAIR_A_BASE     0x0C850000ULL
#define Z63_PAIR_A_SIZE     0x1000
#define Z63_PAIR_B_BASE     0x16807000ULL
#define Z63_PAIR_B_SIZE     0x2000
#define Z63_PAIR_INST       2

/* A flat MMIO window: accepted whole, stored word by word, and named in the
 * stop message. Used by the banks whose register offsets cannot be listed. */
typedef struct Z63Win {
    const char *name;
    uint64_t base;
    uint32_t size;
    uint32_t *words;
    MemoryRegion region;
} Z63Win;

/* Video pipeline register array at 0x14000000. */
#define Z63_VPIPE_BASE      0x14000000ULL
#define Z63_VPIPE_STRIDE    0x4000
#define Z63_VPIPE_INST      112
#define Z63_VPIPE_SIZE      ((uint64_t)Z63_VPIPE_INST * Z63_VPIPE_STRIDE)

/* Five sibling blocks at 0x11800000 + n * 0x800000. */
#define Z63_BLK_BASE        0x11800000ULL
#define Z63_BLK_STRIDE      0x800000
#define Z63_BLK_INST        5
#define Z63_BLK_WINDOW      0x10000 /* highest register seen is +0xf018 */
#define Z63_BLK_CAP         0x02c   /* capability word: tested only for zero */
#define Z63_DDR_CHANNELS    4       /* instances 0..3; 4 writes to all */

/* Driver upload window at 0x14c00000. */
#define Z63_UPK_BASE        0x14C00000ULL
#define Z63_UPK_SIZE        0x2000 /* two 0x1ac-byte tables at +0x0000/+0x1000 */

#define Z63_DMA_IRQ_MASK    0x0b
extern const hwaddr z63_dma_bases[Z63_DMA_BANKS];

#define Z63_ROM_SIZE        Z63_IMAGE_WINDOW_SIZE

#include "hw/arm/nikon-z63-spi.h"
#include "hw/arm/nikon-z63-regwindow.h"
#include "hw/arm/nikon-z63-z9lab.h"
#include "hw/arm/nikon-z63-stm32.h"
#include "hw/arm/nikon-z63-storage.h"
#include "hw/arm/nikon-z63-display.h"
#include "hw/arm/nikon-z63-scanout.h"
#include "hw/arm/nikon-z63-toplcd.h"
#include "hw/arm/nikon-z63-hdmi.h"
#include "hw/arm/nikon-z63-usb.h"
#include "hw/arm/nikon-z63-usbhost.h"
#include "hw/arm/nikon-z63-sensorif.h"
#include "hw/arm/nikon-z63-isp-apb.h"
#include "hw/arm/nikon-z63-spibus.h"
#include "hw/arm/nikon-z63-aux.h"
#include "hw/arm/nikon-z63-vpipe-ctl.h"
#include "hw/arm/nikon-z63-blkfam.h"
#include "hw/arm/nikon-z63-ispband.h"
#include "hw/arm/nikon-z63-blk1524.h"
#include "hw/arm/nikon-z63-dev1cf.h"
#include "hw/arm/nikon-z63-codec.h"
#include "hw/arm/nikon-z63-dev1cc.h"
#include "hw/arm/nikon-z63-dev184.h"
#include "hw/arm/nikon-z63-noc.h"
#include "hw/arm/nikon-z63-xdmac.h"
#include "hw/arm/nikon-z63-nand.h"
#include "hw/arm/nikon-z63-gfx.h"
#include "hw/arm/nikon-z63-exs1784.h"
#include "hw/arm/nikon-z63-blk15d8.h"
#include "hw/arm/nikon-z63-dsp1c80.h"
#include "hw/arm/nikon-z63-dspipc.h"   /* their mailboxes */
#include "hw/arm/nikon-z63-dsp1b80.h"
#include "hw/arm/nikon-z63-spibus.h"
uint64_t z63_current_pc(void);
#include "hw/arm/nikon-z63-extint.h"
#include "hw/arm/nikon-z63-hdmac.h"
#include "hw/arm/nikon-z63-i2c.h"
#include "hw/arm/nikon-z63-imu.h"
#include "hw/arm/nikon-z63-touch.h"
#include "hw/arm/nikon-z63-sio.h"
#include "hw/arm/nikon-z63-audio.h"
#include "hw/arm/nikon-z63-mcu.h"
#include "hw/arm/nikon-z63-movie.h"     /* the record button's model sink */
#include "hw/arm/nikon-z63-stm32.h"    /* the MCU itself, as the board's peer */
#include "hw/arm/nikon-z63-mcukeys.h"   /* its buttons */
#include "hw/arm/nikon-z63-lens.h"      /* a synthetic lens on the mount */
#include "hw/arm/nikon-z63-wlsd.h"
#include "hw/arm/nikon-z63-stream154c.h"
#include "hw/arm/nikon-z63-dev199.h"
#include "hw/arm/nikon-z63-tenc.h"
#include "hw/arm/nikon-z63-tdec.h"
#include "hw/arm/nikon-z63-yuvcomp.h"
#include "hw/arm/nikon-z63-nor.h"
#include "hw/arm/nikon-z63-ispfam.h"

typedef struct NikonZ63State NikonZ63State;

void z63_release_cpu3_from_mailbox(NikonZ63State *s);

typedef struct Z63DmaBank {
    NikonZ63State *s;
    unsigned bank;
} Z63DmaBank;
/*
 * A handshake wire between the two chips (mcu-wires=). One end is a pin of
 * the body MCU (nikon-z63-stm32.h), the other a bit of one of the EXPEED's
 * GPIO_TOP data words: the firmware's pin descriptors name a port and a
 * bit, and port p's data word is word p of bank 0 (see z63_gpio_read), so
 * a wire is (bank, bit) on that side. The level is whatever the driving
 * chip last put there -- the MCU's ODR for its pins, the EXPEED's own GPIO
 * storage for its ports -- which is all a level-sensitive handshake line
 * needs. It is a wire, not a direction: either side may be the driver, as
 * the two firmwares' own uses decide.
 */
typedef struct Z63McuWire {
    uint8_t a53_bank, a53_bit;
    uint8_t mcu_port, mcu_pin;
    uint8_t level;              /* last level the EXPEED put on it */
    uint8_t named;              /* level changes logged so far */
} Z63McuWire;

/* Each wire's first changes either way are named on stderr, so an edge that
 * never arrives is as visible as one that does. */
#define Z63_MCU_WIRE_NAMED 8

#define Z63_MCU_WIRES_MAX 16


typedef struct NikonZ63State {
    MachineState parent;

    MemoryRegion dram;
    MemoryRegion dspmem;
    MemoryRegion dspmem_more[3];
    MemoryRegion rom;
    MemoryRegion mailbox;
    MemoryRegion boot_header_ram;
    MemoryRegion unmapped;
    /* The boot ROM's service page. Mapped only when rom_page_stub is set;
     * see the long comment above z63_rompage_read. */
    MemoryRegion rom_page;
    bool rom_page_stub;

    bool uart_drop_reported[Z63_UART_PORTS];

    DeviceState *gic;
    CharFrontend serial;
    MemoryRegion uart_region;
    /* Per port: RX at SPI 173 + n, TX at 176 + n, from the name table. */
    qemu_irq uart_irq[Z63_UART_PORTS];
    qemu_irq uart_tx_irq[Z63_UART_PORTS];
    uint8_t uart_reg[Z63_UART_PORTS][Z63_UART_PORT_SIZE];
    uint8_t uart_rx[Z63_UART_RX_FIFO];
    unsigned uart_rx_head, uart_rx_count;

    /* The LI container to place in the Linux window, if -machine li-image=
     * named one. li_ready records that the bytes and the patched device
     * tree are in DRAM; the two addresses are what a later stage would hand
     * to CPU3. Nothing else consumes them yet. */
    char *li_image;
    bool li_ready;
    uint64_t li_kernel_addr;
    uint64_t li_dtb_addr;
    /* Set by -machine cpu3-entry=0xADDR to hand CPU3 to the LI payload at
     * reset instead of leaving it for the RTOS's release controller. See
     * the comment in z63_init. */
    uint64_t cpu3_entry;

    MemoryRegion dma_region[Z63_DMA_BANKS];
    Z63DmaBank dma_bank[Z63_DMA_BANKS];
    qemu_irq dma_irq[Z63_DMA_CHANNELS];
    bool dma_irq_unwired_reported;
    qemu_irq seq_irq;       /* SPI 192 PMU: clock-sequencer completion */
    uint32_t dma_regs[Z63_DMA_CHANNELS][0x48 / 4];

    MemoryRegion int_latch;
    MemoryRegion counter;
    uint32_t int_latch_value;
    uint32_t counter_value;

    MemoryRegion cpu_release;
    uint32_t release_status;
    /* System reset controller in the 0x0D154000 block, three words per
     * window: [0..2] = clear window 0x0D154240 + 4*i, [3..5] = set window
     * 0x0D154340 + 4*i. See the comment above z63_reset_masks. */
    uint32_t reset_word[6];
    MemoryRegion cpustat;        /* 0x0c86a000, see z63_cpustat_read */
    uint32_t cpustat_last;       /* last status read, for the log */
    unsigned cpustat_logged;
    ARMCPU *cpu[Z63_NUM_CPU];
    CPUClusterState a53_cluster;     /* cluster 0; the body MCU is 1 */

    MemoryRegion gpio_top;
    uint16_t gpio_config[Z63_GPIO_BANKS][Z63_GPIO_WORDS];
    unsigned gpio_poll_count[0x100];
    uint32_t gpio_input_level;
    bool gpio_input_level_set;

    MemoryRegion top;
    uint32_t top_words[Z63_TOP_SIZE / 4];

    MemoryRegion cgn;
    uint32_t cgn_words[Z63_CGN_SIZE / 4];

    MemoryRegion pctl;
    uint32_t pctl_words[Z63_PCTL_WORDS];

    MemoryRegion seq;
    uint32_t seq_words[Z63_SEQ_SIZE / 4];
    Z63RegWindow sensorif;
    Z63RegWindow isp_apb_1a0;
    bool seq_done;

    MemoryRegion id;
    MemoryRegion cfg7;
    uint32_t cfg7_words[Z63_CFG7_SIZE / 4];

    Z63Sio sio;                /* serial-bus controllers, nikon-z63-sio.h */
    Z63Audio audio;            /* codec on serial instance 10, -audio.h */
    Z63ExtInt extint;          /* EXT_INT edge detector, nikon-z63-extint.h */
    Z63Mcu mcu;                /* synthetic MCU peer, nikon-z63-mcu.h */
    Z63RegWindow wlsd_vendor;  /* Linux's SDIO host, nikon-z63-wlsd.h */
    Z63RegWindow top_sel;      /* TOP +0x500 */
    Z63RegWindow stream154c;   /* nikon-z63-stream154c.h */
    Z63RegWindow dev199;       /* nikon-z63-dev199.h */
    Z63RegWindow tenc, tenc2;  /* nikon-z63-tenc.h */
    Z63RegWindow tdec, tdec2;  /* nikon-z63-tdec.h */
    Z63RegWindow yuvcomp, codecdec; /* nikon-z63-yuvcomp.h */
    Z63RegWindow ispfam[17];   /* nikon-z63-ispfam.h */

    Z63RegWindow aux;
    Z63RegWindow vpipe_ctl;
    Z63Nand nand;              /* NAND flash controller, 0x17800000 */
    Z63Gfx gfx;                /* graphics engine, 0x15540000 */
    Z63Noc noc;                /* the NoC windows inside vpipe[] */
    Z63RegWindow exs1784;
    Z63RegWindow blk15d8;
    Z63RegWindow dsp1c80[ARRAY_SIZE(z63_dsp1c80)];
    Z63RegWindow dsp1b80;
    Z63RegWindow blkfam;
    Z63RegWindow ispband[ARRAY_SIZE(z63_ispband)];
    Z63RegWindow blk1524;
    Z63RegWindow dev1cf;
    Z63RegWindow codec;
    Z63RegWindow dev1cc[ARRAY_SIZE(z63_dev1cc)];
    Z63RegWindow dev184;         /* nikon-z63-dev184.h */
    Z63RegWindow rszhist;        /* 0x15c00000, see its creation */
    Z63XdmacCtrl xdmac[Z63_XDMAC_CTRLS];

    Z63Win emio[3];
    Z63Hdmac hdmac;            /* 0x0e100000, in place of EMIO-E1 */
    Z63I2c i2c;                /* 0x0e005000, over EMIO-E0's last page */
    Z63Imu imu;                /* the posture sensor on I2C bank 3 */
    Z63Touch touch;            /* the touch panel on I2C bank 0 */
    bool i2c_to_touch[Z63_I2C_BANKS]; /* the bank's addressed device */
    uint32_t emio_e0_words[Z63_EMIO_E0_SIZE / 4];
    uint32_t emio_e1_words[Z63_EMIO_E1_SIZE / 4];
    uint32_t emio_e2_words[Z63_EMIO_E2_SIZE / 4];

    /* The two instances of the 0x0c850000 / 0x16808000 bank pair. */
    Z63Win pair[Z63_PAIR_INST];
    uint32_t pair_a_words[Z63_PAIR_A_SIZE / 4];
    uint32_t pair_b_words[Z63_PAIR_B_SIZE / 4];

    MemoryRegion vpipe_region;
    uint32_t vpipe[Z63_VPIPE_SIZE / 4];

    MemoryRegion sib_region;
    uint32_t sib[Z63_BLK_INST][Z63_BLK_WINDOW / 4];
    bool ddr_req_busy[Z63_DDR_CHANNELS]; /* see z63_ddr_broadcast */

    MemoryRegion upk_region;
    uint32_t upk[Z63_UPK_SIZE / 4];

    Z63StorageState storage;   /* SD host band, 0x17820000 */
    Z63Display display;
    Z63Scanout scanout;
    MemoryRegion work_sram;
    MemoryRegion buffer_ext;
    MemoryRegion snor_user;
    hwaddr snor_report[24];
    unsigned snor_reported;
    uint8_t *snor_data;
    Z63Nor nor;                  /* NOR controller, nikon-z63-nor.h */
    char *snor_user_file;        /* display complex, 0x1548C000 */
    char *loader_file;           /* 0x40000000-0x40160000, the loader */
    char *nand_file;             /* the NAND chip; erased without it */
    bool image_in_dram;          /* place the image where the loader would */
    bool snor_user_save;         /* write NOR erases/programs back to the file */
    bool li_wait_ipc;            /* hand Linux over once share_mem is built */
    bool noc_windows;            /* provision the NoC bus windows */
    bool mcu_peer;               /* attach the synthetic MCU peer */
    char *mcu_image;             /* the MCU's own image; nikon-z63-stm32.h */
    char *mcu_pins;              /* MCU input levels to drive at reset */
    char *mcu_spi_peer;          /* which SPI is on which serial instance */
    char *mcu_wires;             /* handshake wires, mcu-wires= */
    Z63McuWire wires[Z63_MCU_WIRES_MAX];
    unsigned n_wires;
    bool wires_parsed;
    struct Z63McuSpiLink *mcu_spi_link;   /* the bridges, when mcu-spi-peer= */
    uint32_t mcu_f1r3_keepalive_s;  /* mcu-f1r3-keepalive=, 0 = off */
    QEMUTimer *mcu_f1r3_timer;      /* the deadline for the synthetic 0x0A */
    uint64_t mcu_f1r3_due_ns;       /* when a keepalive frame is next due */
    uint64_t mcu_f1r3_frames;       /* frames fed so far */
    uint64_t mcu_f1r3_skip;         /* attempts refused since the last feed */
    Z63Stm32 real_mcu;           /* the MCU itself, when mcu_image is set */
    bool real_mcu_built;
    bool storage_caps_stub;      /* SD capability words, declared values */
    bool gfx_skip_unmodelled;    /* nikon-z63-gfx.h, skip_unmodelled */
    char *scanout_dump;          /* host-side PPM of the scanout */
    char *scanout_live;          /* host-side live frame file, ditto */
    char *toplcd_live;           /* the top LCD's, nikon-z63-toplcd.h */
    Z63TopLcd toplcd;            /* on the real MCU's SPI2 */
    char *sio_sink;              /* write-only serial sinks, nikon-z63-sio.h */
    bool audio_codec;            /* nikon-z63-audio.h */
    bool z9_capture;             /* nikon-z63-z9lab.h */
    bool cfexpress;              /* a card on PCIe port 2, ditto */
    bool service_core_events;    /* CPU3's WFE sleeps until a SEV */
    char *z9_capture_props;
    char *z9_capture_raw;
    char *mcu_keys;              /* held keys, nikon-z63-mcu.h */
    char *movie_out;             /* -machine movie-out=, nikon-z63-movie.h */
    Z63Movie movie;              /* the record button's model-side sink */
    char *touch_points;          /* fingers on the panel, nikon-z63-touch.h */
    char *mcu_rtc;               /* the MCU's calendar at power-on */
    char *power_off;             /* power-hold dropped: shutdown|continue */
    QEMUTimer *li_wait_timer;
    Z63Hdmi hdmi;              /* HDMI transmitter, 0x15496000 */
    Z63Usb usb;                /* DWC3 USB device, 0x17880000 */
    Z63UsbHost *usbhost;       /* the host on its port, nikon-z63-usbhost.h */
    char *usbip;               /* -machine usbip=, the host's USB/IP server */
    bool usb_cable, usb_cable_set; /* -machine usb-cable=, the VBUS pin */
    bool reset_domains;
    unsigned reset_epoch;
    uint8_t *boot_sram;
    bool body_resume;            /* body MCU power/resume state, below */
    bool lens_on;                /* -machine lens=, nikon-z63-lens.h */
    char *lens_replies;          /* -machine lens-replies= */
    Z63Lens lens;

    uint8_t soc_revision; /* virtual; exposed as a machine property */
    uint8_t soc_chip_id;  /* virtual; exposed as a machine property */
} NikonZ63State;
extern const uint8_t z63_boot_header[0x40];

/* ------------------------------------------------------------------ */
/* Main DMA                                                            */
/* ------------------------------------------------------------------ */

/* Anything the recovered protocol does not cover stops the VM instead of
 * being papered over -- same policy as the unmodeled-access trap. */
/*
 * Report what this board does to the interrupt controller.
 *
 * A level-triggered line the model raises and never lowers looks exactly
 * like a guest bug from the outside: a core spins in what appears to be a
 * handler and nothing says why. This prints the first assert and the first
 * deassert of each named line, and the assert count at the end, so a stuck
 * line is visible instead of inferred. It is diagnostics only and changes
 * no behaviour.
 */
typedef struct Z63IrqStat {
    const char *name;
    unsigned asserts;
    bool seen_high, seen_low;
} Z63IrqStat;
extern Z63IrqStat z63_irq_stat[16];
extern unsigned z63_irq_stat_used;
void z63_set_irq(qemu_irq line, int level, const char *name);
void z63_dma_fail(unsigned bank, hwaddr offset, const char *what,
                         uint64_t value);
bool z63_dma_reg(unsigned offset, unsigned size, unsigned *channel,
                        unsigned *reg);
void z63_dma_start(NikonZ63State *s, unsigned channel, unsigned bank);
uint64_t z63_dma_read(void *opaque, hwaddr offset, unsigned size);
void z63_dma_update_irq(NikonZ63State *s, unsigned channel);
void z63_dma_write(void *opaque, hwaddr offset, uint64_t value,
                          unsigned size);
extern const MemoryRegionOps z63_dma_ops;
void z63_create_dma(NikonZ63State *s);

/* ------------------------------------------------------------------ */
/* Unmodeled-access trap: log and stop, never invent a response.       */
/* ------------------------------------------------------------------ */

/*
 * The one reader that may read anything: the power-down register dump.
 * Every power-down -- the standby timer running out after a menu was left
 * open is enough -- saves the settings in sub_41003440, whose last call is
 * sub_40C079A0 -> sub_40C077EC: a copy of every region registered with
 * sub_40C076A8 into NOR record 83, which sub_40C07A2C later writes to the
 * card as <path> Device regions are copied a word at a time by
 * the one load at 0x40c07914, and drivers register whole pages, not the
 * registers they use: the sensor module (sub_4115B74C) device 0x1508 at
 * 0x15080000 (0x3c4 bytes), +0x1000 (0x490), +0x3000 (0x554), +0x4000
 * (0x148), +0x5000 and +0x5400 (0x300 each) and device 0x150c at
 * 0x150c8000 and 0x150cb000 (0x3000 each), 0x150ce000 and 0x150ce400
 * (0x400 each); sub_40FD1ABC device 0x1528 at 0x15280000 (0xfd0).
 *
 * Nothing reads the record back but that copy to the card, so a word the
 * dump reads decides nothing, and stopping there would end every run at
 * its first power-down. That load, and no other, is let through where a
 * window or the unmapped trap would stop, and gets 0. DECLARED: an
 * unmodelled word reads 0 into the dump. The tripwire stays armed for
 * every other instruction. One line per region the dump enters.
 */
#define Z63_RAMDMP_LOAD_PC 0x40c07914ULL
bool z63_ramdmp_load(const char *block, hwaddr addr);
uint64_t z63_unmapped_read(void *opaque, hwaddr addr, unsigned size);
void z63_unmapped_write(void *opaque, hwaddr addr, uint64_t value,
                               unsigned size);
extern const MemoryRegionOps z63_unmapped_ops;
void z63_stop_read(const char *block, hwaddr addr, unsigned size);
void z63_stop_write(const char *block, hwaddr addr, unsigned size,
                           uint64_t value);

/* ------------------------------------------------------------------ */
/* The boot ROM's service page at 0x08201000, as a labelled stub       */
/*                                                                     */
/* STATUS: this is NOT a model of anything. It is the one place where  */
/* the machine deliberately stands in for firmware it cannot have.     */
/* Read the whole comment before enabling it.                          */
/*                                                                     */
/* Why it is needed. The image jumps into this page and the page is    */
/* not in the image, not in the container, and not in any shipped      */
/* component: it is mask ROM inside the SoC. Searched and ruled out    */
/* the three other members of the same container -- <mcu-image.bi>   */
/* opens with a table whose entries are 0x080200xx values and does not */
/* decode as AArch64 at 0x1000, <firmware-image.bi> carries a NikonBVR    */
/* magic at +8, <firmware-image.bin> opens with a jump table -- none of them */
/* is this page. A runtime dump cannot supply it either; nothing reads */
/* it back.                                                            */
/*                                                                     */
/* What is actually known, from the image alone. Exactly six           */
/* trampolines branch into 0x08201000..0x08202000, each of the form    */
/*   adrp x16, #0x8201000 ; add x16, x16, #imm ; br x16                */
/* so each has exactly one purpose and exactly one caller:             */
/*                                                                     */
/*   0x08201000  from 0x40d709e8  in the ROM-service wrapper at        */
/*                                0x40d709dc, right after calls to     */
/*                                0x41186ae4 and 0x40d66d4c            */
/*   0x0820102c  from 0x40d70a44  after daifset #3, as the tail of a   */
/*                                wrapper that then returns             */
/*   0x082012f4  from 0x40d70aa8  the w19==1 arm of the handler at     */
/*                                0x40d70a54. This is NOT a shutdown   */
/*                                path: the function sits in a group-6 */
/*                                service table and returns normally   */
/*                                to 0x40d70aac.                       */
/*   0x08201350  from 0x40d70ab0  the other arm of the same handler    */
/*   0x082013e0  from 0x40c9ce60  the Linux loader, after x2 is set to */
/*                                0x0000000A07800000                   */
/*   0x082013f8  from 0x40c9ce74  that loader's wait loop              */
/*                                                                     */
/* Each is entered with `bl`, so each is a call that is expected to    */
/* return. What any of them does is unknown and is not guessed here.   */
/*                                                                     */
/* What the stub does, and refuses to do. A fetch at one of those six  */
/* offsets returns `ret`, so the call returns to its caller and the    */
/* guest continues; every such entry is logged with the entry, the     */
/* call site and x0..x3, because that log is the whole point -- it is  */
/* how the flow past this page gets discovered. A fetch anywhere else  */
/* in the page still stops the VM the way every other unmodeled access */
/* does, so an entry we do not know about cannot be silently absorbed. */
/* No register is written, no memory is touched, and no value that the */
/* firmware could have read from the ROM is invented. A write to the   */
/* page stops as well.                                                 */
/*                                                                     */
/* It is off unless -machine rom-page=stub asks for it, so an          */
/* unmodified run still stops at the page and says so.                 */
/* ------------------------------------------------------------------ */

/*
 * BUFFER_EXT, 0x840000000-0x900000000, which the region table marks RAM.
 *
 * It was unmapped until the init sequence got far enough to use it: once the
 * XDMAC model let sub_40D710DC past its ROM-to-RAM copy, the kernel at
 * 0x40168a04 wrote 0x8ffffff90 -- the top of this band, the shape of a stack
 * -- and the machine stopped. The region table calls it RAM, so it is RAM
 * here. QEMU allocates it lazily, so the three gigabytes cost nothing until
 * touched.
 */
#define Z63_BUFFER_EXT_BASE 0x840000000ULL
#define Z63_BUFFER_EXT_SIZE 0x0c0000000ULL

/* WorkSRAM, from the region table at .data 0xa02bd2380. */
#define Z63_WORK_SRAM_BASE  0x08200000ULL
#define Z63_WORK_SRAM_SIZE  0x00200000

#define Z63_ROMPAGE_BASE    0x08201000ULL
#define Z63_ROMPAGE_SIZE    0x1000
typedef struct {
    uint32_t offset;
    uint64_t caller;
} nikon_z63_anon_z63_rom_entries_t;
extern const nikon_z63_anon_z63_rom_entries_t z63_rom_entries[6];
uint64_t z63_rompage_read(void *opaque, hwaddr offset, unsigned size);
void z63_rompage_write(void *opaque, hwaddr offset, uint64_t value,
                              unsigned size);
bool z63_rompage_entry(hwaddr off);
uint64_t z63_rompage_keep_read(void *opaque, hwaddr off, unsigned size);
void z63_rompage_keep_write(void *opaque, hwaddr off, uint64_t value,
                                   unsigned size);
extern const MemoryRegionOps z63_rompage_keep_ops;
extern const MemoryRegionOps z63_rompage_ops;
void z63_uart_update_irqs(NikonZ63State *s, unsigned port);
int z63_uart_can_receive(void *opaque);
void z63_uart_receive(void *opaque, const uint8_t *buf, int size);
void z63_uart_event(void *opaque, QEMUChrEvent event);
uint64_t z63_uart_read(void *opaque, hwaddr addr, unsigned size);
void z63_uart_write(void *opaque, hwaddr addr, uint64_t value,
                           unsigned size);
extern const MemoryRegionOps z63_uart_ops;
void z63_create_gic(NikonZ63State *s, int num_cpu);

/* ------------------------------------------------------------------ */
/* Bootstrap latches                                                  */
/*                                                                    */
/* Two single-register blocks the EL3 bootstrap touches right next to  */
/* the GIC: an implementation-specific interrupt latch at 0x0d100004   */
/* (immediate 0xffffffff) and the system counter enable at 0x0d140000  */
/* (a lone 1, written per core while waking it). Both are plain        */
/* storage; the sibling machine models them the same way.              */
/* ------------------------------------------------------------------ */

#define Z63_INT_LATCH_BASE  0x0D100004ULL
#define Z63_COUNTER_BASE    0x0D140000ULL
uint64_t z63_latch_read(void *opaque, hwaddr offset, unsigned size);
void z63_int_latch_write(void *opaque, hwaddr offset, uint64_t value,
                                unsigned size);
void z63_counter_write(void *opaque, hwaddr offset, uint64_t value,
                              unsigned size);
extern const MemoryRegionOps z63_int_latch_ops;
extern const MemoryRegionOps z63_counter_ops;
bool z63_gpio_offset(hwaddr addr, unsigned size);
void z63_wires_parse(NikonZ63State *s);
uint16_t z63_wires_mcu_levels(NikonZ63State *s, unsigned bank,
                                     uint16_t value);
void z63_wires_drive_mcu(NikonZ63State *s, unsigned bank,
                                uint16_t value);

/* The top LCD's lines, as MCU pins (port 0 = A): chip select, display-on,
 * the start pulse and the ready line (nikon-z63-toplcd.h). The first three
 * are the pins seen to move from the display module's hooks (sub_8032350
 * and sub_8032360, sub_8031FA8, sub_8032058); the last is the pin
 * sub_8032690 hands to HAL_GPIO_Init. */
#define Z63_TOPLCD_SCS_PORT     0       /* PA4 */
#define Z63_TOPLCD_SCS_PIN      4
#define Z63_TOPLCD_DISP_PORT    4       /* PE8 */
#define Z63_TOPLCD_DISP_PIN     8
#define Z63_TOPLCD_START_PORT   3       /* PD11 */
#define Z63_TOPLCD_START_PIN    11
#define Z63_TOPLCD_READY_PORT   3       /* PD1 */
#define Z63_TOPLCD_READY_PIN    1
void z63_wires_pin_out(void *opaque, unsigned port, unsigned pin,
                              bool level);
void z63_release_contacts(NikonZ63State *s);

/*
 * Inputs the board drives on GPIO_TOP that nothing else models.
 *
 * The USB cable: logical pin 0xc8, descriptor .data 0xa0280ab38 = {0xc8,
 * port 14, bit 10}, read through sub_40C15BFC by the cyclic handler
 * sub_403204D0 every 20 ms, four equal samples to change (0xa02815924 /
 * 0xa02815928); 1 is a cable with VBUS. Its debounced edge starts the
 * task "USB" (sub_40321D7C) and, through the connection manager, the
 * gadget (nikon-z63-dwc3.h). -machine usb-cable=on|off, settable at run
 * time; on by default when usbip= is given.
 */
#define Z63_USB_VBUS_WORD       0x038   /* port 14 */
#define Z63_USB_VBUS_BIT        10

/*
 * The body MCU's power/resume state, and the loader's retained boot byte.
 *
 * The RTOS's DRAM/power init at 0x40d6f7f0 reads both:
 *
 *   bit 6 of GPIO_TOP port 3 (0x0d15100c)  -- the body MCU has powered the
 *                                             EXPEED and is resuming it;
 *   byte at 0xa1bff7880                    -- the previous stage has already
 *                                             run once (the code reads the
 *                                             old value, then stores 1).
 *
 *   w19 = old_byte & port3_bit6
 *
 * w19 becomes PKGB1's start argument (0x40d6fa28), then PKGB1 passes it to
 * the storage init (0x40d70f9c), which becomes STSQNOR's mode.  STSQNOR's
 * phase-3 call at 0x40d71d70 takes the mode==1 branch (0x40d746b0(0x59)),
 * which is the only static site that starts LinuxMa.  Without it LinuxMa,
 * the LinuxR tasks and the GUI services stay dormant even though the
 * kernel reaches its idle loop on all four cores.
 *
 * On the body the MCU keeps the EXPEED's rails off until a key wakes it and
 * drives this line; the loader band leaves the DRAM byte set.  This machine
 * has neither input, so -machine body-resume=on stands in for both.  Off
 * reproduces the four-idle-core cold boot exactly.
 */
#define Z63_BODY_RESUME_WORD    0x00c   /* port 3 */
#define Z63_BODY_RESUME_BIT     6
#define Z63_LOADER_BOOT_FLAG    0xA1BFF7880ULL
uint16_t z63_gpio_board_inputs(NikonZ63State *s, hwaddr addr,
                                      uint16_t value);
uint64_t z63_gpio_read(void *opaque, hwaddr addr, unsigned size);

/*
 * The EXPEED's power-hold line: port 3 bit 11. The pin setup drives it
 * high at boot -- sub_41187B00 writes 0x0d15100c = 0xffff0800 from its
 * table (0x44b17708), as the loader's sub_40003794 does -- and each of the
 * image's three ways to switch the body off drives it low and nothing
 * else does: the standby power-down sub_4019502C as its last store before
 * WFI (0x401952e8, 0x0d15100c = 0x08000000: mask bit 11, value 0), the
 * loader's power-off sub_4009360C (0x40093628, after waiting on port 9's
 * input) and the emergency power-off in sub_40C07EB8 (0x40c08020, through
 * sub_40C15BB8 after ten bad readings of an input), each followed by a
 * spin or WFI. The body MCU watches it (its power manager cuts the
 * EXPEED's rails when the input it polls after the power-off frame reads
 * low, sub_803C6A8 -> sub_803C7F4, keeping one rail, DRAM's, for a
 * standby), so it is the EXPEED's "keep my power on".
 *
 * What the MCU does with the line is not modelled (it is not in the
 * default mcu-wires=), nor is the wake: the MCU powering the EXPEED back
 * up on a key, which the EXPEED's start-up takes as a resume when port 3
 * bit 6 reads high (the DRAM init's mode 3; sub_40D6F7F0 at 0x40d6f844).
 * The power-off property decides what the machine does: shutdown (the
 * default) asks QEMU for a guest shutdown, as a camera that switched
 * itself off -- -action shutdown=pause keeps the VM for inspection;
 * continue only logs, leaving the EXPEED in its WFI and the MCU running.
 */
#define Z63_POWER_HOLD_WORD     0x00c   /* port 3 */
#define Z63_POWER_HOLD_BIT      (1u << 11)
void z63_power_hold_dropped(NikonZ63State *s);
bool z63_bus_start(void *opaque, unsigned bank, uint16_t address,
                          bool receive, bool repeated);
bool z63_bus_write(void *opaque, unsigned bank, uint8_t byte);
bool z63_bus_read(void *opaque, unsigned bank, uint8_t *byte);
void z63_bus_stop(void *opaque, unsigned bank);
extern const Z63I2cEndpoint z63_bus_endpoint;
void z63_gpio_write(void *opaque, hwaddr addr, uint64_t value,
                           unsigned size);
extern const MemoryRegionOps z63_gpio_ops;
bool z63_top_is_config(hwaddr addr);
uint64_t z63_top_read(void *opaque, hwaddr addr, unsigned size);
void z63_top_write(void *opaque, hwaddr addr, uint64_t value,
                          unsigned size);
extern const MemoryRegionOps z63_top_ops;
bool z63_cgn_is_config(hwaddr addr);
uint64_t z63_cgn_read(void *opaque, hwaddr addr, unsigned size);
void z63_cgn_write(void *opaque, hwaddr addr, uint64_t value,
                          unsigned size);
extern const MemoryRegionOps z63_cgn_ops;
extern const uint32_t z63_pctl_masks[Z63_PCTL_WORDS];
bool z63_pctl_word(hwaddr addr, unsigned size, uint64_t value,
                          bool write);
uint64_t z63_pctl_read(void *opaque, hwaddr addr, unsigned size);
void z63_pctl_write(void *opaque, hwaddr addr, uint64_t value,
                           unsigned size);
extern const MemoryRegionOps z63_pctl_ops;

/* ------------------------------------------------------------------ */
/* Configuration sequencer at 0x0d158000                               */
/*                                                                    */
/* 0x41187018 runs exactly the handshake the Z8 sibling project         */
/* documents, with the same two magic constants, the same poll bit and  */
/* the same ack value:                                                 */
/*                                                                    */
/*     write 0x0d158040 = 0xcdce0c34   (configuration)                 */
/*     write 0x0d158000 = 0x0000aa02   (command)                       */
/*     poll  0x0d15800c until bit 5                                     */
/*     write 0x0d158010 = 0x20         (acknowledge)                    */
/*                                                                    */
/* The done bit is NOT hardwired high. This is an explicit              */
/* configuration -> command -> complete -> acknowledge state machine,    */
/* so the poll only succeeds because the command actually arrived; a     */
/* machine that simply returned 0x20 would be asserting completion that  */
/* nothing performed. The acknowledge clears it again. Nothing further   */
/* is inferred about what the sequencer configures -- no PLL lock, no    */
/* rate, no clock status.                                               */
/*                                                                    */
/* 0x0d158080..0x09c receives a descending byte run 0x1f..0x00 packed   */
/* into words and is stored verbatim; its meaning is unknown.            */
/* ------------------------------------------------------------------ */

#define Z63_SEQ_DONE   0x20
#define Z63_SEQ_CONFIG 0xCDCE0C34
#define Z63_SEQ_CMD    0x0000AA02
bool z63_seq_is_word(hwaddr addr);
uint64_t z63_seq_read(void *opaque, hwaddr addr, unsigned size);
void z63_seq_write(void *opaque, hwaddr addr, uint64_t value,
                          unsigned size);
extern const MemoryRegionOps z63_seq_ops;


/* ------------------------------------------------------------------ */
/* SNOR_USER: the serial NOR beyond the firmware image                  */
/*                                                                    */
/* The SoC's own region table calls 0x45980000-0x48000000 SNOR_USER,    */
/* and the image carries its partition map at rodata 0x4531fd24 --      */
/* 0x28 per entry, starting with the loader at 0x40000000 and the      */
/* SOLID image at 0x40160000, then eighteen-plus partitions inside     */
/* SNOR_USER. Those partitions hold factory-written, per-unit bodies:  */
/* parameter tables, calibration, sequence resources. They are in no   */
/* firmware package, so this board has nothing to put there.           */
/*                                                                    */
/* It used to fall inside the 128 MiB image window and read back as    */
/* zeros, which is why nothing stopped and also why nothing worked:    */
/* the readers validate a body before using it and zeros fail. The     */
/* ROMRAM subsystem (event flag 71, named in the image at 0x44b13d6c)  */
/* therefore never reaches its stage-6 bit, and everything downstream  */
/* of it -- the display subscriber, the menus -- never starts. The     */
/* whole chain is in docs/serial-nor-resources.md.                     */
/*                                                                    */
/* Giving it its own region changes no value: it still reads zero.     */
/* What it adds is that the board can now say *who* reads it and       */
/* *where*, which is the evidence needed before putting any synthetic  */
/* body here. Each distinct partition is reported once, with the       */
/* offset and the PC.                                                 */
/* ------------------------------------------------------------------ */

#define Z63_SNOR_USER_BASE   0x45980000ULL
#define Z63_SNOR_USER_SIZE   0x02680000
#define Z63_SNOR_REPORTS     24
uint64_t z63_snor_user_read(void *opaque, hwaddr addr, unsigned size);
void z63_snor_user_write(void *opaque, hwaddr addr, uint64_t value,
                                unsigned size);
extern const MemoryRegionOps z63_snor_user_ops;
uint64_t z63_id_read(void *opaque, hwaddr addr, unsigned size);
void z63_id_write(void *opaque, hwaddr addr, uint64_t value,
                         unsigned size);
extern const MemoryRegionOps z63_id_ops;
bool z63_cfg7_is_word(hwaddr addr);
uint64_t z63_cfg7_read(void *opaque, hwaddr addr, unsigned size);
void z63_cfg7_write(void *opaque, hwaddr addr, uint64_t value,
                           unsigned size);
extern const MemoryRegionOps z63_cfg7_ops;
uint64_t z63_win_read(void *opaque, hwaddr addr, unsigned size);
void z63_win_write(void *opaque, hwaddr addr, uint64_t value,
                           unsigned size);
extern const MemoryRegionOps z63_win_ops;
uint64_t z63_vpipe_read(void *opaque, hwaddr addr, unsigned size);
void z63_vpipe_write(void *opaque, hwaddr addr, uint64_t value,
                            unsigned size);
extern const MemoryRegionOps z63_vpipe_ops;
void z63_ddr_broadcast(NikonZ63State *s, hwaddr off, uint32_t value);
uint64_t z63_sib_read(void *opaque, hwaddr addr, unsigned size);
void z63_sib_write(void *opaque, hwaddr addr, uint64_t value,
                          unsigned size);
extern const MemoryRegionOps z63_sib_ops;
uint64_t z63_upk_read(void *opaque, hwaddr addr, unsigned size);
void z63_upk_write(void *opaque, hwaddr addr, uint64_t value,
                          unsigned size);
extern const MemoryRegionOps z63_upk_ops;
extern const uint32_t z63_reset_masks[3];
void z63_start_secondary(CPUState *cs, run_on_cpu_data data);
uint64_t z63_release_read(void *opaque, hwaddr offset, unsigned size);
void z63_release_write(void *opaque, hwaddr offset, uint64_t value,
                              unsigned size);
extern const MemoryRegionOps z63_release_ops;

/* ------------------------------------------------------------------ */
/* The cores' WFI status at 0x0c86a010                                  */
/*                                                                    */
/* The image reads one word of this page, from two places, and both    */
/* are about to cut a core's power:                                    */
/*                                                                    */
/*   40179f60  the CPU3 off routine (0x40179f50, w0 = core): ldr, tbnz */
/*             bit 3 -- holds core 3 in reset (0x0d154344 = 8) only     */
/*             when the bit is up, and returns -1 otherwise             */
/*   401950a0  the power-down that standby copies to WorkSRAM           */
/*             (sub_4019502C): spins until bits 1 and 2 are both up,    */
/*             then gates the clocks and holds cores 1 and 2            */
/*                                                                    */
/* Bit n is core n standing by in WFI -- what a cluster's STANDBYWFI    */
/* lines give -- the one reading under which both are right to pull     */
/* the core's reset as soon as it is set. ../z9-qemu answers the same   */
/* word with a constant 6.                                             */
/*                                                                    */
/* Modelled from the vCPUs: bit n is set while core n is halted (in     */
/* WFI with nothing pending) or switched off, which includes a core     */
/* never released. Read-only; no other offset of the page is named by   */
/* the image, so any other access stops.                               */
/* ------------------------------------------------------------------ */

#define Z63_CPUSTAT_WFI     0x010
#define Z63_CPUSTAT_LOGGED  16 /* changes reported before going quiet */
uint64_t z63_cpustat_read(void *opaque, hwaddr addr, unsigned size);
void z63_cpustat_write(void *opaque, hwaddr addr, uint64_t value,
                              unsigned size);
extern const MemoryRegionOps z63_cpustat_ops;

/* ------------------------------------------------------------------ */
/* The LI (Linux) payload                                              */
/*                                                                     */
/* `<li-image.bi>` is not a flat image, it is a container:                */
/*                                                                     */
/*   0x000  "NISI"                       magic                          */
/*   0x010  u32 count = 4                followed by "0200i1"           */
/*   0x020  count x {u32 first_block, u32 blocks, u64 bytes}            */
/*   ...    the members, 0x800-aligned, in directory order              */
/*                                                                     */
/* Each entry is self-checking: its offset is first_block << 11 and its */
/* block count must be ceil(bytes / 0x800). On the shipped 2.00         */
/* container all four agree exactly -- the kernel at block 1 (6,101,000 */
/* bytes), the initramfs at block 0xba5 (21,274,826), and the two       */
/* device trees at blocks 0x343a (3,845) and 0x343c (3,168). The        */
/* container carries no member names, so members are identified here by */
/* content and never by directory order, and an unrecognised member is  */
/* an error rather than something to skip.                              */
/*                                                                     */
/* Where they go is not a guess either. The running image's own SOLID   */
/* region table (0x455C3810) declares its Linux window, and the device  */
/* tree in this same container declares a memory@ node that lands        */
/* exactly inside it, ending precisely where its share_mem begins. The  */
/* kernel goes at the base of that window: its Image header says        */
/* text_offset = 0, so it must start a 2 MiB-aligned region and may not */
/* be placed anywhere else. The device tree sits 32 MiB above it and    */
/* the initramfs above that, both 2 MiB aligned and both far below      */
/* share_mem.                                                           */
/*                                                                     */
/* The device tree is patched twice, and both patches are required:     */
/*                                                                     */
/*   - /chosen gets linux,initrd-start and linux,initrd-end. That is    */
/*     the only way arm64 Linux learns about an initramfs; there is no  */
/*     command-line alternative.                                        */
/*   - the console property is removed from the nkj-uart node. There it */
/*     reads "disabled", which makes nkj_uart_probe set is_real_serial  */
/*     false, skip request_irq and turn start_tx into a discard --       */
/*     transmit would still work, because nkj_console_putchar ignores   */
/*     the flag and writes the data register directly, but receive      */
/*     would never do anything. Z8's verified Linux reports non-zero rx */
/*     interrupt counts on ttyS0, so its device tree cannot have        */
/*     carried that property either.                                    */
/*                                                                     */
/* Two device trees ship in the container and they are NOT              */
/* interchangeable: one declares a memory window that lands exactly on  */
/* share_mem, the other declares a smaller one that does not. The one   */
/* consistent with the running image's region table is selected by      */
/* comparing reg against that window, and if neither matches -- or both */
/* do -- the load fails outright rather than silently choosing one.     */
/*                                                                     */
/* Scope: this function only places bytes and returns. It starts no CPU */
/* and describes no hardware. Booting this payload is a separate,       */
/* later step, and whatever stands in for the boot ROM there must be    */
/* labelled as the stand-in it is.                                      */
/* ------------------------------------------------------------------ */

/* The Linux window, as the running image's region table declares it. */
#define Z63_LI_MEM_BASE     0x0A07800000ULL
#define Z63_LI_MEM_SIZE     0x0D400000ULL
#define Z63_LI_MEMBER_MAX   8
bool z63_li_dtb_matches_window(const void *dtb);
void z63_load_li(NikonZ63State *s);

/* ------------------------------------------------------------------ */
/* CPU3 -> LI payload hand-off                                          */
/*                                                                     */
/* The RTOS never releases CPU3 on its own (the DTB declares the core, */
/* but the image has no path that starts it), so when the LI payload   */
/* is loaded and -machine cpu3-entry=0xADDR names the kernel entry,    */
/* this hands CPU3 to the LI payload. It is a labelled stand-in for    */
/* the boot ROM's role at the RTOS->Linux hand-off, not a model of the */
/* ROM: the arm64 boot-protocol state (x0 = the patched DTB's physical */
/* address, x1..x3 = 0) is written into CPU3's registers, and it is    */
/* started. The GIC, timer and memory mapping are already configured   */
/* by the RTOS before it ever reaches this point, which is why no GIC  */
/* shim is needed -- that is exactly what Nikon's BSP leaves empty in  */
/* gic_dist_init() for this SoC.                                        */
/*                                                                     */
/* The kernel cannot simply be dropped in at EL1h: its boot path       */
/* (`__enable_mmu`) assumes a bootloader has already invalidated the   */
/* branch predictors, the TLB and the instruction cache, and QEMU's    */
/* cold vCPU has none of that done, so the `isb` after the MMU-on      */
/* `msr sctlr_el1` never returns (the CPU re-executes from a stale TB  */
/* forever). On the real SoC the mask ROM's release path (service      */
/* 0x082013e0, called from the RTOS's Linux loader at 0x40c9ce30) does */
/* this maintenance and then `eret`s the kernel in at EL1h. That ROM   */
/* is not in any firmware component, so the short sequence below is    */
/* written into secure SRAM (which neither the eg nor the li image     */
/* ever touches) as a LABELLED STAND-IN for it -- helper code for the  */
/* The actual "run a stage like ATF's BL31, then drop to EL1" work is    */
/* done by QEMU's own arm_emulate_firmware_reset(cs, 1): it sets the     */
/* EL3 control state a real firmware would (SCR_EL3.RW/NS/HCE, clears    */
/* CPTR_EL3, sets HCR_EL2.RW) and puts the vCPU at EL1h with DAIF        */
/* masked, which is exactly the arm64 Linux boot protocol's requirement. */
/* Using it keeps every EL-mode control bit under QEMU's maintenance     */
/* instead of hand-assembling a stand-in for the ROM in guest memory.    */
/* This still is a labelled stand-in for the boot ROM's role at the      */
/* RTOS->Linux hand-off: the ROM itself is not in any firmware component,*/
/* so no code here models what it does -- only its externally visible    */
/* effect (CPU3 runs the kernel at EL1h) is reproduced.                 */
/*                                                                     */
/* This runs from the machine's reset callback, AFTER the device-level  */
/* cold reset, so the CPU state it writes is not wiped by the reset     */
/* that follows z63_init.                                               */
/* ------------------------------------------------------------------ */

/* ------------------------------------------------------------------ */
/* Secure-side GIC hand-over for the non-secure core                   */
/*                                                                     */
/* The GIC has the security extensions (GICD_TYPER.SecurityExtn is 1), */
/* the RTOS runs at Secure EL1, and the LI payload runs at Non-secure  */
/* EL1. Every interrupt therefore starts out owned by the secure side, */
/* and a non-secure write to GICR_IGROUPR0 is ignored (RAZ/WI) for an  */
/* interrupt that is still secure. Linux's gic_cpu_init() does exactly */
/* that write to claim its SGIs and PPIs as Group 1 Non-secure, so     */
/* without a secure-side hand-over its timer PPI is never non-secure,  */
/* never enabled, and the core takes no interrupt at all: the kernel   */
/* reaches rest_init(), parks in cpu_do_idle() and is never woken, so  */
/* the driver initcalls that would bind a console never run.           */
/*                                                                     */
/* That hand-over is part of what the mask ROM's release path (service */
/* 0x082013e0) does on the real SoC, and that ROM is in no firmware    */
/* component, so this is a LABELLED STAND-IN for its externally        */
/* visible effect, in the same spirit as the rest of this hand-off:    */
/* CPU3's own SGI/PPI frame is moved to Group 1 Non-secure, written    */
/* through the device's normal MMIO path with secure attributes. The   */
/* other cores' frames and every SPI are left exactly as the RTOS      */
/* programmed them, so nothing the secure side owns changes.           */
/* ------------------------------------------------------------------ */

#define Z63_GICR_SGI_IGROUPR0  0x0080
#define Z63_GICR_SGI_IGRPMODR0 0x0D00
void z63_gic_release_ppis_to_nonsecure(unsigned cpu);
void z63_cpu3_handoff_on_cpu(CPUState *cs, run_on_cpu_data data);
void z63_cpu3_handoff(NikonZ63State *s, int num_cpu);
void z63_image_window_write(void *opaque, hwaddr addr, uint64_t value,
                                   unsigned size);
extern const MemoryRegionOps z63_image_window_ops;
void z63_li_wait_tick(void *opaque);
void z63_machine_reset(MachineState *machine, ResetType type);
void z63_kbd_event(DeviceState *dev, QemuConsole *src, InputEvent *evt);
extern const QemuInputHandler z63_kbd_handler;

/* ------------------------------------------------------------------ */
/* The real MCU's end of the serial link                               */
/* ------------------------------------------------------------------ */
/*
 * nikon-z63-sio.h: the MCU is wired to serial instances 0 and 1, the
 * firmware runs both in PIO mode, and the MCU -- not the EXPEED --
 * supplies the clock. Running the MCU's own image (nikon-z63-stm32.h)
 * puts a real SPI master on the far side of that: a word written to
 * SPI<n>.DR is one clocking step, and the word the instance shifts out in
 * exchange is what the MCU's next DR read returns. Both directions are
 * one call to z63_sio_clock() -- full duplex, exactly as SPI is.
 *
 * mcu-spi-peer= names which SPI is on which instance. The default,
 * "1:0+4:1" (SPI1 on serial 0, SPI4 on serial 1), started as a declared
 * choice and is now borne out by both firmwares: every frame the EXPEED
 * clocks out on serial 0 passes the MCU's own frame check (count, index,
 * checksum; sub_8038F08 in the MCU image) when it arrives on SPI1, and the
 * frames the MCU queues on SPI4 (DMA2 stream 1) pass the EXPEED's check on
 * serial 1 and get answered. Each frame both ways is named on stderr as
 * Z63_MCU_FRAME (z63_mcu_link_frame).
 */
typedef struct Z63McuSpiLink {
    Z63Stm32 *mcu;                  /* the real MCU, nikon-z63-stm32.h */
    Z63Sio *sio;
    unsigned spi_inst;              /* 0 = SPI1 */
    unsigned sio_inst;              /* which serial instance it is on */
    uint64_t words;
    bool pumping;                   /* re-entrancy guard */
    uint32_t why;                   /* which guard reported */
    /* The current 128-word frame each way, for z63_mcu_link_frame(). */
    uint8_t frame[2][256];
    unsigned at;                    /* words of the current frame so far */
    GHashTable *kinds;              /* (dir, family, route, kind) -> count */
    bool f1r3_seen;                 /* the real 0x0A frame has been seen */
} Z63McuSpiLink;

/* One exchange's two words. `tx` is what the MCU puts on the wire and `rx`
 * is what comes back; z63_sio_clock() hands the SIO's word to the callback
 * and takes the return as the word shifted in. */
typedef struct Z63McuSpiXfer {
    uint16_t tx, rx;
} Z63McuSpiXfer;

/* mcu-f1r3-keepalive=: DECLARED, synthetic (see z63_mcu_f1r3_try). */
void z63_mcu_f1r3_try(NikonZ63State *s);
uint16_t z63_mcu_spi_shift(void *opaque, unsigned inst, uint16_t out);
void z63_mcu_link_frame(Z63McuSpiLink *l, unsigned dir);
void z63_mcu_link_note(Z63McuSpiLink *l, uint16_t out, uint16_t in);
uint16_t z63_real_mcu_spi_peer(void *opaque, unsigned inst,
                                      uint16_t out);
void z63_mcu_link_pump(Z63McuSpiLink *l);
void z63_mcu_link_kick(void *opaque, unsigned inst);
void z63_mcu_links_pump(void *opaque);
void z63_mcu_spi_peer_setup(NikonZ63State *s, const char *spec);

/* ------------------------------------------------------------------ */
/*
 * mcu-f1r3-keepalive=<seconds>: DECLARED, synthetic. Feed the body MCU one
 * family 1 route 3 kind 0x0A link frame every <seconds> while the SPI1
 * bridge is up and the EXPEED has nothing of its own waiting to go out.
 *
 * Why: the A53 firmware builds and sends this frame from exactly one site
 * (0x40CE0F5C -> send API 0x40C8FF78) and only once per boot. The MCU
 * arms an eight-second (0x0A tick) countdown when that exchange completes
 * and resets the SoC through AIRCR.SYSRESETREQ when the countdown expires,
 * which is the guest-reset this project has been chasing. This option puts
 * the same frame on the same wire periodically, from the model side, so
 * the countdown is re-armed; nothing on the A53 side is modified.
 *
 * The frame is the one the A53's own link layer builds (frame buffer
 * 0x0A02FB1050: 8-byte header copied from the message descriptor, body
 * from +8, [0xfc] count, [0xfd] index, [0xff] = ~sum of [0..0xfe]). Its
 * bytes are the ones the frame log shows for the real frame ("family 1
 * route 3 kind 10 len 8 ... 0a 00 00 00 01 0a 0a 01"); the header bytes
 * [4..7] never appear in that log and are declared zero.
 *
 * When matters as much as what: the MCU enables its own SPI1 only around a
 * transfer, and its RX DMA stream is only armed while it is waiting for a
 * frame. A tick on a fixed phase therefore usually lands on a switched-off
 * part (measured: 60 s with keepalive=5 produced no frame at all). So the
 * timer only moves a deadline, and the attempt happens on the link's own
 * kick path, where the MCU has just armed a *fresh* RX window. Feeding also
 * waits until the firmware's own 0x0A has gone out: a synthetic frame that
 * lands first takes the MCU's only RX window away from the boot exchange and
 * the guest never reaches the UI (measured, out/smoke60e). Every fed frame
 * prints one [SYNTH] line, and synthetic frames never enter the
 * Z63_MCU_FRAME accounting.
 */
#define Z63_F1R3_FRAME_BYTES 256
#define Z63_F1R3_FRAME_WORDS 128
void z63_mcu_f1r3_build(uint8_t *f);
unsigned z63_mcu_f1r3_feed(Z63McuSpiLink *l, const uint8_t *f);
void z63_mcu_f1r3_skip(NikonZ63State *s, Z63McuSpiLink *l, unsigned why);
void z63_mcu_f1r3_keepalive_tick(void *opaque);
void z63_init(MachineState *machine);
void z63_machine_instance_init(Object *obj);
void z63_prop_get_soc_revision(Object *obj, Visitor *v, const char *name,
                                      void *opaque, Error **errp);
void z63_prop_set_soc_revision(Object *obj, Visitor *v, const char *name,
                                      void *opaque, Error **errp);
void z63_prop_get_soc_chip_id(Object *obj, Visitor *v, const char *name,
                                     void *opaque, Error **errp);
void z63_prop_set_soc_chip_id(Object *obj, Visitor *v, const char *name,
                                     void *opaque, Error **errp);
char *z63_prop_get_li_image(Object *obj, Error **errp);
void z63_prop_set_li_image(Object *obj, const char *value, Error **errp);
void z63_prop_get_gpio_input(Object *obj, Visitor *v, const char *name,
                                    void *opaque, Error **errp);
void z63_prop_set_gpio_input(Object *obj, Visitor *v, const char *name,
                                    void *opaque, Error **errp);
char *z63_prop_get_nand(Object *obj, Error **errp);
void z63_prop_set_nand(Object *obj, const char *value, Error **errp);
char *z63_prop_get_snor_user(Object *obj, Error **errp);
void z63_prop_set_snor_user(Object *obj, const char *value,
                                   Error **errp);
bool z63_prop_get_noc_windows(Object *obj, Error **errp);
void z63_prop_set_noc_windows(Object *obj, bool value, Error **errp);
char *z63_prop_get_scanout_dump(Object *obj, Error **errp);
void z63_prop_set_scanout_dump(Object *obj, const char *value,
                                      Error **errp);
char *z63_prop_get_scanout_live(Object *obj, Error **errp);
void z63_prop_set_scanout_live(Object *obj, const char *value,
                                      Error **errp);
char *z63_prop_get_toplcd_live(Object *obj, Error **errp);
void z63_prop_set_toplcd_live(Object *obj, const char *value,
                                     Error **errp);
bool z63_prop_get_camctl(Object *obj, Error **errp);
void z63_prop_set_camctl(Object *obj, bool value, Error **errp);
bool z63_prop_get_service_core_events(Object *obj, Error **errp);
void z63_prop_set_service_core_events(Object *obj, bool value,
                                             Error **errp);
bool z63_prop_get_cfexpress(Object *obj, Error **errp);
void z63_prop_set_cfexpress(Object *obj, bool value, Error **errp);
bool z63_prop_get_cfexpress_card(Object *obj, Error **errp);
void z63_prop_set_cfexpress_card(Object *obj, bool value, Error **errp);
bool z63_prop_get_z9_capture(Object *obj, Error **errp);
void z63_prop_set_z9_capture(Object *obj, bool value, Error **errp);
char *z63_prop_get_z9_capture_props(Object *obj, Error **errp);
void z63_prop_set_z9_capture_props(Object *obj, const char *value,
                                          Error **errp);
char *z63_prop_get_z9_capture_raw(Object *obj, Error **errp);
void z63_prop_set_z9_capture_raw(Object *obj, const char *value,
                                        Error **errp);
bool z63_prop_get_capsync(Object *obj, Error **errp);
void z63_prop_set_capsync(Object *obj, bool value, Error **errp);
char *z63_prop_get_imu_mg(Object *obj, Error **errp);
void z63_prop_set_imu_mg(Object *obj, const char *value, Error **errp);
char *z63_prop_get_imu_dps(Object *obj, Error **errp);
void z63_prop_set_imu_dps(Object *obj, const char *value, Error **errp);
void z63_prop_get_i2c_ns(Object *obj, Visitor *v, const char *name,
                                void *opaque, Error **errp);
void z63_prop_set_i2c_ns(Object *obj, Visitor *v, const char *name,
                                void *opaque, Error **errp);
void z63_prop_get_imu_ppm(Object *obj, Visitor *v, const char *name,
                                 void *opaque, Error **errp);
void z63_prop_set_imu_ppm(Object *obj, Visitor *v, const char *name,
                                 void *opaque, Error **errp);
char *z63_prop_get_mcu_keys(Object *obj, Error **errp);
char *z63_prop_get_movie_out(Object *obj, Error **errp);
void z63_prop_set_movie_out(Object *obj, const char *value,
                                   Error **errp);
bool z63_prop_get_lens(Object *obj, Error **errp);
void z63_prop_set_lens(Object *obj, bool value, Error **errp);
char *z63_prop_get_lens_replies(Object *obj, Error **errp);
void z63_prop_set_lens_replies(Object *obj, const char *value,
                                      Error **errp);
bool z63_prop_get_usb_cable(Object *obj, Error **errp);
void z63_prop_set_usb_cable(Object *obj, bool value, Error **errp);
bool z63_prop_get_body_resume(Object *obj, Error **errp);
void z63_prop_set_body_resume(Object *obj, bool value, Error **errp);
char *z63_prop_get_usbip(Object *obj, Error **errp);
void z63_prop_set_usbip(Object *obj, const char *value, Error **errp);
char *z63_prop_get_power_off(Object *obj, Error **errp);
void z63_prop_set_power_off(Object *obj, const char *value,
                                   Error **errp);
char *z63_prop_get_mcu_rtc(Object *obj, Error **errp);
void z63_prop_set_mcu_rtc(Object *obj, const char *value,
                                 Error **errp);
char *z63_prop_get_touch(Object *obj, Error **errp);
void z63_prop_set_touch(Object *obj, const char *value, Error **errp);
void z63_prop_set_mcu_keys(Object *obj, const char *value,
                                  Error **errp);
char *z63_prop_get_sio_sink(Object *obj, Error **errp);
void z63_prop_set_sio_sink(Object *obj, const char *value,
                                  Error **errp);
bool z63_prop_get_audio_codec(Object *obj, Error **errp);
void z63_prop_set_audio_codec(Object *obj, bool value, Error **errp);
bool z63_prop_get_storage_caps_stub(Object *obj, Error **errp);
void z63_prop_set_storage_caps_stub(Object *obj, bool value,
                                           Error **errp);
bool z63_prop_get_mcu_peer(Object *obj, Error **errp);
void z63_prop_set_mcu_peer(Object *obj, bool value, Error **errp);
bool z63_prop_get_li_wait_ipc(Object *obj, Error **errp);
void z63_prop_set_li_wait_ipc(Object *obj, bool value, Error **errp);
bool z63_prop_get_gfx_skip(Object *obj, Error **errp);
bool z63_prop_get_snor_save(Object *obj, Error **errp);
void z63_prop_set_snor_save(Object *obj, bool value, Error **errp);
void z63_prop_set_gfx_skip(Object *obj, bool value, Error **errp);
bool z63_prop_get_image_in_dram(Object *obj, Error **errp);
void z63_prop_set_image_in_dram(Object *obj, bool value, Error **errp);
char *z63_prop_get_loader(Object *obj, Error **errp);
void z63_prop_set_loader(Object *obj, const char *value, Error **errp);
char *z63_prop_get_mcu_image(Object *obj, Error **errp);
void z63_prop_set_mcu_image(Object *obj, const char *value, Error **errp);
void z63_prop_get_f1r3_keepalive(Object *obj, Visitor *v,
                                        const char *name, void *opaque,
                                        Error **errp);
void z63_prop_set_f1r3_keepalive(Object *obj, Visitor *v,
                                        const char *name, void *opaque,
                                        Error **errp);
char *z63_prop_get_mcu_spi_peer(Object *obj, Error **errp);
void z63_prop_set_mcu_spi_peer(Object *obj, const char *value,
                                      Error **errp);
char *z63_prop_get_mcu_pins(Object *obj, Error **errp);
void z63_prop_set_mcu_pins(Object *obj, const char *value, Error **errp);
char *z63_prop_get_mcu_wires(Object *obj, Error **errp);
void z63_prop_set_mcu_wires(Object *obj, const char *value,
                                   Error **errp);
bool z63_prop_get_rom_page_stub(Object *obj, Error **errp);
void z63_prop_set_rom_page_stub(Object *obj, bool value, Error **errp);
void z63_prop_get_cpu3_entry(Object *obj, Visitor *v, const char *name,
                                    void *opaque, Error **errp);
void z63_prop_set_cpu3_entry(Object *obj, Visitor *v, const char *name,
                                    void *opaque, Error **errp);
void z63_machine_class_init(ObjectClass *oc, const void *data);
extern const TypeInfo z63_machine_info;

/*
 * The body MCU on its own, for bringing its image up without the A53
 * cluster: -machine nikon-z63-mcu -kernel <mcu-image.bi>. The same
 * Z63Stm32 is what the main machine will carry. See nikon-z63-stm32.h.
 */
#define TYPE_NIKON_Z63_MCU MACHINE_TYPE_NAME("nikon-z63-mcu")

typedef struct NikonZ63McuMachine {
    MachineState parent;
    Z63Stm32 mcu;
    char *pins;
    bool built;
} NikonZ63McuMachine;
void z63_mcu_machine_init(MachineState *machine);
char *z63_mcu_machine_get_pins(Object *obj, Error **errp);
void z63_mcu_machine_set_pins(Object *obj, const char *value,
                                     Error **errp);
void z63_mcu_machine_class_init(ObjectClass *oc, const void *data);
extern const TypeInfo z63_mcu_machine_info;
void z63_machine_init(void);

#endif /* HW_ARM_NIKON_Z63_INTERNAL_PUBLIC_H */
