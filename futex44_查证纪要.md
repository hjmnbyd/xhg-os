# futex 44 悬案·前三步查证纪要（00:23 班，大肥鱼；只读，未动码）

> 依据：os/futex44_作战卡.md 第四节。夜场圆桌放行前两步只读查证，本纪要为①②产出；③仅方案。动码仍待圆桌定夺。

## 查证①：宿主侧反汇编（操作码全集）

**先纠一个前提**：镜像里的动态库是 **glibc（lib/libc.so.6, 2129424B + lib/libpthread.so.0, 14408B）**，不是作战卡假设的 musl——项目口径「动态 glibc 已通」一致，作战卡第三节「musl 偏好 WAIT/WAKE」的引证不适用于本镜像。

objdump 全量反汇编，定位 futex 系统调用点（mov $0xca,%eax → syscall）：
- **libc.so.6 共 79 处 futex 系统调用点；libpthread.so.0 零处**（glibc 2.3x 起 pthread 并入 libc，libpthread 只剩兼容壳）。
- **立即数装载的操作码**（mov $imm,%esi）：
  - `$0x80` = WAIT|PRIVATE（op 0）
  - `$0x81` = WAKE|PRIVATE（op 1，出现最多，≥10 处）
  - `$0x1` = WAKE（无 PRIVATE，1 处）；`xor %esi,%esi` = WAIT（op 0，多处）
  - `$0x7`/`$0x87` = UNLOCK_PI（±PRIVATE）；`$0x8` = TRYLOCK_PI
- **未发现任何 `$0x83`/`$0x84`（REQUEUE/CMP_REQUEUE）或 `$0x85`（WAKE_OP）立即数**。
- 另有约 30 处操作码从寄存器/栈装载（`mov 0x10(%rbx),%esi` 等，集中在 condvar/sem 路径），静态无法穷举；但 glibc 2.25+ condvar 重写已弃用 futex_requeue 路径，**「CMP_REQUEUE 头号嫌疑」被明显削弱**。
- PI 族（LOCK_PI/UNLOCK_PI/TRYLOCK_PI）在库内真实存在——现内核对这些 return 0 假成功，UNLOCK_PI 假成功意味着「解锁」没真解，若火狐走到 PI 锁路径同样危险。

## 查证②：观测日志对账（全档案口径）

- **全部历史批次（r0033→r192227 共 200+ 份 serial）扫描：0x1531 邻域（jemalloc 堆等待地址）在 [fk]（WAKE 扑空留痕）中出现次数 = 0**。等待者挂号过的 0x15312bd8（r191824，w=0xffffffff）、0x153127b8（r192227，同邻域 KASLR 移位）从未被任何 WAKE 点名——作战卡「等待地址从未出现在任何 [fk]」从单批实证升级为全档案实证。
- [fw] 挂号画像：r191824 三笔（0x15312bd8 w=0xffffffff、0x8c37990 w=0x2b=join tid、0x8afe338 w=2）；r192227 两笔（0x153127b8、0x8c37990）。**健康轮（r192227 满窗 code=0）同样存在 0x1531 邻域挂号**——该等待本身是火狐稳态的一部分，不必然是死锁。
- [fk] 扑空集中在 0x9975e08（×100 全 miss）：与内核 join 唤醒通道（proc.c:1036/1064/1596 对 child_tidptr 点名）地址量级（0x8c/0x99 低堆区）吻合，等待者与唤醒者**地址错位**假说获得结构支撑。

## 结构性新发现（查证②附带）

内核唤醒通道共四条：①futex WAKE 系统调用（op 1/10）；②robust 释放唤醒（proc.c:1013）；③**child_tidptr 清零唤醒（proc.c:1036/1064/1596，join 路径，内核主动）**；④sched_wake_slot 直呼（futex_wake_addr 内部+proc.c:1513）。②③不经过 futex 系统调用，「唤醒者走了非 WAKE 通道」在内核侧有现成通道对应。

## 对头号嫌疑的修订判断

1. CMP_REQUEUE 假成功假说**降级**：库内无 REQUEUE 立即数 + glibc condvar 已弃 requeue + 健康轮同样有 0x1531 挂号（说明该等待可自愈或非致命）。
2. **升位假说：地址错位**——等待者挂号 0x1531 邻域（jemalloc 堆），唤醒者反复 WAKE 0x9975e08（低堆区）。方向：查 0x9975e08 是谁的 futex 字（TCB/condvar？），以及它为何与等待者挂号地址错位（重复初始化？地址被复用后旧唤醒者未退场？）。
3. PI 族假成功风险重新入榜（UNLOCK_PI 假成功=锁没真解），需确认火狐是否真走到 PI 路径。

## ③方案（待圆桌定夺，未落码）

- [fk]/[fw] 补 op 立即数留痕（作战卡原③）：WAKE/WAIT 路径 serial 打 op 值，下批观测直接统计操作码分布；顺带对 op≥3 的假成功路径打 [fu] op=X 留痕（不再静默）。
- 页界：内核余量重估后再落码（作战卡第六节口径不变）。
