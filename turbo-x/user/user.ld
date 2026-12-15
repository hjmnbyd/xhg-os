/* XHG Turbo X V1.3 — single-segment user linker script.
 *
 * The default ld script emits an extra read-only LOAD segment at
 * 0x6ffffffff000 for the ELF header; the kernel loader maps it too, which is
 * harmless but wasteful. This script places every section in one PT_LOAD at
 * 0x700000000000 so the loader maps a single segment. The loader derives
 * permissions from p_flags; the demo programs only need R/W/X in one segment.
 */
ENTRY(_start)

SECTIONS
{
    . = 0x700000000000;

    .text : {
        *(.text*)
    }

    .rodata : {
        *(.rodata*)
    }

    .data : {
        *(.data*)
    }

    .bss : {
        *(.bss*)
        *(COMMON)
    }

    /DISCARD/ : {
        *(.eh_frame*)
        *(.comment*)
        *(.note*)
    }
}
