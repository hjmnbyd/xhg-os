# v1.89.19 调试笔记（2026-12-09 18:23 班，大肥鱼）

## pf 案机制破案：DT_RELR 表指针双重基址加算（0x800da8 + 0x800000 = 0x1000da8）

### 判停脚本修复（本班第一动作）
stress_e26.py classify() 补成功签名 `[exit] main code=0`（v1.89.19），pass 判定优先于 127/pf，观察窗命中即收。历史日志重判：现存 5 份 = 4 真停滞 + 1 全绿（v1.89.18 验证批 r2，17:31 圆桌已实锤）；六轮批 r6 pf 原始日志已被覆盖（关键行早已抄录 CHANGELOG）。

### 修正 dump 首批战果（4 轮批：2 pf + 2 stall）
r3 = 经典 0x20497 签名，修正后寄存器现场**全案自洽**：
- rax = cr2 = 0xbb89eb79e7eed236 ✓（写目标，映射修正实锤生效）
- r14 = 0x800000 = ld.so 基址 ✓
- **rcx = 0x1000db0、rsi = 0x1000dc0**；算术铁证：**0x800da8（ld.so 自身 RELR 表）+ 0x800000（基址）= 0x1000da8**——表指针被加了两次基址，游标读的是映像外垃圾区（tbl@rcx 全高熵：ebcc12d26bb93660…，非表原文 0x37d88/0x3fe001）
- 循环消费一条垃圾表项（[0x1000da8]=bb89eb79e6eed236，= cr2 − 基址）后写回即炸

### 结论与嫌疑收敛
「两份 ld.so 映像」假说修正为：**DT_RELR d_ptr 双重基址加算**——某处先对 Dynamic d_ptr 加过一次基址，glibc 使用时（l_addr + d_ptr）又加一次。头号嫌疑：
1. **内核侧 elf_load_interp 装载时预调整了 Dynamic d_ptr**（内核补基址 + glibc 自身再补 = 双重）；
2. 或 ld.so 自身 RELR 自重定位跑了两次（第二次把已绝对的 d_ptr 再加基址）。
间歇性解释：双重加算是否发生取决于路径/时序（如 dlopen 式探测路径 vs 直接执行路径）。

### 次生签名备案
r2 另有新 pf 签名：rip=0x1055b983（高位库区），rax=0x80004005（恰似 HRESULT E_FAIL 的垃圾 vtable），`mov rax,[rdi]; call [rax+0x1b0]` 虚表调用炸 cr2=0——下游崩溃，待主案了结后回看是否同根。

### 下一班钥匙
1. **查内核 elf.c/proc.c 的 interp 装载路径**：搜 Dynamic d_ptr 处理代码（`d_ptr`/`DT_RELR`/`DT_RELA` 关键字），确认内核是否预加基址；
2. 对照 glibc rtld 源码：elf_machine_rtld_relocate / DL_RO_DYN_SECTION 语义——glibc 默认**不加** d_ptr（用时才加 l_addr），内核若预加即双重；
3. 修复候选：内核去掉 d_ptr 预调整，或改用 DL_RO_DYN_SECTION 语义；修后批量压测看 pf 绝迹与否；
4. stall 案（本轮又 2/4）照旧独立排查。

# v1.89.18 调试笔记（2026-12-09 16:23 班，大肥鱼）

## 本班核心突破：pf 陷阱帧寄存器映射全反（v1.89.6 起的历史坑）

### 发现过程
1. 六轮压测批（stress_e26.py 2 6，16:30~17:04）表型：r1/r3/r4/r5 stall（卡 `[exec] /ffx/glxtest`）、r2 全绿、**r6 pf 现行落证**（v1.89.17 诊断首次抓到完整现场）。
2. r6 现场表面矛盾：rip=0x820497 执行 `add [rax],r14`，但 cr2=bb89eb79e7eed236 ≠ 打印的 rax=0，反而 = 打印的 r15。
3. 裁决实验一（v1.89.17b 设计）：rip 处 16 字节与 /tmp/ld_so_xhg 文件 0x20497 逐位一致 ⇒ 内存代码未被改写，执行的就是盘上那条指令。
4. 裁决实验二：**审计 isr.asm pf_stub 压栈顺序**——push rax 先、push r15 后，栈顶（`f->regs[0]`）= **r15**；而 vm.c `struct pf_frame` 注释按 rax 开头解读 ⇒ **全部 15 个寄存器镜像错位**。proc.c 时钟信号路径的 isr2stub 注释（`r15,r14,...,rax`）早就写对了顺序，vm.c 没对齐。
5. v1.89.18 修正 vm.c 全部 regs[] 索引（rax=regs[14]、rcx=regs[13]、r14=regs[1]……tbl@rcx 改用 regs[13]）。

