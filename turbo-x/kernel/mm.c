/* Bump-allocation kernel heap skeleton. Free-list reuse is added later. */
#include "xhg.h"

static u8  kernel_heap[XHG_HEAP_SIZE];
static u64 heap_used;

void mm_init(void)
{
    heap_used = 0;
}

void *kmalloc(u64 size)
{
    if (size == 0)
        return 0;
    u64 aligned = (size + 15) & ~(u64)15;
    if (heap_used + aligned > XHG_HEAP_SIZE)
        return 0;

    void *p = &kernel_heap[heap_used];
    heap_used += aligned;
    return p;
}

void kfree(void *p)
{
    /* V0.4 bump allocator: freeing is a placeholder until free-block metadata
     * is introduced. The pointer range remains owned by the static heap. */
    (void)p;
}

u64 kmalloc_used(void)
{
    return heap_used;
}
