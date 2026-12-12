/* XHG Turbo X kernel link script.
 * VMA follows the existing 64-bit baseline: kernel linked at 0x4000000,
 * loaded at LMA 0x9000. BSS must stay below the 5 MiB red line.
 */
ENTRY(entry64_c)

SECTIONS
{
    . = 0x4000000;

    .text 0x4000000 : AT(0x9000) {
        build/entry.o(.text)
        *(.text*)
    }

    .rodata : AT( ADDR(.rodata) - 0x4000000 + 0x9000 ) { *(.rodata*) }

    . = ALIGN(4096);
    __ro_end = .;

    .data : AT( ADDR(.data) - 0x4000000 + 0x9000 ) { *(.data*) }

    .bss : { *(.bss*) *(COMMON) }
    __bss_end = .;

    ASSERT(__bss_end <= 0x4500000, "BSS overflows the 5 MiB red line (0x4500000)")

    /DISCARD/ : { *(.eh_frame*) *(.comment*) }
}
