/* Page-table skeleton. Real 4-level mapping and W^X enforcement follow the
 * ring-3 memory isolation milestone. */
#include "xhg.h"

static u64 pml4[512];
static u64 pdpt[512];
static u64 pd[512];
static u64 pt[512];

void vm_init(void)
{
    /* BSS is zeroed by the boot stage; arrays are ready for future mappings. */
    (void)pml4;
    (void)pdpt;
    (void)pd;
    (void)pt;
}

i32 vm_map_region(u64 virt, u64 phys, u64 pages, u32 flags)
{
    (void)virt;
    (void)phys;
    (void)pages;
    (void)flags;
    return XHG_ENOSYS;
}