### 镜像重读 r6 现行证据（全案自洽）
- 实际 rax = bb89eb79e7eed236 = cr2 ✓（写指令目标，err 位是 QEMU 对 RMW 的报告口径问题，次要）
- 实际 r14 = 0x800000 = ld.so 基址 ✓（RELR 加基址正确，基址没坏！）
- 实际 rcx = 0x1000db0、实际 rsi = 0x1000dc0 ⇒ **游标和表尾属于基址 0x1000000 那份 ld.so 的 RELR 表**（0x1000da8~0x1000dc0 正好 = 0x1000000+0xda8 表布局）
- tbl@rcx 倒出的 ELF 头其实是实际 r14=0x800000（ld.so 自身 ELF 头，反证映射颠倒）

### 当前案情（v1.89.18 后的最新图景）
RELR 循环拿 0x800000 当基址，游标却读着基址 0x1000000 那份的表 ⇒ 内存里疑似同时存在两份 ld.so 映像（或 0x1000000 处残留前序 exec 的表），0x1000db0 处的表项值已被改写为垃圾（= cr2 − 0x800000 = bb89eb79e6eed236）。
**下一班钥匙**：
1. 跑验证批等 pf 再现行，用修正后的 dump 直接读 rcx 处 4 项 + rax/rcx/rsi 真值，确认「两份 ld.so」假说；
2. 查 exec 路径：ld.so 装载基址选择逻辑（为何一份在 0x800000、一份在 0x1000000）、vfork+exec 重入时旧映像是否未清理；
3. stall 案（4/6 轮卡在 elf_load_disk_sl）仍独立未破，连续采样方案照旧。

### 影响面警告
v1.89.6 以来所有基于 pf 帧 regs[] 的判读（含 v1.89.12 的 r11/r12/r13「三件套」解读、v1.89.15 探针解读中引用 pf 帧寄存器的部分）全部作废，需镜像重读。monitor 取证（物理内存 x 命令）与 [exec]/[interp] 标记不受影响。

## v1.89.12–v1.89.14 B 区恒等映射互踩案：e26 系三案统一根因（2026-12-09 08:23 大肥鱼班，修复已落地、表型未根除）

**案情合并**：e26 系三个独立表型——①e26p/e26t 用户态 pf rip=ld.so+0xa60d（`mov rax,[r13+r12*8]` 遍历 link_map 数组，r13=NULL）；②e26u/e26r ffload 停滞（futex want=0xffffffff 等不到）；③e26o exit 127（exec 路径参数成垃圾串 `path="P"`）。

**统一根因**：B 区（库/堆空间）是恒等映射（VA=PA），但 mmap 游标是**每进程**字段——exec 出的新进程 mmap 区从 0x8000000 重新 bump，其 mmap 清零循环直接抹在父火狐 300MB 活堆上。父子互踩的三种后果正好对应三案：link_map 数组被清→pf r13=NULL；futex 字被清→join 永久等待；路径串被清→exec 垃圾参数。与 127 案同根的猜想坐实。

**修法（v1.89.13）**：`ub_mmap_hwm` 全局高水位——新进程 mmap 起点对齐全员最高位；显式地址分配入账（:471）；游标分配前对齐 HWM（:484；clone 线程抄旧游标导致两次 mmap 同址 0x1557b000，e26r3 实锤）；游标推进抬 HWM（:489）。串口行 `[mm] reset base=` 可观测。

**修复后首批判读（ab_r1~r3 + probe_r1）**：r1 干净；r2/probe_r1 **新 pf 签名** rip=0x820497（ld.so+0x20497）cr2=野指针 0xbb89eb79e7eed236 r13=0 task=3，栈块倾倒开头大面积零，随后 pf_handler+0x34e/+0x3ee 自 fault 死机（nm kernel.elf 符号化，自 fault 家族非新 bug）；r3 futex 停滞照旧。**表型未根除**——HWM 挡住了「从头清」但没挡住所有互踩路径（r2 的野指针 cr2 不像被清零，像指针本身被写坏/未初始化），且 r3 停滞说明 futex 互踩另有通道或根因不完整。样本太少，待批量压测判频率变化。

**下一步线索**：①r2 的 ld.so+0x20497 指令可反汇编定位（/tmp/ld_so_xhg，vaddr=文件偏移）；②pf_handler 自 fault（+0x34e/+0x3ee）可反汇编 kernel.elf 看是哪条读操作（疑：倾倒代码时二次缺页）；③[futex]/[clone] 探针（v1.89.14）等下一轮 pf/停滞复现时读留痕。

