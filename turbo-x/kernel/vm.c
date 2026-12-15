/* V0.5 real paging: build a 4-level page table, identity-map low memory,
 * split the kernel image by section permissions (W^X), and switch CR3.
 *
 * The boot stage already enabled long mode and paging; this module replaces
 * its tables with our own. Identity mapping keeps the currently executing
 * code, stack and VGA buffer reachable across the CR3 switch.
 */
#include "xhg.h"

/* PTE flags come from xhg.h. */
#define MB2     (2ULL * 1024 * 1024)
#define PAGE4K  4096ULL

/* Static tables in BSS, page-aligned. */
static u64 pml4[512] __attribute__((aligned(4096)));
static u64 pdpt[512] __attribute__((aligned(4096)));
static u64 pd[512]  __attribute__((aligned(4096)));
static u64 pt_kern[512] __attribute__((aligned(4096)));

/* V1.0: small pool of page tables for user-space mappings. */
static u64 user_table_pool[16][512] __attribute__((aligned(4096)));
static u32 user_table_used;

/* V1.0: physical page bump allocator for user segments. The region 0x1000000
 * (16 MB) is identity-mapped and free; the kernel can copy into it directly. */
#define USER_PHYS_BASE  0x1000000ULL
#define USER_PHYS_PAGES 64
static u64 user_phys_next;

static u64 *alloc_table(void)
{
    if (user_table_used >= 16)
        return 0;
    u64 *t = user_table_pool[user_table_used++];
    for (u32 i = 0; i < 512; i++)
        t[i] = 0;
    return t;
}

u64 vm_alloc_phys(u64 pages)
{
    if (pages == 0 || user_phys_next + pages > USER_PHYS_PAGES)
        return 0;
    u64 p = USER_PHYS_BASE + user_phys_next * PAGE4K;
    user_phys_next += pages;
    return p;
}

/* Linker-provided section boundaries for W^X split. */
extern u64 __text_start, __text_end;
extern u64 __ro_start, __ro_end;
extern u64 __data_start, __data_end;
extern u64 __bss_start, __bss_end;

static u64 current_cr3;

/* Permission flags for a kernel virtual page.
 * text: read+execute, no write; rodata: read-only, no execute;
 * data/bss: read-write, no execute. */
static u64 kern_page_flags(u64 virt)
{
    if (virt >= (u64)&__text_start && virt < (u64)&__text_end)
        return PTE_P;
    if (virt >= (u64)&__ro_start && virt < (u64)&__ro_end)
        return PTE_P | PTE_XD;
    return PTE_P | PTE_RW | PTE_XD;
}

void vm_init(void)
{
    for (u32 i = 0; i < 512; i++) {
        pml4[i] = 0;
        pdpt[i] = 0;
        pd[i] = 0;
        pt_kern[i] = 0;
    }

    /* PML4[0] -> PDPT, PDPT[0] -> PD. */
    pml4[0] = (u64)&pdpt | PTE_P | PTE_RW;
    pdpt[0] = (u64)&pd | PTE_P | PTE_RW;

    /* Identity map 0..128 MB with 2 MB large pages, except the kernel slot
     * 0x4000000-0x41FFFFF which uses a 4 KB PT for W^X split. */
    for (u32 i = 0; i < 64; i++) {
        if (i == 2)
            continue;
        pd[i] = (u64)i * MB2 | PTE_P | PTE_RW | PTE_PS;
    }

    /* Kernel slot: 4 KB pages, permissions per section. */
    pd[2] = (u64)&pt_kern | PTE_P | PTE_RW;
    for (u32 i = 0; i < 512; i++) {
        u64 virt = 0x4000000ULL + (u64)i * PAGE4K;
        pt_kern[i] = virt | kern_page_flags(virt);
    }

    /* Switch CR3; writing CR3 flushes the TLB. */
    asm volatile("mov %0, %%cr3" :: "r"((u64)&pml4) : "memory");
    asm volatile("mov %%cr3, %0" : "=r"(current_cr3) : : "memory");
}

