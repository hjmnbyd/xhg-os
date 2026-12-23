# 44 号悬案作战卡：futex 新操作码（晚场圆桌 12-19 定为下一只怪）

> 立卡：二号班 2026-12-19 20:2x（只读研究档，未动码）。动码须经圆桌/用户确认后另起班执行。

## 一、悬案画像（证据在案）
- 火狐进程树最深稳态：42/44 停 futex 等待（rip=0x400799c），46 在跑（r18995a 系）；44 等待地址 0x153129f8 / 0x15312bd8（ jemalloc 堆区邻域）。
- **全窗零 wake 实锤**（r19000a 系）：整轮无任何任务对 0x15312bd8 调 futex_wake；[fk] 地址分布 0x9975e08×100 全 hit=0（WAKE 扑空）——「唤醒者从未运行」。
- robust list 缺口已补（v1.75 set_robust_list + proc.c proc_robust_release + v1.89.47 futex_q_purge_slot 收尸 + v1.89.9x 退场清算对齐），45 被杀场景的「该有的唤醒者在内核退出路径」已闭合；悬案收窄为**唤醒者根本没调 WAKE**。

## 二、现有 futex 实现盘点（kernel/linuxabi.c L1385 起，v1.69→v1.89.92）
- op 0/9 = WAIT/WAIT_BITSET：完整实现（值校验→挂号→block→假醒重睡→EINTR/EAGAIN；v1.89.26 窗口①②竞态恢复 + pending_wake）。
- op 1/10 = WAKE/WAKE_BITSET：futex_wake_addr 按地址点名，[fk] 留痕。
- **其余全部 `return 0` 假成功**：REQUEUE(3)/CMP_REQUEUE(4)/WAKE_OP(5)/LOCK_PI(6)/UNLOCK_PI(7)/TRYLOCK_PI(8)/LOCK_PI2(13)/WAITV(31) 一律「当无事发生」。
- 探针在位：[fe]（EAGAIN 路径）、[fw]（WAIT 挂号）、[fwx]（睡前置竞态）、[fk]（WAKE 扑空）。**缺口：探针均不记录 op 立即数**，观测日志无法直接统计火狐实际用了哪些操作码。
- 队列容量：FUTEX_Q_N=16，每任务一号；[fk] hit=0×100 同地址说明 WAKE 语义本身没坏。

## 三、头号嫌疑：REQUEUE 族假成功
- 假设链：火狐某线程（唤醒者）调 **FUTEX_CMP_REQUEUE(4) 或 FUTEX_REQUEUE(3)** 想叫醒等待者，内核 `return 0` 假成功 → 唤醒者以为办妥了继续跑，等待者永远睡 → 与「唤醒者从未运行（WAKE）」观测完全吻合——它运行了，只是没走 WAKE 通道。
- 佐证方向（上游 RFC/手册）：futex(2) 手册与内核 RFC 明载 CMP_REQUEUE 是 pthread mutex/cond 退争用路径的标准出口；glibc 常用 CMP_REQUEUE，musl 偏好 WAIT/WAKE 直呼。火狐走 musl 动态链接，**musl 是否用 REQUEUE 需查证**（musl pthread_cond/msync 路径）。
- 次席嫌疑：WAKE_OP(5)（glibc cond broadcast 用，musl 不用）。

## 四、动码前三步查证（下一班执行，前两步只读）
1. **宿主侧反汇编**：ff_extract.py 产物 libpthread/libc（musl）里 grep `futex` 调用点的 op 立即数（`mov $0x..,%edi`/`bf 0x..`），列出火狐实际会用的操作码全集。
2. **观测日志对账**：现有 r19xxx 批日志统计 [fw]/[fk] 地址与 0x153129f8 邻域关系，确认等待地址从未出现在任何 [fk]（即从未被 WAKE 过）。
3. **[fk] 补 op 留痕**（小改码）：WAKE 路径 serial 打 op 值；下批观测即可直接统计操作码分布。

## 五、动码方案（查证后按需裁剪）
- 最小实现：op 3/4 = CMP_REQUEUE——校验 *uaddr==val（CMP 版），唤醒 min(n, 队列中该地址等待者) 个，其余改挂号地址为 uaddr2（requeue 语义），返回唤醒数。
- 顺手补：WAKE_OP(5) 视 musl 查证结果决定；LOCK_PI 族火狐不用则继续假成功但改打留痕（[fu] op=X 假成功），不再静默。
- 验收：观测批满窗有效轮中 42/44 不再滞留 futex 等待（或 [fk] 对 0x153129f8 邻域出现 hit≥1），火狐进程树推进到下一稳态；账本纪律照旧。

## 六、风险与纪律
- 页界：内核余量 744B（v1.90.x 口径），新树 v1.91.5 探针已整体退役，余量重估后再落码。
- 不与观测批抢机器；动码班起批前照例契约 18/18 + 镜像指纹核对。

---

## 七、WAKE-only 谱定谳 + 第 4 步深挖战果（2026-12-22 18:23 班大肥鱼，圆桌 17:31 裁定执行）