**09:32 续班批量压测（stress_e26.py 1 3，v1.89.14）+ 两处反汇编定位（本班新增）**：
- **ld.so+0x20497 = `add [rax],r14`**——R_X86_64_RELATIVE 重定位处理循环（`add rax,r14; add rcx,8; add [rax],r14`，rax=表项值+装载偏置，写回）。err=4 写错吻合。
- **批量结果 0/3 干净**：r1=stall_after_load（装完库后停滞，futex 家族）、r2=pf、r3=stall。**v1.89.13 对表型频率无实质改善**（加首批 4 轮共 1/7 干净）。
- **决定性新证据：r2 的 pf 签名跨批逐位复现**——rip=0x820497、cr2=0xbb89eb79e7eed236、r13=0、err=4，与首批 ab_r2/probe_r1 完全一致。cr2 确定性 ⇒ 重定位表项里的垃圾**不是随机踩踏，是确定性内容**——嫌疑从「父堆被清」转向「重定位表本身没装对/读到错位或未初始化区域」（HWM 修复方向对互踩有效但没打中这个）。下一步：在 ffload 阶段倾倒 ld.so 重定位段（PT_DYNAMIC DT_RELA/DT_RELASZ）比对 disk3 原文，定位是装裁错位还是内存被确定性写坏。
- **探针首战空枪（有信息量）**：r2/r3 全程无 [futex] eagain、无 [clone] ptid——join 停滞不是 EAGAIN 提前退场（真等不到写者写 0xffffffff），CLONE_PARENT_SETTID 路径未走到。写者侧死亡/写丢才是停滞主嫌。
- **pf_handler 自 fault 机制坐实**：0x4020ca8(+0x34e)/0x4020d48(+0x3ee) 落在栈块倾倒/页表遍历打印代码（`mov rbx,[rbx]` 走链 + 读 0x3000 目录 + `movzx esi,[rax]` 逐字节倾倒），源地址野了之后 handler 自己摸野页二次缺页——非独立 bug，是首 pf 的次生灾害。

**工程备忘**：e26 系列历史全程 -m 1G（B 区大内存需求），128M 铁律只管标准回归——巡查对压测 -m 1G 的警告过虑；guest pf 停机后 QEMU 自退，monitor 调用 BrokenPipe，测试脚本必须 try/except 容错（e26u 模板），串口是唯一真值。

## v1.89.8–v1.89.9 池窗口根因实锤 + exit 127 回归对照（2026-12-09 02:23~04:23 大肥鱼班）

**背景**：v1.89.8 清区修复（vm_user_zero_present，只清已映射页）后 e26l 清区 #PF 消失，但 glxtest exec 停滞；e26m 停滞检测（串口 60 秒无增长→HMP 抓双 CPU 寄存器）抓到 **exec 首次走通**（ffload ok entry=0x81f530、[exec] ret=0，e26i 以来首次），随后 CLONE_VFORK|CLONE_VM(0x4111) clone 后内核态 #PF 风暴。e26l 的停滞证实为非确定性竞态（同盘一卡一过）。

**池窗口根因（ndisasm 实锤，/usr/local/bin/ndisasm 已装）**：
- 首个 pf rip=0x4020e94=**vm_user_reset_range+0x57**（`mov rdx,[rax]` 读 user_pt_for 返回的池表 VA）；风暴 rip=0x4020a9f=**pf_handler+0x3b5**（handler 自 fault，未根治）。
- 根因：**UB_PTPOOL=0x3F000000（pd[504..511]，kernel.h:88）在 build_exec_cr3/build_child_cr3 都没挂**——stage2 的 2MB 恒等大页只有主空间全量，子空间摸池表必炸。
- 修复（v1.89.9）：两函数各加 `{ u64 *par=(u64*)0x3000UL; for (u64 i=UB_PTPOOL>>21; i<512; i++) PD[i]=par[i]; }`。
- **构建验证教训：kernel.bin 字节数不可用作补丁是否编入的判据**——段对齐使 ±256 字节的 .text 变化不改变总大小。正确做法：A/B 二进制 `cmp -l` 差分（本轮补丁版与无补丁版差 129173 字节，恢复版与原版逐字节一致）。

**exit 127 回归对照（04:23 班）**：
- e26n（v1.89.9）：--version 阶段 `[exit] main code=127`；寄存器现场 cpu0/cpu1 **双双 HLT 在内核 idle**（CR3=0x1000 主空间）——停滞=进程全退没事干，不是死锁自旋；cpu0 XMM 残留 libpthread 路径字符串。
- e26o（回滚版，池补丁禁用）：--version `[exit] main code=0` 绿；GUI 段 vfork 子 46/47 `[exit] child code=127`，`[exec] path="P"`（**exec 路径参数是垃圾串**——子进程 exec-split 重建栈后路径指针/内容坏，这就是 23:07 以来 exec 127 老bug 的直接死法）；随后停滞，cpu0 忙态（smp_cur_core+0x12 附近，非 idle），CR2=0x1557b000=vfork 子栈区。
- e26p（v1.89.9 恢复）：--version `[exit] main code=0` 绿；GUI 段 `[exec] path="/ffx/glxtest"`（真路径）→ ffload ok → ret=0，exec 再次走通；终局 `[pf] rip=0x80a60d`（**ld.so+0xa60d 用户态运行期 pf**，r14=0xad43cd8 在 B 区库空间）。
- **定案**：exit 127 是版本无关的间歇老 bug（回滚版照发，直接死法=exec-split 子进程路径参数成垃圾串 `path="P"`）；v1.89.9 池补丁保留。**新堵点：用户态运行期 pf（ld.so/库区）**，与 e26i 的 rip=0x1062bb8 同族，池修复只解决了内核态 vm_user_reset_range 那一族。

