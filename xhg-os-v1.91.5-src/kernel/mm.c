/* ============================================================
 * MiniOS v0.9 — 简单内存分配器（带越界检测）
 * 静态堆 + 空闲链表，首次适配；释放时合并相邻空闲块。
 * 每块前面挂一个头：{魔数, 大小, 是否占用, 下一块}。
 * v0.9：头带魔数，数据区后面藏 8 字节尾哨兵——
 *   kfree 时头不对 = 块被踩坏，拒绝释放；
 *   哨兵被踩 = 有人写越界了，报警后修好继续释放。
 * ============================================================ */
#include "kernel.h"

/* v1.16：堆从 64KB 静态数组搬到固定地址 0x600000（用户区顶上、pd[3] 那 2MB），
   大小 2MB。stage2 建页表时把前 1GB 全铺了 2MB 大页（P|RW），
   vm_init 只给用户区加了 USER 位，这段保持内核专属——正好拿来当堆。
   v1.34：堆起点挪到 0x610000——前面 4 页（0x600000~0x610000）
   让给用户区细页表（vm.c 的 W^X），堆缩到约 1.94MB。
   v1.71：用户区要扩成整块 0x200000~0x3600000（52MB），brk 从程序区
   一路往上长，不能被堆卡腰——堆整体搬去 0x3E00000（pd[31]，KASLR
   下限 0x4000000 正下方），大小不变。 */
#define HEAP_BASE  0x3E00000UL
#define HEAP_SIZE  (0x1F0000u)
#define HDR_MAGIC  0xA55A5AA5u
#define TAIL_MAGIC 0x5AA5A55Au

struct block {
    u32 magic;             /* v0.9：占用块的头魔数 */
    u32 size;              /* 数据区大小（含尾哨兵，不含头） */
    u32 used;
    struct block *next;
};

static struct block *free_list = 0;
static u32 mem_used = 0;

void mm_init(void) {
    free_list = (struct block *)HEAP_BASE;
    free_list->magic = 0;                /* 空闲块不用魔数 */
    free_list->size = HEAP_SIZE - sizeof(struct block);
    free_list->used = 0;
    free_list->next = 0;
    mem_used = 0;
}

void *kmalloc(u32 n) {
    if (n == 0) n = 1;
    n = ((n + 7) & ~7u) + 8;             /* 8 对齐 + 8 字节尾哨兵 */
    for (struct block *b = free_list; b; b = b->next) {
        if (b->used || b->size < n) continue;
        /* 剩余够大就切分，尾部留成新空闲块 */
        if (b->size >= n + sizeof(struct block) + 8) {
            struct block *nb = (struct block *)((u8 *)b + sizeof(struct block) + n);
            nb->magic = 0;
            nb->size = b->size - n - sizeof(struct block);
            nb->used = 0;
            nb->next = b->next;
            b->size = n;
            b->next = nb;
        }
        b->used = 1;
        b->magic = HDR_MAGIC;
        mem_used += b->size;
        /* 尾哨兵：紧贴用户数据后面 */
        *(u32 *)((u8 *)b + sizeof(struct block) + b->size - 8) = TAIL_MAGIC;
        return (u8 *)b + sizeof(struct block);
    }
    return 0;                              /* 找不到合适的块 */
}

void kfree(void *p) {
    if (!p) return;
    struct block *b = (struct block *)p - 1;
    if (b->magic != HDR_MAGIC) {
        printf("[mm] kfree: bad block header, refuse!\n");
        return;
    }
    u32 tail = *(u32 *)((u8 *)p + b->size - 8);
    if (tail != TAIL_MAGIC) {
        printf("[mm] heap overflow detected! sentinel smashed, repaired.\n");
        *(u32 *)((u8 *)p + b->size - 8) = TAIL_MAGIC;
    }
    if (!b->used) return;                  /* 重复释放，忽略 */
    b->used = 0;
    b->magic = 0;
    mem_used -= b->size;
    /* 一趟扫描：相邻空闲块就手拉手合并 */
    for (struct block *c = free_list; c && c->next; c = c->next) {
        if (!c->used && !c->next->used &&
            (u8 *)c + sizeof(struct block) + c->size == (u8 *)c->next) {
            c->size += sizeof(struct block) + c->next->size;
            c->next = c->next->next;
        }
    }
}

void mem_stats(u32 *total, u32 *used, u32 *free_) {
    *total = HEAP_SIZE;
    *used = mem_used;
    *free_ = HEAP_SIZE - sizeof(struct block) - mem_used;
}
