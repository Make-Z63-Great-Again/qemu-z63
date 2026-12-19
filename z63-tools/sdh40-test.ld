ENTRY(_start)
SECTIONS {
    . = 0x40160000;
    .text : { *(.text._start) *(.text*) *(.rodata*) }
    /DISCARD/ : { *(.comment*) *(.note*) *(.eh_frame*) }
}