## v1.14「开机 10 秒内跑 linux2 必崩」根因与修复（2026-11-29，已解决）

完整因果链，四层假象叠一层假象：

1. **源头**：`linuxabi.c` 的 STAR 写的是 `0x2028<<48`，注释误以为「bits 63:56=用户 CS、55:48=用户 SS」。
2. **真实约定**（QEMU 8.2 源码 `seg_helper.c helper_sysret` + Linux 内核 `common.c syscall_init` 双重证实）：
   sysret 时 **CS = STAR[63:48]+16（|RPL3）、SS = STAR[63:48]+8（|RPL3）**；
   Linux GDT 排布 USER32_CS=0x20、USER_DS=0x28、USER_CS=0x30，STAR 高 16 位=0x20，
   用户态 CS=0x33 / SS=0x2B。
3. **旧布局反了**：v1.12 把用户代码 0x20 放在数据 0x28 之前，与约定相反。
   sysret 装出野选择子 CS=0x203B / SS=0x2033；QEMU 对 sysret 装段**不校验**
   （描述符缓存直接写平坦段），程序照跑——直到下一次时钟中断 iretq 校验 CS 才 #GP，
   错误码 = 0x203B&~3 = **0x2038**，这就是「at 2038」的来历（不是地址！）。
4. **「10 秒窗口」是假象**：崩在程序第一次 syscall 后的**第一个时钟 tick**；
   程序快过 tick 就逃逸（`app/cs_test.asm` 探针证实），所以时崩时不崩，
   与开机时间毫无关系——之前 md5、QEMU 版本、等待时间全是追错方向。

修复（全部在 os/kernel/）：
- `gdt.c`：改 Linux 同款布局——gdt[4]=0x20 占位、gdt[5]=0x28 用户数据、gdt[6]=0x30 用户代码、
  TSS 移到 gdt[8..9]（选择子 0x40）、syscall 内核段对移到 0x50/0x58；数组扩到 12 项。
- `user.asm`：`ltr ax,0x40`（原 0x30）；enter_user 压栈 CS=0x33（原 0x23），SS=0x2B 不变。
- `linuxabi.c`：STAR 改为 `((u64)0x20 << 48) | ((u64)0x50 << 32)`；新增 `dbg_last_sysc` 全局。
- `vm.c`：`default_handler(u64 *sp, int has_ec)`——带错误码异常改读 sp[16] 为 RIP、sp[15] 为
  错误码，修掉「at 2038」错位打印。
- `isr.asm`：新增 `default_stub_ec`；`idt.c` 向量 8,10,11,12,13,17,21 指向它。
- `sched.c`：frame_check 调试改为 `SCHED_DEBUG` 编译开关（默认 0，回归通过后关闭）。
- `qmon.py`：Mon 加 `settimeout`，修掉 monitor 横幅未到时 `f.read(65536)` 永久阻塞。

验证：
- 探针 `app/cs_test.asm`（dd 到扇区 500，`linux` 命令跑）：修复前 `1: CS=0023 → 2: CS=0033`
  （sysret 改写实锤）；修复后两次 `CS=0033 SS=002b`，与真 Linux 一致。
- `repro_crash.py 20`：20/20 全过（修复前约 5/8 崩）。
- `regress_v114.py`：晚期（15s）linux2 + run3/echo/linux 混合命令全过，截图存档。
- 内核 77775 字节。

**工具坑（本轮新增）**：
- QEMU monitor unix socket 同一时刻只认一个连接：第二个 Mon() 连上后 screendump 静默失败
  （不报错、不产出文件）。回归脚本必须整个会话复用同一个 Mon。
- 沙箱在每次工具调用结束后会回收后台进程（QEMU 收 SIGTERM）——长场景必须单次调用内完成。
- `pkill -f qemu-system-x86` 会匹配含该字样的自身命令行（自杀），用 `pkill -x` 或干脆不杀
  （环境本来就回收进程）。

## v1.8 中文渲染「压扁」之谜（2026-11-28）
- 现象：汉字右半缺失、整体左移，像被横向压扁一半。
- 排查弯路：font_check.png「验证通过」是假阴性——对拍图用与生成器相同的（错误）解码方式还原，自然和生成数据一致，但和真实字形不一致。
- 定位手段：QEMU screendump 抠出「迷你」的 12x13 像素块，与 font_cn.c 数据逐位对拍 diff=0 → 屏幕忠实还原了数据，坏的是数据本身；再用 PIL 直接渲染同字对比，确认数据是「左对齐打包被按右对齐读」。
- 根因：生成器按「12 位左对齐（bits 15..4）」打包，draw_hanzi 按 bit11=最左列（bits 11..0）读取，错位 4 位。
- 修复：gen_font.py 重写（渲染→bbox 裁剪→居中 12x13→v 的 bit(11-c)=col c 打包→解包断言→对拍图），统一约定 bit11=最左列。
- 教训：点阵对拍必须用「独立第三方解码」（PIL 真字形），不能用同一套解码自证；屏幕像素 vs 数据 diff=0 只能证明绘制忠实，不能证明数据正确。
- 附带：全角标点（，：；（））也走 3 字节 UTF-8 绘制路径，字库必须收录；font_cn.c 独立编译单元用 unsigned int 不用 u32。

