/* GDT and TSS for 64-bit Turbo X.
 *
 * V0.9: kernel code/data + user code/data descriptors.
 * V1.0: add a 64-bit TSS descriptor and load it with ltr; rsp0 points to a
 * dedicated kernel stack so int 0x80 from ring 3 switches to a valid stack.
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

/* 64-bit TSS layout: rsp0 sits at offset 4 (right after the 4-byte reserved),
 * NOT at offset 8. Packed so the compiler does not insert padding before rsp0;
 * otherwise the CPU reads a garbage non-canonical rsp0 and #GP on int 0x80. */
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
} __attribute__((packed));

/* V1.0: dedicated kernel stack for ring-3 -> ring-0 transitions (int 0x80). */
static u8 syscall_stack[4096] __attribute__((aligned(16)));

static struct gdt_entry gdt[10];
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

/* 64-bit TSS descriptor occupies 16 bytes (idx 5 low, idx 6 high). */
static void gdt_set_tss(u32 idx, u64 base, u32 limit)
{
    gdt[idx].limit_low = (u16)(limit & 0xFFFF);
    gdt[idx].base_low = (u16)(base & 0xFFFF);
    gdt[idx].base_mid = (u8)((base >> 16) & 0xFF);
    gdt[idx].access = 0x89;   /* present, DPL0, type 0x9 = 64-bit TSS available */
    gdt[idx].flags_limit = 0x00;
    gdt[idx].base_high = (u8)((base >> 24) & 0xFF);

    gdt[idx + 1].limit_low = 0;
    gdt[idx + 1].base_low = (u16)((base >> 32) & 0xFFFF);
    gdt[idx + 1].base_mid = (u8)((base >> 48) & 0xFF);
    gdt[idx + 1].access = 0;
    gdt[idx + 1].flags_limit = 0;
    gdt[idx + 1].base_high = 0;
}

void gdt_init(void)
{
    for (u32 i = 0; i < 10; i++)
        gdt_set_entry(i, 0, 0);

    /* Null, kernel code, kernel data, user code, user data, TSS.
     * 64-bit code segments need G=1,L=1 (flags 0x0A -> 0xAF), not D=1;
     * a 16-bit code target makes the CPU reject the interrupt gate (#GP e=0008). */
    gdt_set_entry(1, 0x9A, 0x0A);   /* 0x08 kernel code */
    gdt_set_entry(2, 0x92, 0x0C);   /* 0x10 kernel data */
    gdt_set_entry(3, 0xFA, 0x0A);   /* 0x18 user code (DPL3) */
    gdt_set_entry(4, 0xF2, 0x0C);   /* 0x20 user data (DPL3) */

    /* TSS rsp0: top of the dedicated syscall stack. */
    tss.rsp0 = (u64)syscall_stack + sizeof(syscall_stack);
    tss.rsp1 = 0;
    tss.rsp2 = 0;
    gdt_set_tss(5, (u64)&tss, sizeof(tss) - 1);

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

    /* Load TSS so ring-3 int 0x80 switches to rsp0. */
    asm volatile("ltr %0" :: "r"((u16)0x28));
}