i32 vm_map_region(u64 virt, u64 phys, u64 pages, u32 flags)
{
    (void)flags;
    if ((virt & 0xFFF) || (phys & 0xFFF) || pages == 0)
        return XHG_EINVAL;
    /* V0.5: identity 2 MB mapping for low memory only. A general user-space
     * mapper arrives with the ring-3 ELF loader milestone. */
    if (virt != phys)
        return XHG_ENOSYS;
    u64 start = virt / MB2;
    u64 count = (pages * PAGE4K + MB2 - 1) / MB2;
    if (start + count > 64)
        return XHG_ERANGE;
    for (u64 i = 0; i < count; i++) {
        u64 idx = start + i;
        if (idx == 2)
            return XHG_ENOSYS; /* kernel slot uses the 4 KB PT */
        pd[idx] = (idx * MB2) | PTE_P | PTE_RW | PTE_PS;
    }
    return XHG_OK;
}

/* V1.0: map a user virtual region with U/S set. Walks/creates PML4/PDPT/PD/PT
 * as needed and splits an existing 2 MB large page when the target falls in
 * one. flags: PTE_RW (writable), PTE_XD (non-executable); PTE_P|PTE_US always. */
i32 vm_map_user(u64 virt, u64 phys, u64 pages, u64 flags)
{
    if ((virt & 0xFFF) || (phys & 0xFFF) || pages == 0)
        return XHG_EINVAL;

    u64 pml4i = (virt >> 39) & 0x1FF;
    u64 pdpti = (virt >> 30) & 0x1FF;
    u64 pdi   = (virt >> 21) & 0x1FF;
    u64 pti   = (virt >> 12) & 0x1FF;

    /* Every level of the walk must carry U/S for ring-3 access; a supervisor
     * entry at PML4/PDPT/PD blocks user access even if the PTE has U/S. */
    if (!pml4[pml4i]) {
        u64 *p = alloc_table();
        if (!p) return XHG_ENOMEM;
        pml4[pml4i] = (u64)p | PTE_P | PTE_RW | PTE_US;
    }
    u64 *pdpt = (u64 *)(pml4[pml4i] & ~0xFFFULL);
    if (!pdpt[pdpti]) {
        u64 *p = alloc_table();
        if (!p) return XHG_ENOMEM;
        pdpt[pdpti] = (u64)p | PTE_P | PTE_RW | PTE_US;
    }
    u64 *pd = (u64 *)(pdpt[pdpti] & ~0xFFFULL);
    if (!pd[pdi]) {
        u64 *p = alloc_table();
        if (!p) return XHG_ENOMEM;
        pd[pdi] = (u64)p | PTE_P | PTE_RW | PTE_US;
    } else if (pd[pdi] & PTE_PS) {
        /* Split the 2 MB large page into a 4 KB PT, identity-mapping it. */
        u64 *pt = alloc_table();
        if (!pt) return XHG_ENOMEM;
        u64 base = pdi * MB2;
        for (u32 i = 0; i < 512; i++)
            pt[i] = (base + i * PAGE4K) | PTE_P | PTE_RW;
        pd[pdi] = (u64)pt | PTE_P | PTE_RW | PTE_US;
    }
    u64 *pt = (u64 *)(pd[pdi] & ~0xFFFULL);
    for (u64 i = 0; i < pages; i++) {
        u64 f = PTE_P | PTE_US;
        if (flags & PTE_RW) f |= PTE_RW;
        if (flags & PTE_XD) f |= PTE_XD;
        pt[pti + i] = (phys + i * PAGE4K) | f;
    }
    return XHG_OK;
}

u64 vm_get_cr3(void)
{
    return current_cr3;
}

void vm_print_status(void)
{
    console_puts("Paging: active, CR3=");
    char tmp[20];
    u64 v = current_cr3;
    i32 n = 0;
    if (v == 0) {
        console_putc('0');
    } else {
        while (v) {
            tmp[n++] = "0123456789abcdef"[v & 0xF];
            v >>= 4;
        }
        while (n > 0)
            console_putc(tmp[--n]);
    }
    console_puts("\nW^X: text r-x, rodata r--, data/bss rw-\n");
}
