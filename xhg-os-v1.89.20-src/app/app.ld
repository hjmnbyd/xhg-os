/* 演示程序链接脚本：固定在 0x200000，app_main 必须排第一 */
ENTRY(app_main)
SECTIONS {
    . = 0x200000;
    .text : { *(.text.entry) *(.text*) }
    .rodata : { *(.rodata*) }
    .data : { *(.data*) }
    .bss : { *(.bss*) }
}
