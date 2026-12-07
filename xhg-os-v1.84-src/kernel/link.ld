/* XHG OS v1.71 链接脚本：内核链接基址挪到 0x4000000（64MB）。
   装载地址不变（LMA 0x9000，boot.asm 读盘照旧），AT() 把虚拟/装载
   地址分开——objcopy -O binary 按 LMA 平铺，磁盘镜像布局不受影响。
   BSS 红线从 0x9C000 放大到 5MB（__bss_end ≤ 0x4500000）。 */
ENTRY(entry64_c)

SECTIONS
{
    . = 0x4000000;

    /* LMA = VMA - 0x4000000 + 0x9000（VMA 0x4000000 ↔ LMA 0x9000）。
       每段单独 AT，段间对齐空隙在装载侧原样保留——stage2 整片
       拷到 P 后，虚拟偏移 = 物理偏移，细页表映射才不会错位。 */
    .text 0x4000000 : AT(0x9000) {
        kernel/kernel_entry.o(.text)
        *(.text*)
    }

    .rodata : AT( ADDR(.rodata) - 0x4000000 + 0x9000 ) { *(.rodata*) }

    /* v1.0：只读区（.text+.rodata）到这里的边界，页保护用。
       必须 4KB 对齐，否则同页的数据段会被误锁成只读 */
    . = ALIGN(4096);
    __ro_end = .;

    .data : AT( ADDR(.data) - 0x4000000 + 0x9000 ) { *(.data*) }

    .bss : { *(.bss*) *(COMMON) }
    __bss_end = .;
    /* v1.71：BSS 红线 5MB。内核区细页表映射到 0x4600000（三张 PT，
       PD[32..34]），栈顶 0x4504000——BSS 再长就顶栈了 */
    ASSERT(__bss_end <= 0x4500000, "BSS overflows the 5MB red line (0x4500000)")

    /DISCARD/ : { *(.eh_frame*) *(.comment*) }
}