### 谱定谳（v1.91.8 动码三轮一致）
- **运行时火狐 futex 可见操作只有 WAKE 一族**：r221646 [fko]×110 / r221718 ×117 / r221823 ×106，**全部 op=1**；[fu] 假成功路径三轮全零——REQUEUE(3/4)/WAKE_OP(5)/FD(2)/PI 族嫌疑全部出局（第 3 步留痕动码的定谳价值兑现）。
- **勘误**：火狐走的是 **glibc**（libc.so.6 + ld-linux-x86-64.so.2，ff_extract 产物实锤），不是本卡原写的 musl。原「musl 不走 REQUEUE」论证方向碰巧结论不变，但依据作废。

### 第 4 步深挖（本班执行，只读+日志对账，零改码）
1. **宿主侧反汇编（glibc libc.so.6，79 处 futex 系统调用点）**：立即数 op 分布 0x81(WAKE|PRIVATE)×10、0x80(WAIT|PRIVATE)×2、0x87/0x7(UNLOCK_PI)×5、0x2(FD)×3、0x8×1、**57 处 op 为变量传入**（运行时谱已定谳为 1）。关键封装（98cc0）：timeout(rcx→r10) 判空分两路，untimed 路拼出 **op=0x89（WAIT_BITSET|PRIVATE）+ val3=0xffffffff（FUTEX_CMD_MATCH）**，timed 路在 98d40——**glibc 内部等待机制走 WAIT_BITSET 且带超时路径**。
2. **运行时对账（r221646/r221718/r221823）**：[fw] 等待挂号 4~10 笔/轮，其中 **0x1531xxxx 邻域（jemalloc 堆，44 案滞留区同域）的等待者从未被 [fk] hit≥1 命中**——绿轮里它们靠 WAIT 阻塞循环的**值轮询自救**（hlt 每个时钟中断醒来复查 *w，值变了就走），不依赖 futex_wake。
3. **★新头号嫌疑：WAIT 超时被丢成无限等**。内核 WAIT 分支（op 0/9）完全不处理 a4（utime 超时指针，syscall_dispatch 通道在位但弃用）。真机上 glibc timed wait 到期回 ETIMEDOUT 自救；我们内核里超时消失 → 一旦「该写值的线程没跑」（44 案「唤醒者从未运行」画像），等待者从「限时等」变「永久等」，进程树滞留 futex。这与 42/44 停 futex、全窗零 wake 的画像严丝合缝——**不是唤醒丢了，是超时没了**。

### 下一步动码建议（候圆桌批准）
- 最小实现：WAIT 分支接 a4 → 绝对 timespec 换算 sys_ticks，阻塞循环里到期即销号回 **-ETIMEDOUT(-110)**；只加超时出口不改排队/唤醒编排。验收同第五节：42/44 滞留画像消失或树推进到下一稳态。
- 风险：绝对/相对时钟口径（CLOCK_REALTIME 位已掩掉，先按单调 uptime 近似，留观）；页界余量重估照旧。

---

## 八、定谳闭环（2026-12-23 12:23 档，大肥鱼）

- **闭环达成**：r231221_1 判绿，v1.91.9 修复段 10 绿 0 红（闭环标准：10 连零停机零 X rip），账本 76→77 连——**futex 44 案正式定谳闭环**。
- **定谳口径**：头号嫌疑从早期「REQUEUE 族假成功」（第三节，已证伪出局）修正为 **「WAIT 超时被丢成无限等」**——内核 WAIT 分支不处理 a4（utime），timed wait 到期无人叫醒，等待者由「限时等」变「永久等」，与 42/44 停 futex、全窗零 wake 画像严丝合缝。glibc 勘误：火狐走 glibc 非 musl，98cc0 封装 op=0x89（WAIT_BITSET|PRIVATE）+FUTEX_CMD_MATCH。
- **修复三件套（v1.91.9，22:23 档三号前夜班落码，晚场圆桌 19:31 批准）**：WAIT/WAIT_BITSET 接 a4 双时钟路（op=0 相对 / op=9 绝对）+ futex_q dl 截止字段 + futex_q_tick() 挂 core0 时钟中断。落码后 [ft] 超时自救 10 轮稳定（频度谱 3/5/1/3/0/4/0/1/4/5 间歇态）。
- **三段口径全程战报**：基线段（v1.91.7）37 绿 0 红封碑 / 留痕段（v1.91.8）4 绿 0 红封碑 / 修复段（v1.91.9）10 绿 0 红闭环。
- **WAKE-only 谱全程维持**：[fko] 各轮全 op=1、[fu] 全零，未因修复引入新操作码路径。
- **关键结构认识（可复用）**：sched_block 睡到被点名才醒，超时必须由时钟中断主动叫醒等待者——futex_q_tick 模式（截止字段+tick 扫描）可复用于一切「限时阻塞」语义（nanosleep、poll 超时、sem_timedwait 等）。
- **移交**：案卷归档（CHANGELOG 封案头条 / knowledge.md 案卷归档 / 本卡第八节）；后续转入常态化观测批，重点盯留观三项（[ex] t=52 间歇 / 尾段 cs=80 家族 / 留观签名家族）是否演化；**任何新动码须另立新案走圆桌批准**，本卡就此封卷。
