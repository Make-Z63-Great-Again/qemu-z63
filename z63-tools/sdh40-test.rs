#![no_std]
#![no_main]

use core::arch::global_asm;
use core::panic::PanicInfo;

#[panic_handler]
fn panic(_: &PanicInfo) -> ! {
    loop {}
}

global_asm!(
    r#"
    .section .text._start, "ax"
    .global _start
_start:
    /* MFENCE equivalent: DSB SY before device writes. */
    dsb sy

    /* ---- CMD18: read one 512-byte block at byte offset 0 ---- */
    ldr x9, =0x17828200
    mov w10, #512
    str w10, [x9, #0x80]       /* UHS-II block size */
    mov w10, #1
    str w10, [x9, #0x84]       /* UHS-II block count */
    ldr w10, =0x12000010       /* header DCMD, SD opcode 18 */
    str w10, [x9, #0x88]
    mov w10, #0
    str w10, [x9, #0x8c]       /* bswap32(byte address 0) */
    mov w10, #1
    rev w11, w10
    str w11, [x9, #0x90]       /* transfer length payload */
    str wzr, [x9, #0x94]
    str wzr, [x9, #0x98]
    ldr w10, =0x08204082       /* 8-byte DCMD + DATA + wait/read mode */
    str w10, [x9, #0x9c]

1:  ldr w10, [x9, #0x30]
    tst w10, #1
    b.eq 1b
    tst w10, #0x20
    b.eq 1b

    /* Drain 512 bytes / 128 words from the UHS-II PIO port. */
    ldr x12, =0x840001000
    mov w11, #128
2:  ldr w10, [x9, #0x20]
    str w10, [x12], #4
    subs w11, w11, #1
    b.ne 2b

    /* ---- CMD25: write those bytes back to byte offset 0x2000 ---- */
    mov w10, #512
    str w10, [x9, #0x80]
    mov w10, #1
    str w10, [x9, #0x84]
    ldr w10, =0x19000010       /* header DCMD, SD opcode 25 */
    str w10, [x9, #0x88]
    mov w10, #0x2000
    rev w11, w10
    str w11, [x9, #0x8c]       /* bswap32(byte address 0x2000) */
    mov w10, #1
    rev w11, w10
    str w11, [x9, #0x90]
    str wzr, [x9, #0x94]
    str wzr, [x9, #0x98]
    ldr w10, =0x08204092       /* DATA + write mode */
    str w10, [x9, #0x9c]

3:  ldr w10, [x9, #0x30]
    tst w10, #0x10
    b.eq 3b

    ldr x12, =0x840001000
    mov w11, #128
4:  ldr w10, [x12], #4
    str w10, [x9, #0x20]
    subs w11, w11, #1
    b.ne 4b

5:  ldr w10, [x9, #0x30]
    tst w10, #0x02
    b.eq 5b

    /* Publish completion in BUFFER_EXT for a host-side QMP probe. */
    ldr x12, =0x840002000
    ldr w10, =0x5a363353
    str w10, [x12]
    dsb sy
6:  wfe
    b 6b

    .ltorg
    "#,
    options(raw)
);
