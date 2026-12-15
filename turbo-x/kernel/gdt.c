/* GDT and TSS skeleton for 64-bit Turbo X.
 * Full ring-3 segment layout and AP bootstrap are added with the ELF loader.
 */
#include "xhg.h"

/* 硬件 GDT 描述符在长模式下仍是 8 字节（代码/数据段 base 仅 32 位）。
 * 不能加 base_upper/reserved，否则 CPU 按 8 字节步进索引会整体错位。 */
struct gdt_entry {
    u16 limit_low;
    u16 base_low;
    u8  base_mid;
    u8  access;
    u8  flags_limit;
    u8  base_high;
};

struct tss_block {
    u32 reserved0;
    u64 rsp0;
    u64 rsp1;
    u64 rsp2;
    u64 reserved1;
    u64 ist[7];
    u64 reserved2;
    u16 reserved3;
    u16 iomap_base;
};

static struct gdt_entry gdt[8];
static struct tss_block tss;

static void gdt_set_entry(u32 idx, u32 access, u32 flags)
{
    gdt[idx].limit_low = 0xFFFF;
    gdt[idx].base_low = 0;
    gdt[idx].base_mid = 0;
    gdt[idx].access = (u8)access;
    /* flags 是高半字节（G/D/L/AVL），必须左移 4 位，低半字节放 limit 高 4 位。 */
    gdt[idx].flags_limit = (u8)((flags << 4) | 0x0F);
    gdt[idx].base_high = 0;
}

void gdt_init(void)
{
    for (u32 i = 0; i < 8; i++)
        gdt_set_entry(i, 0, 0);

    /* Null descriptor, kernel code, kernel data, user code, user data, TSS.
     * 64-bit code segments need G=1,L=1 (flags 0x0A -> 0xAF), not D=1;
     * a 16-bit code target makes the CPU reject the interrupt gate (#GP e=0008). */
    gdt_set_entry(1, 0x9A, 0x0A);
    gdt_set_entry(2, 0x92, 0x0C);
    gdt_set_entry(3, 0xFA, 0x0A);
    gdt_set_entry(4, 0xF2, 0x0C);

    tss.rsp0 = 0x4504000;
    tss.rsp1 = 0;
    tss.rsp2 = 0;

    struct { u16 limit; u64 base; } __attribute__((packed)) gdtr;
    u16 selector = 0x10;
    gdtr.limit = (u16)sizeof(gdt) - 1;
    gdtr.base = (u64)&gdt;

    asm volatile("lgdt %0" :: "m"(gdtr));
    asm volatile("mov %0, %%ds" :: "r"(selector));
    asm volatile("mov %0, %%es" :: "r"(selector));
    asm volatile("mov %0, %%fs" :: "r"(selector));
    asm volatile("mov %0, %%gs" :: "r"(selector));
    asm volatile("mov %0, %%ss" :: "r"(selector));
}
