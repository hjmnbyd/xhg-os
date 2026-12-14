/* ============================================================
 * MiniOS v1.64 — 影子栈（CET 软件版）
 * 思路来自 Intel CET 的 shadow stack：受保护的函数在入口把
 * 返回地址抄一份压进影子栈，返回前再核对一遍——真栈上的
 * 返回地址被砸了（缓冲区溢出改写 saved RIP），影子栈对不上，
 * 当场报警收人，绝不让 ret 跳进野地址。
 * QEMU 的 core2duo 没有硬件 CET，这里用软件插桩实现：
 * SHSTK_ENTER()/SHSTK_RET() 宏包住受保护的函数，每任务一份
 * 影子栈（按调度槽编号索引，切任务零成本——各查各的账本）。
 * 抓到篡改走 shstk_breach()：只收闯祸的任务，shell 照常活着。
 * ============================================================ */
#include "kernel.h"

#define SHSTK_TASKS 64          /* 与 sched.c 的 MAX_TASKS 一致（v1.89.1 同步扩） */
#define SHSTK_CAP   64          /* 每任务影子栈深度（嵌套层数上限） */

static u64 shadow[SHSTK_TASKS][SHSTK_CAP];
static int top[SHSTK_TASKS];    /* 栈顶下标，-1 = 空 */
static int violations;          /* 抓到的篡改总次数 */
static u64 last_expect, last_got;

extern int shell_lang(void);
static const char *L(const char *en, const char *cn) {
    return shell_lang() ? cn : en;
}

void shstk_init(void) {
    for (int i = 0; i < SHSTK_TASKS; i++) top[i] = -1;
    violations = 0;
    last_expect = last_got = 0;
}

/* 槽位新建/收尸时清账——别把上一任的账带进下一任 */
void shstk_reset(int task) {
    if (task >= 0 && task < SHSTK_TASKS) top[task] = -1;
}

void shstk_push_cur(u64 ret) {
    int t = sched_cur_task();
    if (t < 0 || t >= SHSTK_TASKS) return;
    if (top[t] >= SHSTK_CAP - 1) {
        /* 满了：挤掉最老的一层（保新弃旧，账本不能停摆） */
        for (int i = 1; i < SHSTK_CAP; i++) shadow[t][i - 1] = shadow[t][i];
        top[t] = SHSTK_CAP - 1;
    }
    shadow[t][++top[t]] = ret;
}

/* 返回前对账：0 = 一致放行；1 = 对不上（真栈返回地址被改）。
   空栈放行——没插桩的调用路径不该被误伤。 */
int shstk_check_cur(u64 ret) {
    int t = sched_cur_task();
    if (t < 0 || t >= SHSTK_TASKS || top[t] < 0) return 0;
    u64 expect = shadow[t][top[t]--];
    if (expect == ret) return 0;
    violations++;
    last_expect = expect;
    last_got = ret;
    return 1;
}

/* 抓到篡改：报警、收人、原地停机等下一个 tick 被收尸。
   绝不返回——真栈上的返回地址已经是野的，回去就跳进陷阱。 */
void shstk_breach(void) {
    printf(L("SHSTK: return address tampered! shadow=%x real-stack=%x\n",
             "SHSTK：返回地址被改！影子栈=%x 真栈=%x\n"),
           (u32)last_expect, (u32)last_got);
    printf(L("SHSTK: attack contained, task killed by shadow stack\n",
             "SHSTK：攻击被拦下，闯祸的任务已收掉\n"));
    sched_mark_dead();
    for (;;)
        asm volatile("hlt");
}

void shstk_status(void) {
    printf(L("shstk: software shadow stack (CET-style), %d violation(s) so far\n",
             "SHSTK：软件影子栈（CET 思路），至今抓到 %d 次篡改\n"), violations);
    for (int i = 0; i < SHSTK_TASKS; i++)
        if (top[i] >= 0)
            printf(L("  task %d: %d frame(s) on shadow stack\n",
                     "  任务 %d：影子栈上压着 %d 层\n"), i, top[i] + 1);
}

int shstk_violations(void) { return violations; }

/* ---- 攻击演示：模拟缓冲区溢出砸返回地址 ----
 * victim 先在自己的真栈上定位返回地址槽（从局部变量往上扫，
 * 找到第一份与 __builtin_return_address(0) 相同的值），砸成
 * 0x41414141——这正是栈溢出攻击干的事。返回前 SHSTK_RET()
 * 一对账：影子栈里是老地址，真栈上是 0x41414141，当场抓获。 */
__attribute__((noinline)) static void victim(void) {
    SHSTK_ENTER();
    u64 ra = (u64)__builtin_return_address(0);
    u64 *slot = 0;
    for (u64 *p = &ra + 1; p < &ra + 64; p++) {
        if (*p == ra) { slot = p; break; }
    }
    if (!slot) {
        printf(L("victim: could not locate return slot, abort demo\n",
                 "victim：没找到返回地址槽，演示中止\n"));
        (void)SHSTK_RET();
        return;
    }
    *slot = 0x41414141;    /* 砸！模拟栈溢出改写 saved RIP */
    printf(L("victim: return address smashed -> %x\n",
             "victim：返回地址被砸成 %x\n"), (u32)*slot);
    if (SHSTK_RET())
        shstk_breach();    /* 对不上：报警收人，绝不 ret 进野地址 */
}

/* 攻击任务：单独 spawn 出来挨打，shell 稳如泰山 */
void shstk_attack_task(void) {
    printf(L("attack: calling victim() with smashed return address...\n",
             "攻击任务：调 victim()，返回地址已砸……\n"));
    victim();
    /* 正常到不了这里：breach 已收人。真要漏出来就老实停机。 */
    sched_mark_dead();
    for (;;)
        asm volatile("hlt");
}

/* 良性对账：进出配平，影子栈不误伤好人 */
__attribute__((noinline)) static int benign(void) {
    SHSTK_ENTER();
    int ok = (shstk_check_cur((u64)__builtin_return_address(0)) == 0);
    return ok;
}

void shstk_demo(void) {
    if (benign())
        printf(L("shstk: benign check passed (push/pop in sync)\n",
                 "SHSTK：良性对账通过（进出配平，不误伤）\n"));
    int n = sched_spawn(shstk_attack_task);
    if (n >= 0)
        printf(L("shstk: attack task spawned as task %d, watch it get caught\n",
                 "SHSTK：攻击任务已上线（任务 %d），看它被当场拿下\n"), n);
    else
        printf(L("shstk: no free slot for attack demo\n",
                 "SHSTK：没有空槽，攻击演示作罢\n"));
}