## v1.13 部署包验证时发现的「开机太早跑用户程序会崩」（2026-11-29）
- 现象：同一份 floppy.img（md5 一致），开机后 ~5 秒内跑 `linux2` → "[cpu] exception in user program at 2038"；开机 ≥10 秒后再跑 → 完全正常。可复现（无 filter-dump 两次失败、等 15 秒后成功；沙箱回归也是开机后较久才跑，一直正常）。
- 已排除：镜像内容（md5 相同）、QEMU 版本（同 8.2.2）、命令顺序（先 linux 再 linux2 仍崩）、网卡参数差异（加回 filter-dump 后等够时间也正常——本质是时机不是参数）。
- e1000 是轮询驱动（无中断），PIC 只放行 IRQ0/1/12，网卡中断假说存疑；真正根因 v1.14 查。
- 猜测方向：开机头几秒内核主循环还有 DHCP/ARP 之类的轮询活动，与 elf_load_disk 的 ATA 流式读或用户态切换共享了什么状态；或 ATA PIO 读在初始化未完全稳定时有窗口。
- 临时规避：文档写明「开机后等 10 秒再跑用户程序」；R61 部署清单同步。
- **v1.14 结案**：以上猜测全部不成立，真因是 STAR 段选择子布局反了（见顶部 v1.14 条目）；
  「10 秒」只是程序快过第一个时钟 tick 的概率假象。「等 10 秒」规避条款作废。

## v1.71 fork 三重故障破案（2026-12-06）
- 现象：linux4（glibc_fork）一跑就重启进救援模式，连拍截屏只拍到救援界面，抓不到 panic。
- 抓现场新招：QEMU `-d int,cpu_reset -D /tmp/qdbg.log`（run_forkdbg.sh）。救援界面是 stage2 的 10 秒倒计时，panic 根本没来得及看——日志里直接看异常序列：`v=0e e=0002 CR2=0x35fec60`（child_trampoline+0x23 的 `push rax` 写用户栈）→ 二次故障 `v=08` #DF → 三重故障 CPU Reset。pf_handler 本身会 `cli;hlt` 停机，能走到复位说明是栈坏了连处理程序都跑不了。
- 根因：v1.71 用户区扩成 52MB（栈搬 0x35FF000、brk_max 0x35F0000），但 build_child_cr3 只给子进程建了 0x200000~0x600000 的 4MB 副本映射（v1.70 时代用户区就 4MB，栈顶 0x600000 正好盖住）。子进程用户 RSP 继承父的 ~0x35fec60，回用户态前 child_trampoline 借用户栈存 rax（v1.60 KPTI 惯用手法），一 push 就踩进没映射的 pd[26]。
- 修复（proc.c build_child_cr3）：
  1. pd[3..25]（0x600000~0x3400000）照抄父的 26 张细页表（恒等共享，动态程序父子共用 libc；页表各抄一份，改权限互不干扰）；
  2. pd[26] 照抄父 UPT[25] 后，把栈 15 页（0x35F0000~0x35FF000）换成私有副本（物理 0x3B00000 起，副本区顶与内核堆之间的空地）——父子栈各自长；
  3. 子页目录补挂 pd[28]/pd[29] 恒等大页：vm 系函数在子 CR3 下要摸 0x3B10000 起的子页表（实测 execve 路径写 0x3B10000 #PF 停机，第二课）。
- 连带修：vm.c user_pt_for 子进程分支支持 pd[3..26]（按子页目录现查）；vm_user_reset 子进程分支重置 pd[3..25] 但不动 pd[26]（私有栈，execve 后新栈还落这些页）。
- 教训：扩用户区这种「地基」改动，所有写死 0x600000 的假设都要全局搜一遍（fork 副本、栈顶、brk_max、USER_TOP、mmap 区）；救援界面会吃掉 panic 画面，抓内核崩溃首选 `-d int` 日志而不是截屏。
- 复测全绿（2026-12-06）：linux4（fork/exec/wait/SIGKILL 全流程）、linuxpt（counter=10000）、busybox ls/cat、regress_v161 15 项、MFS 跨重启持久化（新开机 busybox ls / 见 hello171.txt）。

