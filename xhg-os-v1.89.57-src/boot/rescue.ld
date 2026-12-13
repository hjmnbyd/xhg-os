/* XHG OS v1.64 — 救援内核链接脚本
   装载地址 0x6000（stage2 恒等映射区，避开 0x8000 的 stage2/内核）。
   镜像 + BSS 必须压在 0x7800 以下（0x7800~0x7BFF 留给栈，
   0x7C00 是引导扇区），build.sh 有 6KB 上限把关。 */

ENTRY(rescue_entry)

SECTIONS
{
    . = 0x6000;

    .text : {
        boot/rescue_entry.o(.text)
        *(.text*)
    }

    .rodata : { *(.rodata*) }

    .data : { *(.data*) }

    . = ALIGN(8);
    r_bss_start = .;
    .bss : { *(.bss*) *(COMMON) }
    . = ALIGN(8);
    r_bss_end = .;

    /DISCARD/ : { *(.eh_frame*) *(.comment*) }

    ASSERT(r_bss_end <= 0x7800, "rescue image overflows into the stack zone (0x7800)")
}
