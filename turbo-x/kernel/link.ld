/* XHG Turbo X kernel link script.
 * VMA follows the existing 64-bit baseline: kernel linked at 0x4000000,
 * loaded at LMA 0x9000. BSS must stay below the 5 MiB red line.
 * Section boundary symbols are used by vm.c for W^X page permissions.
 */
ENTRY(entry64_c)

SECTIONS
{
    . = 0x4000000;

    .text 0x4000000 : AT(0x9000) {
        __text_start = .;
        build/entry.o(.text)
        *(.text*)
        __text_end = .;
    }

    .rodata : AT( ADDR(.rodata) - 0x4000000 + 0x9000 ) {
        __ro_start = .;
        *(.rodata*)
        __ro_end = .;
    }

    . = ALIGN(4096);
    .data : AT( ADDR(.data) - 0x4000000 + 0x9000 ) {
        __data_start = .;
        *(.data*)
        __data_end = .;
    }

    .bss : {
        __bss_start = .;
        *(.bss*) *(COMMON)
        __bss_end = .;
    }

    ASSERT(__bss_end <= 0x4500000, "BSS overflows the 5 MiB red line (0x4500000)")

    /DISCARD/ : { *(.eh_frame*) *(.comment*) }
}