## v1.89 GTK 初始化 MOZ 断言破案 = pipe(2) EMFILE（2026-12-08 16:1x~16:5x 监督轮）
- e22 崩在 `MOZ_RELEASE_ASSERT(!NS_FAILED(rv))`（vaddr 0x6206697，行 47），调用方 0x6206679 对 0x62005b0（nsAppShell::Init 型 GTK 初始化）返回值 `test eax,eax; js` 判死。反汇编全部错误出口只有两个负值：pipe 失败→0x8007000E、fcntl 失败→0x80004005；gtk_check_version 不匹配只 unsetenv 后继续走，不背锅。
- 定位手段：内核 LNX_PIPE/LNX_PIPE2、LNX_FCNTL 分支加串口镜像跟踪（`[pipe] ret=` / `[fcntl] cmd=`，走 -serial file: 全量落盘，比截图省事）。e23 实测：前面 pipe 成功 4 条后连续 `[pipe] ret=-24`（EMFILE）。
- 根因：vfs.c `NPIPE=4`——全局管道槽只有 4 个，glib/GTK 先开满，nsAppShell 自唤醒管道再要就 EMFILE → rv=-0x7FFFFFF2 类失败 → MOZ 断言自杀。与 NOFILE/NFILE 同款「火狐资源池不够」系列第三案。
- 修复：NPIPE 4→128（pipebuf 每槽约 536B，共约 68KB，BSS 红线内无压力）。e24 实测 pipe 成功 6 条零失败；e25（当班跑）firefox-bin 完整启动越过 MOZ 断言，止步 `Error: cannot open display: :0`（display 关，当班推进中）。
- 方法论：MOZ_RELEASE_ASSERT(!NS_FAILED(rv)) 类崩溃，先反汇编被调函数枚举全部负值出口（往往只有两三个），再对嫌疑 syscall 加串口跟踪实测，比纯静态猜快得多。

## v1.89.1 三处 64 槽扩容 + printf %l 修复，e26c 首个 pthread 成功（2026-12-08 18:37~19:00 巡查接手轮）
- e25「cannot open display」破案（disk3 重打包 13 桩换真库，见 knowledge.md）后，e26c 推进到 GTK 线程关：
  **第一个 pthread_create 成功**——`[clone] flags=0x3D0F00 newsp=0x8C36F30 ret=44`（新线程 pid=44）。
- 本轮三处扩容（「火狐资源池不够」系列第四案，同 NPIPE 4→128 先例）：
  - proc.c `NPROC_SLOTS 4→64`：进程表 4 槽，线程也占槽，火狐几十个 pthread 必然 -EAGAIN → PR_CreateThread failed；
  - sched.c `MAX_TASKS 8→64`：调度槽 8 个（0=shell、1=heartbeat 只剩 6 个）；
  - shstk.c `SHSTK_TASKS 8→64`：影子栈按调度槽索引，有边界检查不越界，但槽 ≥8 失去保护（BSS +32KB）。
- 连带修 console.c printf：新增 %l/%ll 修饰符（%lx/%ld/%lu/%llx/%lld），此前 linuxabi.c 的 clone 跟踪全打 '?'。
- 内存预算核实：BSS 红线 0x4500000，__bss_end=0x40FFFE0 余量约 4.3MB；每线程 kmalloc 16KB kstack+4KB 调度帧 ≈20KB，理论上限约百线程。kernel.bin 209656 字节未超 0x3D000 装载上限。
- **e26c 新现象=静默退场**：首 pthread 后大量 [mm] mmap/[ub] split（pd 编号到 #104），最后一帧 `mmap ret=ACE8000 len=A1C1000`（约 162MB JIT 池类大预约），之后火狐无声消失——无 MOZ_CRASH、无 PAGE FAULT、无第二条 clone；heartbeat 照跳，画面回图形桌面（进程树已被 teardown）。全程仅 1 条 clone。
- **教训（跟踪盲区）**：printf 只上屏不进 -serial file: 落盘，串口镜像只有显式调 serial_puts 的 [pipe]/[fcntl]/[uid]——关键路径跟踪必须直接走 serial_*。e26d 已补：console.c 新增 serial_puthex64；[clone]/[mm] mmap/[exit] main/killthr/thread/child/sig/[futex] blk 全部补串口镜像（v1.89.2）。
- e26d 待判读：串口日志应出现 [exit] main code=N（glibc abort 类）/ [exit] killthr（主进程退场收全家）/ [futex] blk（死等 join）之一，即可定位静默退场路径。

## v1.89.2 e26d 判读：静默退场破案 = posix_spawn（CLONE_VFORK）挂死（2026-12-08 20:47 巡查轮）
- 四路串口跟踪一次抓到全程，e26d 串口日志（/tmp/e26d_serial.log，210 行）证据链：
  1. **pthread_join 全链路打通**：clone ret=43（0x2b）→ 主线程 `[futex] blk task=0 want=0x2b`（join 等 tid 清零）→ `[exit] thread pid=43 code=0` → 醒来继续；再来一轮 ret=44 同样成功。create→join→exit 完整两循环零故障。
  2. **--version 回归段干净退场**：`[exit] main code=0`（e26c 里没看到的退场痕这次有了）。
  3. **GUI 段案发现场**：又成功 2 个 pthread（ret=45）后，出现 `clone flags=0x4111 ret=46`——0x4111 = SIGCHLD(0x11)|CLONE_VM(0x100)|CLONE_VFORK(0x4000)，**glibc posix_spawn 的标准起子进程手法**（火狐起 gspawn/helper 全走它）；随后 `[futex] blk task=2 uaddr=0x15212818 want=0xffffffff`，一直挂到测试结束（约 3 分钟）无人唤醒；pid 45/46 全程无 [exit] 记录。
