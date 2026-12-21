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

/* Static tables in BSS, page-aligned. pml4 is non-static so the trap stubs
 * (isr.S) can load its physical address to switch CR3 on entry (V1.8). */
u64 pml4[512] __attribute__((aligned(4096)));
static u64 pdpt[512] __attribute__((aligned(4096)));
static u64 pd[512]  __attribute__((aligned(4096)));
static u64 pt_kern[512] __attribute__((aligned(4096)));

/* V1.1: per-process PML4 pools and per-space page-table pool. V1.11: raised
 * from 4 to 8 to fit the 6-process FIFO/timeout regression. V1.13: raised
 * table pool 32->128 and phys pages 64->128 to fit the 7-process SEM2 test. */
#define USER_PML4_POOL 8
static u64 user_pml4_pool[USER_PML4_POOL][512] __attribute__((aligned(4096)));
static u32 user_pml4_used;
static u64 user_table_pool2[128][512] __attribute__((aligned(4096)));
static u32 user_table2_used;

/* V1.0: physical page bump allocator for user segments. The region 0x1000000
 * (16 MB) is identity-mapped and free; the kernel can copy into it directly. */
#define USER_PHYS_BASE  0x1000000ULL
#define USER_PHYS_PAGES 128
static u64 user_phys_next;

/* V1.1: page-table allocator for per-process user address spaces. */
static u64 *alloc_table2(void)
{
    if (user_table2_used >= 128)
        return 0;
    u64 *t = user_table_pool2[user_table2_used++];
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

/* V1.8: allocate a fresh PML4 for a user process. The user PML4 holds the user
 * ELF/stack mappings (added later by vm_map_user_in) and maps low memory
 * 0..128 MB supervisor-only (U/S=0) so the C handler can run in this PML4 and
 * reach the console/IDT/GDT while ring-3 cannot read or write any of it. The
 * trap path stays in the user PML4; CR3 is restored to the target process on
 * exit. Returns the PML4 physical address, or 0. */
u64 vm_create_user_space(void)
{
    if (user_pml4_used >= USER_PML4_POOL)
        return 0;
    u64 *newp = user_pml4_pool[user_pml4_used++];
    for (u32 i = 0; i < 512; i++)
        newp[i] = 0;

    /* 1) Low memory 0..128 MB mapped supervisor-only (U/S=0) as 2 MB large pages.
     * This covers the kernel image, IDT/GDT/TSS, VGA buffer and the kernel stack
     * so the C handler can run in this PML4 and reach console/IDT/GDT. Ring-3
     * cannot read or write any of it; the isolation boundary is the U/S bit. */
    {
        u64 *pml4p = (u64 *)newp;
        u64 *pdpt = alloc_table2();
        u64 *pd = alloc_table2();
        if (!pdpt || !pd)
            return 0;
        pml4p[0] = (u64)pdpt | PTE_P | PTE_RW;
        pdpt[0] = (u64)pd | PTE_P | PTE_RW;
        for (u32 i = 0; i < 64; i++)
            pd[i] = (u64)i * MB2 | PTE_P | PTE_RW | PTE_PS;
    }

    return (u64)newp;
}

/* V1.8: kernel PML4 physical address for the trap stub CR3 switch. */
u64 vm_kernel_pml4_phys(void)
{
    return (u64)&pml4;
}

/* V1.9: attach a user process's high-half PML4 entries into the kernel PML4.
 * After the trap entry switches CR3 to the kernel PML4, the C handler runs in
 * the real kernel address space and needs to dereference user buffers (syscall
 * WRITE/READ/FWRITE/OPEN path). The user PML4's high-half entries (indices
 * 256..511, user virtual range) are copied into the kernel PML4 so the kernel
 * walks the same PDPT/PD/PT tables; low memory (index 0) stays the kernel's
 * own identity mapping and is never overwritten. Called on syscall entry. */
void vm_attach_user_space(u64 user_pml4_phys)
{
    if (!user_pml4_phys)
        return;
    u64 *src = (u64 *)user_pml4_phys;
    /* Copy every non-low-memory entry (indices 1..511); index 0 stays the
     * kernel's own W^X identity mapping. User ELF/stack live at 0x700000000000
     * which is PML4 index 224, so the range must start at 1, not 256. */
    for (u32 i = 1; i < 512; i++)
        pml4[i] = src[i];
}

/* V1.1: map a user virtual region into a specific PML4. Walks/creates
 * PML4/PDPT/PD/PT as needed and splits an existing 2 MB large page.
 * flags: PTE_RW (writable), PTE_XD (non-executable); PTE_P|PTE_US always. */
i32 vm_map_user_in(u64 pml4_phys, u64 virt, u64 phys, u64 pages, u64 flags)
{
    if ((virt & 0xFFF) || (phys & 0xFFF) || pages == 0 || !pml4_phys)
        return XHG_EINVAL;

    u64 *pml4p = (u64 *)pml4_phys;
    u64 pml4i = (virt >> 39) & 0x1FF;
    u64 pdpti = (virt >> 30) & 0x1FF;
    u64 pdi   = (virt >> 21) & 0x1FF;
    u64 pti   = (virt >> 12) & 0x1FF;

    /* Every level of the walk must carry U/S for ring-3 access; a supervisor
     * entry at PML4/PDPT/PD blocks user access even if the PTE has U/S. */
    if (!pml4p[pml4i]) {
        u64 *p = alloc_table2();
        if (!p) return XHG_ENOMEM;
        pml4p[pml4i] = (u64)p | PTE_P | PTE_RW | PTE_US;
    }
    u64 *pdpt = (u64 *)(pml4p[pml4i] & ~0xFFFULL);
    if (!pdpt[pdpti]) {
        u64 *p = alloc_table2();
        if (!p) return XHG_ENOMEM;
        pdpt[pdpti] = (u64)p | PTE_P | PTE_RW | PTE_US;
    }
    u64 *pd = (u64 *)(pdpt[pdpti] & ~0xFFFULL);
    if (!pd[pdi]) {
        u64 *p = alloc_table2();
        if (!p) return XHG_ENOMEM;
        pd[pdi] = (u64)p | PTE_P | PTE_RW | PTE_US;
    } else if (pd[pdi] & PTE_PS) {
        /* Split the 2 MB large page into a 4 KB PT, identity-mapping it. */
        u64 *pt = alloc_table2();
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

/* V1.0: map a user virtual region into the global pml4 (legacy single-process
 * path). Delegates to vm_map_user_in. */
i32 vm_map_user(u64 virt, u64 phys, u64 pages, u64 flags)
{
    return vm_map_user_in((u64)&pml4, virt, phys, pages, flags);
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
