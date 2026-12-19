/* MiniOS v1.1 用户程序链接脚本：固定在 0x200000（用户区开头） */
ENTRY(app_main)
SECTIONS {
    . = 0x200000;
    .text : { *(.text.entry) *(.text*) }
    .rodata : { *(.rodata*) }
    .data : { *(.data*) }
    .bss : { *(.bss*) }
    /DISCARD/ : { *(.eh_frame*) *(.comment*) }
}