- **判读**：e26c 的「静默消失」不是崩溃是挂死——posix_spawn 依赖 CLONE_VFORK 语义（父进程挂起直到子进程 exec/exit），内核 proc_do_clone 未实现 VFORK 挂起，spawn 协议里等 0xffffffff 变值的 futex 等待者永远等不到写值+wake。与 19:39 巡查「等一个永远不会来的信号」吻合，现在有了 syscall 级实锤。
- **下步修法（供当班）**：①proc_do_clone 补 CLONE_VFORK 挂起语义（父挂起、子 execve/exit 时唤醒）；②或先给 execve 补串口跟踪看 46 号去向（exec 成没成、死没死）再定。修完回归点：pthread join 两循环仍须全绿（别把 v1.89.1 的成果改坏）。

## v1.89.10/v1.89.11 e26q~e26u：ld.so+0xa60d pf 指令级定位 + SMP 假设被否（2026-12-09 06:23 班）
- **e26t 反转**：-smp 1 也复现 `[pf] rip=0x80a60d cr2=0 err=5`（与 e26p -smp 2 签名全同）。e26s 干净 vs e26t 中招同为单核 ⇒ pf 是与核数无关的高方差时序竞态，「-smp 1 = GUI 推进通道」假设作废。
- **事件链（e26t 只输入了 ffx --version，脚本 BrokenPipe 后无 GUI 命令）**：--version 一条命令就触发两轮绿色 fork 短进程 → resolv.conf 探测 → glxtest vfork+exec 走通（ret=0）→ dlopen 式 open ld.so.cache（ENOENT）→ fork child47 → pf。--version 路径深度远超此前认知；pf 在 glxtest 成功之后、futex 挂死之前。
- **指令级定位**：disk3 LBA 2112 提取 ld.so（vaddr=文件偏移，AT_BASE=0x800000）。0xa60d=`mov rax,[r13+r12*8]`——link_map 指针数组遍历，cr2=0+err=5 ⇒ **r13 数组基址为 NULL**（l_searchlist.r_list 类读到 0）。v1.89.10 的初始栈块倾倒显示 argv/envp/auxv 完好（AT_PHDR=0x1000040 等全对）⇒ e26h「落栈块被改」假设排除，嫌疑收敛到堆里链接表数组指针 / fork 拷贝漏页读零——与 127 案（路径参数垃圾串）同属 fork/exec 拷贝路径嫌疑族。
- **v1.89.11**：vm.c pf 行补 task=（sched_cur_task()），判 pf 父/子归属；e26u 验证跑已发。
- **工程教训**：guest 死（pf 停机）后 QEMU 自行退出，脚本 monitor 调用全可能 BrokenPipe——测试脚本对 monitor 必须容错，串口是唯一真值。disk3 FFS 表解析：magic=XHGFFS3(7B)+u32 count@offset7，ENT=<56sIIII> 72B/条自 LBA 1。

## v1.89.15 「128M 复跑确认」证伪 + 内存工况裁定：1G 是火狐唯一合法工况（2026-12-09 13:33 大肥鱼自主唤醒班）
- **背景**：pf 案锁定「装载器读歪 DT_RELA」后，中场圆桌定「结论待 128M 复跑确认」（因探针班两度 1G 违反 128M 铁律被记过）。
- **128M 复跑实测（stress_e26_128.py 1 2）**：2/2 确定性 exit127，现场干净——栈块/auxv 全好（AT_BASE=0x800000、AT_ENTRY=0x10848f2、argv 串完好），ld.so 正常开工，open /etc/ld.so.cache ENOENT → open /lib/x86_64-linux-gnu/libpthread.so.0 ret=3（成功）→ 随即 [exit] main code=127，无任何 [mm] 行。对比同镜像 1G 批（ab_r2）：同样 opens 全过、线程跑通、走到 dependentlibs.list//ffx/ 库。⇒ 128M 下 ld.so 打开成功但**读到垃圾内容**，按「必需库加载失败」标准退出码 127 退场，根本走不到 pf 案发现场。
- **根因（设计使然，非新 bug）**：B 区（库/堆空间，0x8000000 起，恒等映射 VA=PA）自 v1.79 M5 起只在 -m 1G 及以上启用——vm.c:82「B 区顶：-m 1G 及以上返回 0x3E000000，否则 0（未启用）」、vm.c:419「B 区建区（-m 1G 起用，-m 128M 空转）」。128M 物理内存顶正好是 0x8000000，B 区无物理可映射。
- **裁定**：
  1. 「128M 复跑确认」计划作废——pf 签名是 1G 工况的合法现象，「装载器读歪 DT_RELA」结论无需复跑确认，直接在 1G 下继续（下一步仍是 ffload 阶段倾倒 DT_RELA 比对 disk3 原文）。
  2. **巡查分身两次 1G「超配」记过平反**——火狐压测写死 -m 1G 是正确工况；128M 铁律只适用于内核调试（KASLR 窗口 64~128MB）。
  3. 工况守卫落地：os/qguard.py 统一出口（内核调试 128M / firefox=True 1G，不开放任意传参）；stress_e26.py 显式 MEM='1G' + 断言。
- **宿主侧旁证（.tmp_rela_audit.py）**：disk3 全仓 124 文件 DT_RELA 审计——所有库 vaddr==文件偏移、RELA 均在 PT_LOAD 内；唯一 ET_EXEC 是 firefox 启动器（vaddr=0x400548≠off，但 shell ffx 直装 firefox-bin，不在 exec 路径）；内核 load_segments 用 ph->offset→ph->vaddr 标准映射，第 4 LOAD 段 0x1000 错位无碍。**cr2=0xbb89eb79e7eed236 的字节序列在 floppy/disk2/disk3 三盘全无命中** ⇒ 表项垃圾是内存里产生的（未初始化/确定性互踩残留），不是磁盘原文读歪——与「HWM 修复方向对但没打中」吻合。
- **教训**：铁律要写清适用工况。「-m 128M」是内核调试铁律，机械套到火狐压测会把正确工况当违规、把废跑当复现；裁定依据必须是设计文档（vm.c 注释）+ 实测对照，不是「上次怎么判的」。

## v1.89.16 monitor 取证三连：停滞卡在 glxtest 本体装载、RELR 表内存完好、pf 垃圾表项另寻现场（2026-12-09 12:23～14:23 大肥鱼班）

- **取证通道打通（重要方法论）**：QEMU monitor `x/` 命令走当前 CPU 的 CR3——停滞时 CPU 在内核（CR3=0x1000 内核页表，恒等映射），`x` 等效读**物理内存**；配合 cont/stop 连续采样可抓不同任务的 RIP。驱动脚本 .tmp/abprobe_driver.py（单次取证）与 abprobe_driver2.py（12 次连续采样），流程：QEMU 起→50s→boot→45s→export DISPLAY→ffx -no-remote→等停滞→stop→取证。
- **停滞场景内存定案（run1/run2 两轮一致）**：停滞时物理 0x800da8 的 ld.so RELR 表 = `0x36370/0x37d88/0x3fe001`，**与文件原文逐位一致**；0x800000 ELF 头/e_entry=0x1f530 完好；0x1000000 glxtest ELF 完好；0x836370=0x82f074（=文件 0x2f074+0x800000，RELR 首写已生效）、0x837ed0 DT_RELA d_ptr=0x800d60（已就地加基址）——这些是**本 boot 前序 exec（shell/firefox）的遗留映像**，非本次 exec 产物。⇒ **「内核把 seg0 尾部装坏/表区是垃圾」在停滞场景证伪**；pf 案的垃圾表项必须在 pf 当场抓（表在别的实例里确实可能坏，或坏在 ld.so 开跑之后的窗口）。
- **停滞点收窄（v1.89.16 分段标记）**：proc.c elf_load_disk_sl 成功后加 `[exec] main loaded entry=` 标记。run2 复跑：串口停在 `[exec] path="/ffx/glxtest"`，**main loaded 未打出** ⇒ 停滞卡在 **elf_load_disk_sl（glxtest 本体装载）内部**，ld.so 还没轮到装。嫌疑：ffstore_read→ata3_read（PIO 有界自旋 100 万次上限，不会永久阻塞，失败会返回 -5/-8 且 exec 失败有日志——但串口寂静）；vm_user_zero_present；load_segments_sl 页分配。子任务要么阻塞在某通道、要么可运行却不再被调度（丢任务）、要么卡在无输出循环。
- **run3 意外收获（exit127 表型）**：第三轮未停滞，glxtest 子进程 `[exit] child pid=45 code=127`（已知间歇老 bug 家族）；停机后 12 次连续采样 RIP=0x4000102×9（内核空转 idle）+0x40084ee/0x4003ed0/0x400445f 各 1——exit127 后系统回桌面正常空转，无野指针。停滞场景的子任务 RIP 尚未直接抓到（三轮里两轮停滞但只做了单次采样），**下一班首选：停滞场景 cont/stop 连续采样抓子任务现场**；备选：elf_load_disk_sl 内部（ffstore_read 每段前后）加细粒度标记。
- **构建**：v1.89.15 探针（proc.c elf_load_interp 返回后倾倒 RELR 表+DT_RELA+flag38e06）+ v1.89.16 分段标记，build 13:26 完成；两探针在停滞场景均未触发（卡点在它们之前），保留待 pf/exit127 场景自动落证。
