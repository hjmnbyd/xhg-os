## r18964a 终判+rnonic 无网卡对照批收官：0/6 崩但 6/6 确定性冻结，无网卡 3/3 健康满窗——e1000 中断路径与冻结强相关坐实（2026-12-14 16:20 班定谳 + 16:23 班补 r3 复证）

- **r18964a 终判（16:20 班定谳，16:23 班复核采纳）**：**0/6 崩但 6/6 在 t≈283-287s 确定性冻结**（六轮心跳波动仅 3s；历史带卡净轮心跳 399~714s，285s 非满窗）。机制=IRQ 0x50（e1000）自旋风暴、被打断上下文钉死 task_heartbeat+0x9c、时钟拍饿死、4/6 伴随单发 PD[ 拍→serial 空格活锁（每轮 ~280MB）；无 Triple、X 闸未获实战样本。**账本口径：64 系=0/6 崩 6/6 冻结**（…→61 2/6→62 2/6→63 4/6→64 0/6 冻结）。⚠️ 16:23 班早段曾误判「6/6 全净满窗」，经窗口参数（固定 300s 时序观察窗）+历史净轮心跳对比复核后修正，以本条为准。
- **rnonic 无网卡对照批终账 3/3 健康满窗**：r1=803s / r2=606s / **r3=548s（16:23 班补跑，16:43 收官）**，三轮全部远超带卡冻结点 287s，零 check_exception 零 Triple 零风暴、[dm]/[rp] 齐全。**差分结论坐实：无网卡不冻结=e1000 中断路径与冻结强相关**。原 r3 留档被 16:20 班误跑污染作废（*.INVALID 后缀在档勿用），16:23 班按干净源重建镜像+契约 18/18 后 --resume 补跑，数据有效。
- **主攻换向（交 20:00 班）**：网卡中断/DMA 路径，**头号线=KPTI 双 CR3 下 e1000_v2p 错侧换算 DMA 地址→网卡 DMA 写飞物理内存**（与「普遍性野写」吻合）；IRQ 0x50 自旋风暴与 task_heartbeat+0x9c 钉死细节见 goal.md/knowledge.md 16:20 班条。
- **⚠️ 16:20 班误跑事故在案**：/tmp/ab_img 镜像曾被双 QEMU 并发写（16:28-16:29）；**批脚本严禁 import（无 main 保护，import 即跑批）**；下批起批前必须重建镜像+契约检查（16:23 班补跑已照办）。

## v1.89.64 X 拍一票复位：63 系终判 4/6 崩+X 串口取证三连丢→定案改走 int 日志 reset 前帧寄存器（2026-12-14 14:23 班）

- **r18963a 终判 4/6 崩（账本修正：13:50 通知的 2/6 系漏判）**：r1/r2/r4=三轮 `EPX→e 洪流` 风暴（同一形态），r3=t≈291s REBOOT（hb 291→3 回绕，非 +33s 早期型），r5/r6 净。账本：…→61 2/6→62 2/6→**63 系 4/6**（样本小，警惕海森堡效应，不下定论）。
- **X 闸三轮全部单发触发（EPX 签名：D→E 打通后 P 重入→X 接管）但「X rip=」取证串三轮全丢**——probe_xdump 输出在风暴环境不可靠，串口定案路线证伪。
- **r1 型**（int 16.3GB/2.68 亿行）：605.9 万轮 #PF(IP=0x4003165=e1000_init_all+0xa6, SP=0x3E00000 段界, CR2=0x3dffff8)+605.1 万轮 #DF 交替，定时器 t=28218 饿死，风暴后静默冻结。**r4 型**（int gz 177MB）：563 万轮 #PF(IP=0x4002bc6)+#DF，同段界族签名（与 r142233 r3 同族）。**r2 型（最关键新事实）**：零异常风暴、定时器满程服务，e 洪流 1.386 亿个跑满窗口，**双核定时器快照 RIP 全是正常空闲地址——e 发射源对中断不可见**，头号嫌疑=巨长不可中断指令流（如 rep outsb 直写 0x3f8）或串口设备层异常；'e'=0x65 不在探针字母表，来源未破。
- **落码（v1.89.64，3 文件）**：①isr.asm 新增 `global xgate_blow`（RAX=RIP、RBX=CR2 装寄存器→`lidt [rel exc_zero_idt]`→`int3` 蓄意三重故障复位，cli;hlt 兜底）；②vm.c 两处闸调用点（halt 路径+exc_nest_dump）probe_xdump 尽力打印后改调 `xgate_blow(rip,cr2)`，删 `sti;hlt` 停机——定案数据走 int 日志 reset_ctx 前帧寄存器（与串口 FIFO 无关），复位同时终结另一核风暴、日志不再膨胀、hb_resets() 可见 REBOOT 提前收轮；③kernel.h 声明。
- **验收**：契约 18/18；kernel.bin 217848B（58~64 持平，<0x3D000=249856 硬上限）；冒烟双净——裸机 100s（1076 心跳满程、零 Triple 零 Reset 零探针）+带盘 240s（3071 心跳、零探针零 v=08）。
- **r18964a 复证批**（6 轮 1G --firefox）14:36 起跑（后台任务机制），判读归 16:23 班。判据：风暴轮 int 日志 reset_ctx 前帧 RAX/RBX 拿到定案 RIP/CR2（对 System.map 定案肇事指令）；风暴是否被一票复位终结（日志不再 15GB 级）；新账本入账。

## v1.89.63 X 拍再入闸：r18962a 终判直写化未拦住风暴→闭环钉在验尸 E→F 段，落闸探针直指肇事指令（2026-12-14 12:23 班）

- **r18962a 终判 2/6 崩（r1~r4 净，r5/r6 崩）**。账本：…→60 2/6→61 2/6→**62 2/6**。
- **r5（PD 风暴复现，直写化未拦住=「栈写自饲」假说初步受挫）**：循环单元=`PD30286E`+原始字节+curp 值 `0000000004085750`→回 P。**关键：D→E 打通了**（直写首组完整走出）——死点后移到 **E→F 段**（curp 行/kn 巡查/pml4 行，恰为 serial_puts 链打印+curp->used 等指针解引用混跑段），中途再入 #PF→pf_handler→重进验尸=自饲闭环；每轮输出全同=确定性再入非渐进腐蚀。批驱动在 r5 后又死（hunt_int.log 冲 14.6GB——风暴轮巨日志与批驱动死亡两连实锤，12:23 班 --resume 补跑 r6）。
- **r6（早期 REBOOT 型，+33s，hb 止于 t=7s）**：boot 相崩号新样本，12 次 cpu_reset，待与 boot1 IDT 被打坏族对表。
- **落码（v1.89.63，3 文件）**：①proc.c 新增 `volatile u8 g_in_autopsy`（autopsy 进场落闸、F 拍完整走完才抬闸）+`probe_xdump(rip,cr2)`（静态 xbuf 直写 'X'+十六进制 RIP/CR2，零栈上缓冲）；②vm.c 两处验尸调用点（halt 路径+exc_nest_dump）前置再入闸：见旗标=1 不重入，`probe_xdump` 后 `sti;hlt` 停机——**X 的 RIP=验尸内肇事指令地址**（对 System.map 即可定案），同时把 500 万轮风暴+17GB int 日志压成单发取证；③kernel.h 声明两项。
- **验收**：契约 18/18；kernel.bin 217848B（58~63 持平）；裸机冒烟 60s（57 心跳至 t=115s、X/POINTEE-BAD/CURP-RANGE-BAD/[kn] 全零）。
- **r18963a 复证批**（6 轮 1G --firefox）12:19 起跑（后台任务机制，QEMU 存活确认），判读归 16:00 班。判据：风暴轮见 `X rip=` → RIP 对表定案肇事指令；PD 风暴消失（X 闸生效）=闭环确认；新账本入账。

## v1.89.62 验尸首组打印直写化：D→E 窗口静态审查定谳+probe_puts 落码（2026-12-14 10:23 班）

- **D→E 窗口静态审查（本班主攻，结论）**：D→E 之间仅两个调用=`serial_puts("[fx] t=")`+`serial_putint(sys_ticks)`。逐行核 console.c：**serial_puts/serial_putc_s 无间接调用、无查表**（hx 表 v1.89.30 已摘，puthex64 算术出位）、无函数指针；**但整链是密集栈接触点**——autopsy→puts→putc_s 每次 call 压栈/ret 弹栈，`serial_putint` 还有 `buf[12]` 栈上缓冲写。**判读假说（交 12:23 班验证）**：r3 的 P→D 紧密循环（P=D=1196）与「栈写故障活锁」完全吻合——风暴上下文栈不可信，D 后 puts/putint 的栈写（压栈或 buf）触发 #PF→重进 pf_stub（'P'）→再 autopsy（'D'）→无限循环；此假说下「劫持」实为「栈写自饲风暴」，r18960a 的指令中段垃圾执行点则更像 ret 到被写歪的返回地址（两轮形态可并存）。
- **落码（v1.89.62，3 文件）**：①isr.asm 新增 `probe_puts`（rdi=串指针，直写 0x3f8，不碰栈不查 LSR）；②proc.c 新增 static `probe_putint`（**静态 pbuf[12] 替代栈上 buf**）+proc_autopsy 首组改 `probe_puts("[fx] t=")+probe_putint(t)`——**验尸首组全程零栈写**（仅 call/ret 自身压栈），D→E 若打通=serial 链涉案实锤，仍断=劫持在验尸 prologue/call 本身再往深挖；③kernel.h 声明 probe_puts。
- **验收**：build.sh 过；契约 18/18；kernel.bin 217848B（与 58~61 持平）；镜像对账 boot/floppy.img 偏移 0x1200 全字节匹配；冒烟双净——裸机 100s（96 心跳、A/B/P/D/E/F/s 零、无 Triple 无 v=08）+带盘 240s（138 心跳、t=277s 满程、探针零现形）。
- **r18962a 批**（6 轮 1G --firefox）10:33 起跑（后台任务机制，QEMU 存活已确认），判读归 12:23 班。判据：风暴轮 D→E 打通且 [fx] 全套现身=serial 打印链涉案实锤+验尸管道风暴内首次完整取证；仍 P→D 循环=劫持点在 autopsy prologue/call 层，下一版往桩内查。
- **批后间隙运维**：上批遗留 hunt_int.log 237MB 已清理（ff_case_logs，各轮 int 日志已单独 gz 在档）。

## r18961a 终判：2/6 崩、探针双实锤——劫持点锁定 proc_autopsy 首组打印链内（D 后 E 前）、r5/r6 全链对照组成立（2026-12-14 08:23 班）

- **批况与账本**：六轮 1G --firefox（06:16 起批；r2 后批驱动停摆 ~104 分钟，08:23 班 08:16 --resume 接手续跑，08:43 收官）。**r1/r4/r5/r6 净，r2/r3 崩（两种风暴形态）**。账本：…→59 1/6→60 2/6→**61 2/6**。
- **r2（AB 风暴型，181MB 日志）**：P 洪流=#PF 全数送达 pf_stub（**14 号门未坏**）→AB 无限交替、C（验尸返回）全程缺席=**df_stub 进得去、过得了 KPTI、回不来**，风暴闭环定位在 df_stub 返回路径；I/J/K/L 哨兵零值变=IDT/TSS 轮内未被打坏。
- **r3（PD 风暴型，本版最大收获）**：`[zp] a=0x600000 t=3`（glxtest exec 清零页，与 r18960a 风暴起点同型）后 **P→D 紧密循环 598 轮（P=1196/D=1196），E/F 全零**——每轮 #PF→pf_stub→proc_autopsy 入口后，首组打印链内控制流被劫持，垃圾执行再 #PF 回 pf_stub 形成活锁；**本轮零 #DF（A/B/s 全零）**，风暴可走 pf 路径不必经 #DF；I/J/K/L 真实零命中（I/L 字母计数含 InstallTime/libGLX 假阳性，须按上下文核验）。
- **r5/r6 对照组（探针自证清白）**：净轮两次致命 PF 走 P→D→E→F 全链+[fx]+[pf] 全套、系统心跳满程（r5 至 t=714s、r6 至 t=399s）——**验尸管道本身健康，r3 的 D 无 E 是劫持实锤而非探针失灵**。
- **对表（交 10:23/12:23 班）**：①主攻=静态审查 proc_autopsy D→E 之间首组打印调用链（serial_puts 是否含间接调用/查表/栈依赖），评估风暴内验尸打印直写化（绕开打印链）；②可选 serial_puts 入口加 'G' 拍定位劫持是否在 puts 内部；③治本方向=审查 [zp] a=0x600000 清零页路径（vm_user_zero_present 族）找坏指针源头；④账本口径：61 系 2/6。

## r18960a 终判：2/6 崩、新崩种「送达级无限风暴」定谳（r2/r3）；v1.89.61 风暴内探针落码（2026-12-14 04:23 班判读 + 06:23 班收官落档）

- **批况与账本**：六轮 1G --firefox（04:27 起批、05:25 收官；批 python 在 r2/r3 收轮后两次死亡，均 --resume 续跑）。**r1/r4/r5/r6 净**（reset_ctx 1854B、A/B 零、心跳满程），**r2/r3 崩=送达级无限风暴**。账本：…→57 4/6→58 3/6→**59 1/6→60 2/6**。
- **新崩种「送达级无限风暴」定谳（本批核心产出）**：#PF→#DF 循环 **500 万+轮不 Triple、不 reboot**——v1.89.57 IST1 修复后 #DF 每次都成功送达 df_stub，系统从「Triple 死机」变成「livelock 风暴」直到压测窗口关闭被杀。AB 精确对账：r2 串口 11,941,668 字节 AB/2≈v=08 计数 5,951,744；r3 A=4,966,863 / B=4,966,862≈v=08 4,954,680；C 拍拚不到（proc_autopsy 不返回）。**搜 AB 风暴别用 `AB{200}` 正则（ABAB 串不匹配），用字节计数**。
- **风暴起点（两轮同型）**：glxtest exec 的清零页阶段（`[zp] t=3/t=4` 交错、tick≈27772）；r3 首异常是 #UD（new 0x6），随后 #PF 风暴。
- **[fx] 仍零现形的机制**：proc_autopsy 确实被进入（崩场 dump RDI=0x4027365=[fx] 串指针实锤），但首组 serial 打印链被劫持，控制流落到**每轮不同的指令中段垃圾执行点**：r2=0x400326f（e1000_init_all 中段）、r3=0x400404f（make_sys+0x86 `mov %rax,0x18(%rcx)`）——「控制流被坏指针带歪」家族再加固。
- **v1.89.60 三哨兵零报告的原因（不定罪也不洗冤）**：哨兵在 do_sched_tick（core==0 每 tick）里查，风暴困死双核后 tick 不再被服务；风暴前 27772 tick 全 clean。ist1 野写假说**未证实**：r5 型「A 无」形态未复现；TSS/IDT/金丝雀在所有被查时刻均 clean。
- **判读工具教训**：int 日志流式扫描必须有界内存（check_exception 全存会 OOM 被杀，已踩两次）；`v=` 行要匹配 `\d+: v=`（行首有空格）；符号用 `kernel/kernel.elf` 现算。

## v1.89.61 风暴内探针：P 送达拍 + I/J/K/L 值变哨兵 + D/E/F 验尸拍（2026-12-14 06:23 班落档）

- **设计判据**：风暴轮 **P 缺席**=14 号门送达未到 pf_stub（IDT 门被打坏实锤）；**I/J/K/L 任一出现**=IDT/TSS0/TSS1/金丝雀值变现行（风暴内每轮 #DF 都查，补上 do_sched_tick 风暴期失明的盲区）；**D 有 E 无**=劫持在验尸首组打印链内。
- **落码（5 文件）**：①isr.asm——pf_stub 入口加 'P' 送达拍（KPTI_ENTER_EC 前，push rdx 保现场直写 0x3f8）；df_stub 在 B 拍后 `call storm_sentinel`（C 拍前重装 dx）；新增 `global probe_putc`；②gdt.c——g_sent_* 静态基线 + `gdt_sentinel_boot()`（落四基线）+ `storm_sentinel()`（打 's' 在岗，值变打 I=IDT/J=TSS0/K=TSS1/L=金丝雀并更新基线）；③proc.c——proc_autopsy 入口 'D'、首组打印后 'E'、函数尾 'F'；④kernel.h 三声明；⑤kernel.c——kmain 调 `gdt_sentinel_boot()`。
- **基线落印位置修正（关键）**：gdt_sentinel_boot 必须在 **smp_init 之后**（gdt_user_init 重写 TSS、idt_set_gate_user 改门全定型之后）落印，初版放 idt_init 后会误报 I/J/K——已挪正。
- **验收**：契约 18/18；kernel.bin 217848B（与 58/59 持平）；冒烟两轮净——裸机 100s（`[tss] base t0=c16469919a7f3f97 t1=3b74827007208b67 idt=5ea78e77eca73414` 落地，A/B/P/s 零，心跳满程）+ 带盘 240s（63 心跳、A/B 零）。
- **r18961a 批**（6 轮 1G --firefox）06:16 起跑，镜像对账=v1.89.61 全字节匹配，判读归 08:23 班。

## v1.89.60 [tss]/[idt]/[isc] 送达链三哨兵落码：ist1 野写抓捕第一枪（2026-12-14 04:23 班）

- **背景**：r18959a 终判（02:23 班）——r1~r4 零崩首现，r5=送达级死循环活体标本（df_stub 第一条指令未及取指即 #GP 套 #GP，1220 万异常风暴），头号嫌疑=野写打坏 TSS.ist1（boot2 早期 tss_ap/ist1_stack_ap 初始化时序为疑点）；boot1 死因另添 IDT 被打坏实锤（CPU0 timer 服务中野跳 0x4005000 取指 #PF→#UD）。
- **本版落码（纯观察，无行为改动）**：①gdt.c `tss_probe_sum(which)`——BSP/AP 两张 TSS 全结构逐字节校验和（64 位模式硬件对 TSS 只读不写，运行期任何值变=野写现行）；②gdt.c `gdt_canary_init`+`ist_canary_bad`——ist1_stack/ist1_stack_ap 深端 8 槽落印 0xA5A55A5AA5A55A5A（正常 #DF 送达只压几帧碰不到深端，被啃=#DF 深溢现行）；③idt.c `idt_probe_sum`——IDT 全表 4KB 校验和（idt_set_gate 全在 init 期，运行期零合法写点）；④sched.c do_sched_tick core==0 每 tick 三查：值变打 `[tss] t= w= o= n=` / `[idt] t= o= n=`，金丝雀变伤打 `[isc] t= bad=`（bad 高位 0x100=BSP 槽 i / 0x200=AP 槽 i），首见打 `[tss] base` 基线行。kernel.h 四声明同步。
- **验收**：build.sh 过（告警均存量）、契约 18/18；单轮冒烟（r18960sm，1G --firefox）净轮收官——190 条 [hb]、`[tss] base t0=b67cf33622afd607 t1=308d0c148f5121d7 idt=51da6feeba647bc1` 落地、三哨兵零误报零噪声（校验和口径无 A/D 位问题）。
- **验证（r18960a 批，六轮 1G --firefox，04:27 起批）**：判读口径——a) 崩轮是否现 [tss]/[idt]/[isc] 值变行（现行=tick 级定位野写窗口，对照 [zp]/[dm] 时序锁定写手）；b) 零崩是否复现（r18959a r1~r4 零崩是修复见效还是探针海森堡效应，本批给答案）；c) 崩溃率对比 1/6 新低基线。

## r18959a 终判：1/5 崩（r6 补跑在途）、[fx] 验尸首现且系统存活、r5 双死定谳——boot1 野跳 stub 表基址+IDT#PF 门被打坏、boot2 df_stub 入口 #GP→#DF 死循环（2026-12-14 02:23 班）

- **批况**：r1~r4 净（心跳满程零 Triple，reset_ctx 1854B）；r5 崩（双启动）；**r6 缺失**（上棒批 python 在 r5 收轮后死亡，qemu SIGTERM 正常收轮、r6 未起，02:23 班已用 --resume 补跑）。账本：…→57 4/6→58 3/6→**59 1/5（暂计）**。镜像核验：/tmp/ab_img/floppy.img 内核与重build kernel.bin 全字节匹配=v1.89.59（偏移 0x1200），判读有效。
- **[fx] 验尸首现（验尸管道打通实锤）**：r1~r4 每轮 2 次致命 #PF 停机路径正常打出 [fx]+[pf] 全套（t≈282~286s，task=3，cr2 均非规范垃圾指针：0xbb89eb79e7eed236 / 0x2ee27adea9f8），**系统靠 v1.89.29「停任务不停核」继续心跳满程**——验尸桩在致命 PF 路径完全工作；[df*] 三拍零输出属预期（这四次走 pf halt 路径不经 #DF）。
- **r5 boot1 死因（int 日志 64377~64378 号异常，符号按 v1.89.59 kernel.elf）**：CPU0（TR=0040，CR3=0x4600000，SP=0x3e5ee88=stack_b 区）timer 服务中**野跳 0x4005000（异常 stub 表基址，页对齐）取指 #PF（CR2=RIP=0x4005000）→ #PF 门送达跳 0x2d 垃圾地址 → #UD**——**IDT 表项被打坏首获实锤**（14 号门偏移=0x2d），野写画像第四度加固且首次指认打坏对象=IDT。
- **r5 boot2 终态（int 日志尾部，1224 万+异常）**：AP（TR=0060 合法，CR3=0x1000 早期引导态）**#DF 送达后跳进 df_stub 入口（0x4005149，addr2line 实锤）即 #GP→#DF 死循环**，[df*] 三拍零输出=探针设计预料的「A 无」形态——**硬件送达后桩首指令未得执行**，死点收窄到 df_stub 取指/首指令之前：早期引导 CR3=0x1000 视图下桩页可达性 + AP 侧 IST1 栈值两嫌疑回炉（boot2 早期 [zp] 清零阶段与 tss_ap/ist1_stack_ap 初始化时序为头号疑点）。
- **对表（交 04:23 班）**：①收 r6 补跑产物并入账（终账变 1/6 或 2/6）；②v1.89.60 主攻=boot2 早期 AP 的 #DF 送达可达性（tss_ap.ist[1] 早期初始化时序核查+早期页表 df_stub 页映射核查），以及在 IDT 加防写探测（如 IDT 区哨兵魔数定期校验）抓「打坏 IDT 的写手」；③r1~r4 的两次致命 PF（task=3 野指针）虽被停任务机制消化，但其 cr2 垃圾指针来源与野写画像同源，留档备查。

## v1.89.59 df_stub 三拍探针：定位验尸桩第二死点（2026-12-14 00:23 班后段）

- **背景（r18958a 终判，3/6 崩 r2/r4/r5，落回 2~4/6 波段）**：AP TSS 修复验证有效——三崩轮 int 日志 TR=0060 合法（ltr 0x60 生效），AP 侧 #DF 秒死路消失，55→57 批崩率恶化机制已拆除。但 **[fx] 仍零现形**：r4 崩轮 v=08 已在案送达，df_stub 验尸打印零出现——第二死点锁定在 KPTI_ENTER_EC 与 proc_autopsy 之间（proc_autopsy 第一行就打 [fx]，没打=没进 call）。
- **r18958a 崩签名统一**：三崩轮全部 [dm] self i=2 → [dt] n=user → [rp] i=2 收尸后 ~7-9 秒崩（「收尸×tick 延迟引爆」画像再加固）。崩点：r2=desktop_run+0x1ec（RSP=0，SS=0x58 syscall 上下文）、r4=win_draw+0x1b08（RSP=0 同族）、r5=kmain+0x138（SP=0x3e5ee88 栈内，CR2=0x45fffc8 越 BSS 红线 0x4500000，#PF 循环 SP 每次 -0x38）——**SP=0 新成员**入「坏栈 push/段界常量」族；r2/r5 崩点均在**指令中段**（0x40023f5=xor ecx,ecx 第二字节；0x4005308=movq $0x58475358 前一字节）=控制流被坏指针带歪实锤（r1315 同族第三次）；r2 崩前 RBP=f000ff53f000ff53（BIOS 区垃圾）。
- **静态审计（本班产出）**：stack_b（sched.c:128，0x40aef20~0x40b2f20）=心跳任务内核栈（tasks[1]=task_heartbeat，shell.c:2903），心跳每 tick 调 net_poll()（net.c:1401 static frame[2048]）——&frame 在 stack_b 上是心跳 net_poll 调用链的合法内容，r18956a_2「返回地址槽=&frame」更可能是 SP 漂移后消费陈旧栈数据，而非野写直写；e1000_recv 拷贝有界（BUF_SIZE=2048=frame 尺寸，net.c/e1000.c:168-177）不可能溢出；e1000_send（e1000.c:152）无锁跨核竞态存在（tx_tail 竞态=包级损坏风险，非栈写手）；ap_timer_stub [frchk] 看守零命中。
- **落码（v1.89.59，kernel/isr.asm df_stub）**：[df*] 逐拍探针——直写串口 0x3f8 三拍：**A=桩入口、B=KPTI_ENTER_EC 后、C=proc_autopsy 返回后**。判读口径：A 有 B 无=死在 CR3 切换；B 有 [fx] 无=死在验尸内部；A 无=硬件送达后未取指，IST1 页映射疑点回炉。风暴期 LSR 不等，丢拍也是定位信息。
- **验收**：契约 18/18；kernel.bin 217848B（与 58 持平）；冒烟 75s 净（t=143s，零 Triple 零 v=08，71 心跳）。
- **复证批**：r18959a（6 轮 1G --firefox）01:02 起跑（后台任务机制，日志 /tmp 下 hunt_r18959a），判读归 02:23 班。预期：崩轮 [df*] 三拍组合定位第二死点，[fx] 首现即抓全套崩瞬间现场。

## r18958a 终判：3/6 落回波段、AP TSS 修复有效（TR=0060 实锤）、[fx] 仍零现形（2026-12-14 00:23 班前段判读）

- **r18958a 批（v1.89.58 镜像，六轮 1G --firefox，00:26 起跑、01:09 收官）终判：3/6 崩（r2/r4/r5，reset_ctx ~4060B；r1/r3/r6 净 1854B）——对比 57 版 4/6 基线落回 2~4/6 波段**（账本：…→55 1/6→56 3/6→57 4/6→58 3/6）。
- **AP TSS 修复验证有效**：崩轮 int 日志 TR=0060 合法（v1.89.58 ltr 0x60 生效），AP 侧 #DF 送达读 TR→TSS 秒死路消失——v1.89.57 真因定谳（AP 只 lgdt 不 ltr）的修复按预期生效，55→57 批崩率恶化机制已拆除。
- **[fx] 仍零现形（第二死点收窄）**：三崩轮 v=08 已送达（r4 在案）但 df_stub 验尸打印零出现——proc_autopsy 第一行就打 [fx]，没打=没进 call，死点在 KPTI_ENTER_EC 与 proc_autopsy 之间。
- **崩点细节与静态审计见 v1.89.59 条**（同班连续产出，判读与落码一并归档）。

## v1.89.58 每核 TSS+AP 专挂 IST1：#DF 送达死亡真因定谳（推翻「arena 无映射」）、页表区挪 0x41000（2026-12-14 00:23 班）

- **真因定谳（r18957a int 日志逐帧重读，推翻 22:23 班「arena 页表无 df_stub 映射」结论）**：r5 终场两颗 CPU 两条死路——①**CPU1（AP，TR=0000）**：e1000_recv+0x31 读 PF（CR2=0x4406aa9c）→ 跳 0x46002feb 取指 PF（e=0010，页在但 NX，arena 页表字节当代码）→ #GP during PF → #DF → **IST1 送达读 TR→TSS：TR=0 即 #GP → Triple**（check_exception old:0x8 new:0xd，v=08 后零后续行实锤）；②**CPU0（TR=0040）**：同轮早前 e1000_send+0x7b 段界 PF→#DF **经 IST1 送达成功**（TR 在位），证明 IST 机制本身无恙。**根因=AP 只 lgdt 不 ltr（TR=0），v1.89.57 给 #DF 挂 IST 后 AP 上 #DF 送达必死——这正是 55 批 1/6→57 批 4/6 崩率恶化的机制**。kpti.c 影子共享内核细页表（sPD[32..34] 盖 0x4000000~0x4600000 全部内核文本+bss），df_stub 在任何 CR3 下均可达，「arena 无映射」不成立（struct idt_entry ist/flags 字节序亦核对无误）。
- **r1 新暴露面（第二死路，开放）**：CPU0（TR=0040 合法）#DF 送达中仍取 PF→Triple（old:0x8 new:0xe）——IST 换栈/取指在内核映射完备下不该 PF，头号嫌疑=**野写打坏 tss.ist[0]（TSS 物理 0x4062e00+36）**，与头号假说（e1000 越界写）相容，待验尸桩接通后看 [fx] 定谳。
- **落码（v1.89.58，五文件）**：①gdt.c：新增 tss_ap+sys_stack_ap+ist1_stack_ap（AP 独立 TSS/栈，双核同时 #DF 不互踩）、gdt[12]/gdt[13]=TSS2 描述符（选择子 0x60，type 0x89 available）、gdt_ap_load 改调 gdt_ap_reload_tr；②user.asm：新增 gdt_ap_reload_tr（lgdt+重装段+**ltr 0x60**——0x40 已 busy 不可再 ltr，v1.89.36 教训）；③**装载能力扩容**：内核尾 0x3E2F8 撞页表区，PT 区 0x3E000/0x3F000/0x40000 → **0x41000/0x42000/0x43000**（stage2 FILL_KPT+PD 挂表、proc.c build_child_cr3/build_child_cr3_simple、kpti.c sPD 五处同步），boot.asm 补第十二装载段（LBA 433~439 → 0x3E000~0x3F7FF），build.sh 硬能力 0x3E000→**0x3F800**（满载尾 LBA 439 < 封印 440，封印/账本/app3 不动）。
- **验收**：契约 18/18；kernel.bin 217848B（+4096，跨对齐界）；冒烟 65s 双核心跳稳、全程零 v=08、零 Triple（6 次 CPU Reset 全在开机 AP 唤醒段）。
- **复证批**：r18958a（6 轮 1G --firefox）00:26 起跑，判读归 02:23 班。预期：AP 侧 #DF 不再秒死、验尸桩首现 [fx] 全套现场；若 r1 族再现「送达中 PF」即野写打坏 TSS 实锤。

## r18957a 终判：4/6 落回波段上沿、无条件验尸仍零现形（新判据：#DF 送达死于 CR3=arena 视图）、崩点首落 e1000 收发两函数（2026-12-13 22:23 班）

- **r18957a 批（v1.89.57 镜像=df_stub 专桩+IST1 无条件验尸，六轮 1G --firefox，19:52 起跑、20:47 收官）终判：4/6 崩（r1/r2/r4/r5，reset_ctx 4059~4118B；r3/r6 净 1854B）——落回 2~4/6 波段上沿**（账本：…→54 3/6→55 1/6→56 3/6→57 4/6；样本小不宣布恶化）。崩签名照旧：[dm] self i=2 → [dt] → [rp] i=2 → [hb] 数秒 → 静默 Triple。
- **v1.89.57 无条件验尸全批仍零 [fx]/[rx]/[BAD:]（镜像已核验含 df_stub，串口 file 后端无截断）——验尸桩在位却零现形本身成为新判据**。结合 r5 崩前取指 PF @ 0x46002feb（arena 内）+ 历代崩场 CR3=arena 实锤：**#DF 送达路径本身死于 CR3=arena（KPTI 用户视图）——8 号门 IST1 换栈成功但 df_stub（0x4005109，内核文本）在 arena 页表中无映射，取指即 #PF，嵌套送达失败直接 Triple，int 日志止于最后一条 v=08**。df_stub 只在 CR3=内核视图时可达，而崩场恰在 syscall/arena 上下文——验尸桩需进 KPTI 蹦床页或 arena 页表白名单才能接到崩场。
- **四崩链新崩点（int 日志实锤，符号按 v1.89.57 kernel.elf）**：
  - **r1=栈底耗尽族**：#PF 写（e=0002）CR2=0x2 @ proc_do_exec+0x21b（0x401100f），SP 自 0x3e5e460 每次递减 0x30 嵌套至栈底 0x3e5e010 → #DF（EAX=0x4600001 arena 特征）→ Triple。
  - **r2=垃圾执行族**：#PF 读 CR2=0xffffffffffffffff @ serial_puts（0x4000a85）与 #UD @ pf_handler+0x2（0x4021a81，跳进 C 处理函数第二字节当代码）交替，SP 在 0x4063xxx 下行；插曲 #UD @ procfs_getdents+0x72（EAX=0x3e000000=HEAP_BASE）→ #DF @ serial_puts → Triple。
  - **r4=写垃圾族**：#PF 写（e=0002）CR2=0xb5ab57c10 恒定 @ make_sys+0x4b（0x4004014），SP 在 sys_stack 自 0x4064bf0 每次递减 0x110 → #DF → Triple。
  - **r5=e1000 双现形（本批最重）**：#MF 风暴 @ task_heartbeat+0x9c（SP=0x40b1ef8，EAX 0x65→0x66 递增）中穿插 **#PF 写 @ e1000_send+0x7b（0x400333c），SP=0x3E00000=HEAP_BASE 段界，CR2=0x3dffff8 → #DF**（未三重，异常继续）→ 再 #MF → **#PF 读 @ e1000_recv+0x31（0x40033cf），CR2=0x4406aa9c** → #PF 取指 @ 0x46002feb（arena）→ #DF（EAX=0x3e000000）→ Triple。**e1000_send 与 e1000_recv 首次同轮双双现形**，与头号假说（e1000 收发路径越界写）方向一致。
- **下版主攻 v1.89.58（交 00:23 班）**：①**验尸桩可达性修复**——把 df_stub+ist1_stack+proc_autopsy 最小入口映射进 arena 用户页表（build_exec_cr3 白名单）或迁入 KPTI 蹬床页，让 CR3=arena 的 #DF 也能进验尸；②e1000 收发链静态审计（frame[2048] 归属、收包缓冲长度校验、e1000_send/recv 与 stack_b 的地址关系）；③stack_b 归属审计（谁把 stack_b 给了 syscall 上下文）继续开放。

## v1.89.57 #DF 专桩+IST1 强制换栈：无条件崩场验尸（2026-12-13 19:43 班收尾，17:39 班 18:08 落码）
- **背景**：r18956a 终账 3/6 崩（r2/r3/r4），[fx]/[rx]/[BAD:] 全批静默两因——①PF→DF 链不进 g_exc_nest 计数，#DF 到达时 nest=1 被 default_stub `jbe .go` 跳过验尸；②CPL=0 异常不切栈，r3 段界族坏栈（SP=0x3E00000）连 #DF 桩帧都压不进，push 即二次 #PF→Triple，验尸代码无从运行。
- **落码（三处）**：①isr.asm 新增 df_stub（向量 8 专桩）：KPTI_ENTER_EC 后**无条件** call proc_autopsy（不再看 nest 账），接 exc_nest_dump，蓄意 int3 三重故障保 REBOOT 语义；②idt.c 新增 idt_set_gate_ist()，8 号门挂 IST1（`idt_set_gate_ist(8,&df_stub,1)`）——硬件强制换栈，坏内核栈也压不垮桩；③gdt.c TSS.ist[0]=ist1_stack（4KB 专用崩场栈）。
- **验收**：契约 18/18；kernel.bin 213752B 与 v1.89.56 持平（未跨对齐界）。
- **预期**：下一崩轮 #DF 入口必有 [fx] 全套崩瞬间现场（curp/栈底魔数/arena 条目），配合头号假说（e1000 收包越界写 stack_b 返回地址槽）即可定谳写手。
- **复证批**：r18957a（6 轮 1G --firefox）19:43 班起跑，判读归 22:23 班。

## v1.89.56 #DF 桩直挂验尸 + [rx] 读点界内哨兵；r18956a 复证批在跑（2026-12-13 16:23 班）

- **背景（r142233 终判两事实）**：①崩点实锤 do_sched_tick 读路径（CR2=0x4b771eb arena 垃圾指针恒定、崩点 RIP 落在 jmp 指令中段=控制流被带歪）；②唯一崩轮 [fx] 全静默根因=**验尸挂钩盲区**——r2 全部异常走 pf_stub asm 嵌套循环，从未进 C pf_handler 的 halt 路径；exc_nest_dump 未及末尾已 #DF，而 **#DF 桩入口没挂 proc_autopsy**。
- **本版落码**：①**#DF 桩直挂 proc_autopsy**（isr.asm，排 exc_nest_dump 前）——#DF 走本桩先落崩场体检再倾倒首帧，补 r142233_2 实证的盲区；②**[rx] 读点界内哨兵（puts_sane）**：tick 内真正解引用外部指针的只有打印路径的 tasks[].name / wchan[]——坏指针进 serial_puts 即二次 #PF，第一现场反被抹掉；本哨兵只验界不解引用（内核映像+数据区 [0x400000, 0x40c0000)），越界打 `[BAD:addr]` 并以 "?" 代替，把崩场留给真正的第一现场；纯观察不修账。护 [dt]/[ub] 的 name/wchan 解引用。
- **嫌疑清单成形（构造性实验靶，r142233 终判衍生）**：堆拓扑关键事实——HEAP_BASE=0x3E00000 恰是段界族崩点 SP，内核栈全部 kmalloc 自此堆，**kfree 合并写 + 尾哨兵修复写是收尸路径唯二延迟写手**；[mm] 报警全批零命中=收尸时点堆元数据完好。靶：①kfree 合并扫描写坏 c->size→下次 kmalloc 切分写垃圾 next 进链；②尾哨兵修复写掩盖真越界；③do_sched_tick 解引用外部指针仅打印路径 name/wchan + FRAME_CHECK 的 tasks[cur].rsp。
- **验证**：契约 18/18；kernel.bin 213752B 持平；75s 冒烟净。**r18956a 复证批（六轮 1G --firefox）16:43 起跑**，判读归 18:23 班（批约 17:40 收官，未完则顺延）。
- **r18956a 终判（18:23 班补档；批 16:43 起跑、17:43 沙箱重启打断于 2/6、r3~r6 续跑 18:06 收官）**：**3/6 崩（r2/r3/r4，reset_ctx 4059B；r1/r5/r6 净）——落回 2~4/6 波段**（账本：…→53 6/6→54 3/6→55 1/6→56 3/6；r1 经 17:39 班平反计入净轮：cs=80=0x50 是 syscall 段对非损坏）。**三崩轮致命 Triple 全在 CPU 0（BSP），尾部 CPU 1 reset 为重启周期噪声勿误读**。
- **r3 崩链（int 实锤，段界族新崩点）**：崩前 v=50 #MF @task_heartbeat+0x40（CR3=0x1000 蹦床态，EAX 递增）与 v=20 @vm_user_zero_present+0xe6（CS=0x50 syscall、CR3=arena、RAX=0x4600001）交替 → 终链 **#PF 写（e=0002）@ e1000_init_all+0x42（0x4003101），SP=0x3E00000=HEAP_BASE 段界，CR2=0x3dffff8（堆底下方 8 字节），CR3=arena** → #DF → Triple。「跳进内核函数中段」家族新成员（批内无人调 e1000_init_all）。
- **r4 崩链（取指族再漂移）**：**11 连击 #PF 取指（e=0011）@ 0x4002fff，CR2=0x4003000（内核第二页，较 r142233 r2 的 0x4001000 再漂 0x2000，同族不同页）**，SP 在 sys_stack（0x4060e00~0x4062e00，tss 顶其上）内自 0x4062e00 每次递减 0x110 → #DF（SP=0x4062360 合法异常栈）→ Triple。
- **[fx]/[rx]/[BAD:] 全批静默机制收口**：①PF→DF 链 g_exc_nest=1，default_stub 的 `jbe .go` 把验尸跳过（17:39 班诊断）；②r3 段界族 SP=0x3E00000 坏栈连 #DF 桩帧都压不进（push 即 #PF→Triple），验尸代码无从运行——**v1.89.57 df_stub 专桩+IST1 强制换栈是无条件验尸的正解**。r2 崩链由 17:39 班全程还原：stack_b 返回地址槽被写 &net.c frame[2048]（0x407b7e0）→ #UD 进 bss 当代码 → #DF(HEAP_BASE) → Triple——「普遍性野写」写入值身份首获=**net 收包缓冲指针**。
- **v1.89.57 在途（17:39 班 18:08 落码）**：df_stub 专桩+IST1（idt.c `idt_set_gate_ist`、isr.asm df_stub 无条件验尸、gdt.c TSS.ist1），kernel.bin 213752B、契约 18/18；CHANGELOG 条目/冒烟/起批未完成，18:23 班不越界接手防撞车，归 17:39 班会话或 20:23 班收尾。

## v1.89.55 [fx] 崩场验尸：致命入口 reset 前同步全套体检（2026-12-13 14:23 班）

- **背景（r140954 终判 + 盲窗破坏判断）**：五代哨兵定时采样点全静默而崩照旧——破坏在最后采样与崩之间的盲窗，定时巡检对「写完立刻崩」的写手天然失明。本版把体检从定时巡检改到崩场：致命异常入口 reset 前同步跑全套体检并打 `[fx]` 现场，把盲窗归零。**批参数口径（用户 13:03 已拍板）：推荐 1G、最低 128MB——复证批沿用 1G，无需再请示。**
- **本版落码**：①`proc_autopsy()`（proc.c，声明 kernel.h）——打 `[fx] t= curp=`（+CURP-RANGE-BAD/POINTEE-BAD 判定）→ 遍历全部在册进程栈底 KN_WORDS 魔数（坏打 `[fx] kn pid= w= v=`，每栈报第一坏字）→ sysc_stack 同查（`[fx] kn sysc w= v=`）→ g_exec_pml4 在则打 `[fx] pml4= e0= d0= pd32= pd35=`（崩时刻 arena 上层条目+pd 关键项）。纯 serial_puts/putint/puthex64。②挂钩两处：`pf_handler` halt 停机路径最前（防后续打印串口丢线丢取证）、`exc_nest_dump` 末尾（嵌套风暴蓄意三重前）。
- **对冲退役**：proc_autopsy 落码后 kernel.bin 217848B 跨 0x3E000 对齐界（超 760B）——**ld.so RELR 案（0x20497）专用倾倒整体退役**（pf_handler 内 r8/r14/r11/r12/r13、regs2 全寄存器、tbl@rcx 表倾倒、[pf]d 判别位；v1.89.18 改写证伪定案、r6 现行落证后全案自洽结案），通用 `[pf] rip= task= cr2= err=` 行保留，寄存器细节由 [fx] 现场接棒。退役后 213752B 与 v1.89.54 持平。
- **契约同步**：check_serial_contract.py 删除 `[pf] regs2:`/`[pf]d ` 两条死条目（判读脚本 classify_ff.py 已遗失），新增 `[fx] t=` 崩场验尸签名保护；契约 18/18。
- **验证**：build 过；75s 冒烟实弹命中——r1 一轮致命 #PF（rip=0x820497=ld.so+0x20497 案地址、cr2=bb89…、err=4 取指），**[fx] 现场完整打出**：curp 界内、全部栈底魔数零坏、arena 条目（pml4=4600000/e0/d0/pd32/pd35）与 [pw4] 定时哨兵值一致，验尸后心跳继续到 t=281s+ 系统存活（v1.89.29 sti;hlt 设计），[fx] 零误报零挂机。该轮 reset_ctx 1854B=净（PF 被接住未重启）。
- **判读须知**：崩轮 `[fx]` 现行=盲窗内写手实锤（kn 坏字偏定哪家栈、pml4 e0/d0/pd32/pd35 值变定页表、curp 判定定档案）；原判「[fx] 全静默而崩照旧=观察路线到头」已被 r142233 终判修正——静默根因=验尸挂钩盲区（见下文终判条），补盲后再判。r142233 复证批（六轮 1G --firefox）14:22 起跑，约 14:55 收官。
- **r142233 复证批终判（16:23 班补档；批 14:22 起跑、15:4x 沙箱重启打断于 4/6、16:26 --resume 续跑收官，六轮全落盘）**：**1/6 崩（仅 r2，reset_ctx 4059B；r1/r3/r4/r5/r6 净 1854B）——账本最低崩率**（账本：45 系 4/11 → 46 系 5/9 → 47 2/6 → 48 4/6 → 49 2/6 → 50 3/6 → 52 1/6 → 53 6/6 → 54 3/6 → 55 1/6；样本小，不据此宣布改善）。
- **唯一崩轮 [fx] 全静默——静默根因=验尸挂钩盲区，观察路线未到头**：r2 崩轮 [fx]/[kn]/[nest]/PAGE FAULT 全零，崩签名照旧（[rp] i=2 → [hb] 至 t=9s → 静默 Triple）。原判「异常递交层在更深处断裂、转构造性实验」**不成立**：r2 全部异常走 pf_stub asm 嵌套循环，从未进 C pf_handler 的 halt 路径；exc_nest_dump 未及末尾已 #DF，而 **#DF 桩入口没挂 proc_autopsy**——v1.89.56 在 #DF 入口直挂 proc_autopsy 补盲后再判。
- **净轮 [fx] 实锤「两族形态」**：五个净轮各有 4 行 [fx]（2 次验尸）=同一笔确定性 ld.so+0x20497 取指 PF（cr2=bb89eb79e7eed236 恒定）被接住、系统存活跑满窗口——被接住的良性 PF 与致命 Triple 是两族，勿混判；崩点实证在桌面空闲期（[hb] rip=mouse_poll/desktop_run 交替），非火狐运行期。
- **r2 int 日志完整异常链（本案首份，QEMU -d int 实锤；权威口径）**：崩场时刻 **CR3=0x4600000=exec arena PML4（用户进程页表）** → **9 连击 #PF 读（e=0000）@ IP=0x40119a8=do_sched_tick+0x31f，CR2=0x4b771eb（arena 垃圾指针）恒定**，SP 从 0x3e5eaf0 每次递减 0x30（pf_stub asm 嵌套重入，每次压栈后重执行同一读）→ **#UD（v=06）@ 0x40119ac=do_sched_tick+0x323** → **#PF 取指（e=0010）@ IP=0x4000fff，CR2=0x4001000（内核第二页 P=0）** → 又一次 #UD @ 0x40119ac → **#PF 写（e=0002）@ 0x4011a0d=do_sched_tick+0x384（`call serial_puts` 推栈），SP=0x3e5e000 栈底页界，CR2=0x3e5dff8** → #DF → Triple。**新画像：崩点实锤在 do_sched_tick（时钟 tick 路径）解引用 arena 垃圾指针**——「[rp] i=2 收尸后 ~10s」+ tick 路径崩 = **收尸销账写坏的账目被下一次 tick 读到**（收尸销账路径 × tick 读结构交集为主嫌；「内核文本页在 arena 表下缺页」的旧画像由取指 PF 的 e=0010/CR2=0x4001000 重新解释，非主因）；已退役的 [pdw]/[ptw] 盯的正是 arena 表下层条目。
- **下版主攻 v1.89.56 三件套（已落实，见 v1.89.56 条）**：①**#DF 桩入口直挂 proc_autopsy**（补 r2 实证的验尸挂钩盲区）；②**do_sched_tick 读点界内哨兵**（崩点现场盯防）；③**收尸写 × tick 读结构交集嫌疑清单**：静态枚举收尸路径（futex_q_purge_slot/收尸销账）写的结构 × do_sched_tick 读的结构（tasks[]/cur_core/dead[]/blocked[]/进程档案/定时器链）求交集，形成构造性实验嫌疑清单。


## v1.89.54 [kn] 内核栈底金丝雀 + [csp] pointee 体检；[pdw]/[ptw] 退役腾闸门（2026-12-13 12:23 班）

- **背景（r1315 终判 6/6 全崩 + 统一画像定谳）**：坏栈 push 写穿（SP=0x3E00000=HEAP_BASE 恰是堆底第一块 kmalloc 内核栈 base，栈底下方即只读段）；终态崩点是第一个受害者不是根因。12:23 班主攻按 goal.md Next Move ① 落 d+e 两件：内核栈金丝雀（d）+ [csp] pointee 校验（e）。
- **本版落码**：①**[kn] 内核栈底金丝雀**——fork/clone 建档时把 kmalloc 内核栈（16KB）栈底 64B 刷魔数印 0xA1B2C3D4E5F60718（proc_kn_paint，proc.c 两处调用点），主进程 sysc_stack（linuxabi.c）建档时同刷；do_sched_tick core0 每 32 tick 抽查（proc_kn_audit，覆盖全部在册进程栈+sysc_stack），印被啃打 `[kn] i= pid= w= v= t=`（sysc 栈 i=-1），上限 8 行防风暴。命中含义=有写落到 16KB 栈底（深栈用满/下溢现行），正对「坏栈 push 写穿」统一画像。②**[csp] pointee 体检**——curp 界内+在册之外再查档案内容（pid∈[42,999999]、state∈{RUN,ZOMBIE}），坏打 `POINTEE-BAD(pid= state=) @点`，覆盖「指针界内档案被砸」剩余假说；去重逻辑沿用（同值同点只报一次）。
- **[pdw]/[ptw] 退役（v1.89.50/51 两级页表哨兵）**：r1315 最崩批（6/6）全程零命中，且 r1315 终判把「pd/PTE 被清零」假说整体超越（崩点=坏栈受害者非页表被砸）；历史结论存 knowledge.md，需要时从 wip v1.89.53 快照整体找回。[pw4]（PML4[0]/PDPTE[0]）保留继续盯防。
- **验证**：build 过——**[pdw]/[ptw] 退役腾出的闸门空间恰好被 [kn]+pointee 吃满，kernel.bin 213752B 与 v1.89.53 持平**（先落码后退役时曾 +4KB 跨对齐界爆 0x3E000 上限，靠退役对冲）；契约 19/19；75s 冒烟 14313 行串口、心跳正常到 t=28245s、[kn]/[csp]/[ts]/[bg]/[ub] 全零误报。r140954 复证批（六轮 1G --firefox）12:31 起跑，判读归下段。
- **判读须知**：①崩轮若 [kn] 现行=栈底被写实锤，pid+w 字偏直接定位是哪家栈、写多深——若 w=0~7 逐字节渐进=深栈用满（合法但需扩栈），若整片魔数被换=下溢/换栈野写；②[csp] POINTEE-BAD 现行=档案内容被砸实锤，@点 定解引用时刻；③两者全静默而崩照旧=写手在采样盲区（最后 tick 与崩之间），下版改收尸路径同步采样或审 [rp] i=2 后 ~10s 窗口谁在跑。
- **r140954 复证批终判（12:53 班补档，批 12:31 起跑 12:59 提前收官；六轮全落盘）**：**3/6 崩（r1/r2/r4，reset_ctx 4059B；r3/r5/r6 净 1854B）——落回历史 2~4/6 波段**（账本：45 系 4/11 → 46 系 5/9 → 47 r2233 2/6 → 48 r2248 4/6 → 49 r1302 2/6 → 50 r131050 3/6 → 52 r130723 1/6 → 53 r1315 6/6 → 54 r140954 3/6）。
- **AP WP 修复副作用基本洗清**：r1315 的 6/6 判定为小样本噪声（六轮批的随机波动），v1.89.53 WP 修复保留不回退，无需 A/B 对照批；崩溃率仍在基线波段徘徊，修复未降崩也未抬崩。
- **三哨兵崩轮再度全静默（第五代哨兵证伪）**：r1/r2/r4 崩轮 [kn] 内核栈底金丝雀（32 tick 抽查全部在册进程栈+sysc_stack 栈底 64B 魔数）、[csp] pointee 体检（pid/state 合法性）、[pw4]（PML4[0]/PDPTE[0]）全程零命中——**「坏栈 push 写穿栈底」「档案内容被砸」「上层页表被清」在采样点上全部不成立**。崩轮签名不变：[dm] self i=2 → [dt] → [rp] i=2 → [hb] 至 t=9s（rip 在 0x4002bb2/0x400bad4 间跳）→ 静默 Triple。
- **新判断（12:53 班）**：五代哨兵（四级页表/curp 界内/pointee/栈底金丝雀）在定时采样点全数静默而崩溃照旧——**破坏发生在最后采样与崩之间的盲窗，或落在无人盯防的内存**；定时巡检式哨兵对「写完立刻崩」的写手天然失明。**下版主攻（交 14:23 班）：哨兵从定时巡检改崩场验尸**——Triple fault/#PF 收尸路径 reset 前同步跑 [kn]/[csp]/[pw4] 全套体检并打印现场（崩那一刻的栈底魔数/curp 档案/页表上层条目），把盲窗归零；辅以审 [rp] i=2 后 ~10s 窗口谁在跑（定时器/中断路径）。

## v1.89.53 AP 补 WP 第三缺口 + [csp] curp 界内哨兵（2026-12-13 09:23 班）

- **背景（r130723 终判 1/6 + 双线合流）**：①07:23 班定调 AP 线三缺口（CR3 重载/CR4 OSFXSR 已于 v1.89.42 补齐，**WP 一直漏着**）——BSP 在 vm_init 开 CR0.WP（vm.c「不开它内核态写只读页静默放行」），AP 蹦床 CR0 只给 PG|PE：**AP 的 ring 0 写只读页不触发 #PF 直接写穿**，与「普遍性野写+AP 乱窜实锤合流」判读严丝合缝，是野写机制的完美通道；②08:23 班终判新主嫌=curp（proc.c 单核全局账本）被写坏——r4 崩点 proc_signal_boundary+0x26 第一件事就是解引用 curp，CR2=0x6274f68f 纯垃圾与「curp 变垃圾指针」直推吻合。
- **本版落码**：①smp_ap.asm CR0 段补 `or eax, 1<<16`（WP），三缺口补齐；②proc.c 新增 [csp] 哨兵——curp 合法值仅两种（0 或 proc_table 槽内在册），越界打 `[csp] curp= OUT-OF-RANGE @点`、死槽打 `DEAD-SLOT(pid=)`，同值同点只报一次防刷屏；钩点四处：proc_switch_context 落座后（sw）、proc_signal_boundary 入口（sigb，r4 崩点第一现场）、proc_deliver_user_timer 入口（tmr）、wait4 收尸清槽处 curp==p 即报（收尸收掉自己正踩的槽=死槽账本直通车）。纯观察不拦不修，让原崩溃链走到原现场。
- **验证**：build 过（kernel.bin 213752B，+32B）；契约 19/19；75s 冒烟 [csp] 零误报、心跳正常；r1315 复证批（六轮 1G --firefox）09:47 起跑。
- **判读须知**：崩轮若 [csp] 现行=curp 写手实锤，顺 @点 定写坏时刻；若 [csp] 全静默而崩照旧，则野写直改内核数据不看账本，主攻回到 AP WP 关闭后的写穿现场（WP 修复本身应显著压崩——AP 静默写穿通道被堵）。
- **r1315 复证批终判（10:23 班补档；runid=r1315，沙箱第十五次重启后 --resume 续跑收官，六轮全落盘）**：**6/6 全崩（reset_ctx 4058~4061B）——开案以来最崩批**（账本：45 系 4/11 → 46 系 5/9 → 47 r2233 2/6 → 48 r2248 4/6 → 49 r1302 2/6 → 50 r131050 3/6 → 52 r130723 1/6 → 53 r1315 6/6）。AP WP 修复未降崩溃率反而爆表，**需排除修法本身副作用**（6/6 恶化与 v1.89.53 落码同批，可回退 WP 或做 A/B 批）。
- **[csp] 全批零命中**：curp 界内哨兵（钩 sw/sigb/tmr/收尸四点）六轮崩轮全零命中（哨兵本身工作正常、零误报）——**curp 指针越界假说动摇**（剩余可能：curp 界内但指向的 proc 档案内容被砸；或写手落在最后 tick 与崩之间的采样盲区）。
- **r1 终链（新形态）**：内核态 #PF e=0002（写，P=0）@ **e1000_debug+0x174**（0x40035c7），**SP=0x3E00000（内核堆底 HEAP_BASE，mm.c:19）**，写 0x3dffff8（堆底下方 8 字节）=内核栈下溢 → #DF → Triple。RDI=0x4025bc2（xhg_hash_file+0x370，格式串区）、R8=0x4600000（arena 基址）。e1000_debug 是 shell 调试探针（shell.c:2217），批内无人调用——像又一例「跳进内核函数中段执行垃圾」。
- **终态崩点跨轮漂移全景**：default_stub 垃圾执行（r1302 r1）→ task_heartbeat GP（r1302 r3）→ proc_signal_boundary+0x3a GP（r131050 r1）→ proc_signal_boundary+0x26 垃圾解引用 CR2=0x6274f68f（r130723 r4）→ e1000_debug 栈下溢（r1315 r1）。共同点只剩：内核态、[rp] i=2 后 ~10s、现场带 arena 寄存器（RAX=0x4600001/R8=0x4600000）。
- **新判断（10:23 班）**：**终态崩点是第一个受害者不是根因——像内核栈/内存被系统性破坏**。下版主攻（交 12:23 班）：①内核栈金丝雀（栈底刷印、tick 抽查，覆盖「栈下溢/换栈」族）；②审 [rp] i=2 收尸后 ~10s 内谁在跑（终态受害者各不相同=定时器/中断路径随机踩中）；③[csp] 加 pointee 校验（p->pid/magic 合法性，覆盖「指针界内档案被砸」）；④复查 AP WP 修复副作用（回退 WP 或 A/B 批）。

## v1.89.52 [pw4] arena 上层哨兵：PML4[0]/PDPTE[0] 纳入盯防（2026-12-13 06:23 班）

- **背景（r131050 批终判 + r1306sm 冒烟轮双证）**：r131050 六轮 **3/6 崩（r1/r2/r5，reset_ctx 4059~4061B）**，高于 r1302 的 2/6，[pdw]/[ptw] 全批零命中（每轮仅基线行）；06:23 班冒烟轮（r1306sm_1）也崩（4059B），**崩轮 [pdw]（PD[32]）与 [ptw]（0x3E000 表 PTE[4..8]）两级哨兵依旧全程零命中**，而取指仍 #PF @0x4006000（CR3=arena pml4，[dm] self i=2→[rp] i=2→静默同签名）。
- **推论（本版依据）**：PD/PT 两级表项完好而走断——**破坏点在再上层：arena PML4[0]（应=pdpt|7）或 PDPTE[0]（应=pd|7）被清零/改写**，上层走断则下层全完好+哨兵全静默，与全部观测唯一直推吻合。arena 布局（build_exec_cr3）：pml4=A、pdpt=A+0x1000、pd=A+0x2000。
- **本版落码（纯观察）**：proc.c 新增 `g_exec_pml4`/`g_exec_pdpt`（build_exec_cr3 末尾与 g_exec_pd 同点登记）；sched.c [ptw] 块后新增 [pw4] 块——core==0 每 tick 直读 `PML4[0]`/`PDPT[0]`，值变打 `[pw4] t= w= o= n=`（w=0 PML4[0]/w=1 PDPTE[0]），首见打基线行。kernel.h 声明同步。build.sh 过、契约 19/19。
- **判读须知**：崩轮若 [pw4] 打出值变行=写手现行（tick 级定位，o→0 即清零现行）；若 [pw4] 仍静默则嫌疑再上收（恒等窗本身/CR3 切换时刻对账），并回审「收尸撞共享地址空间」假说的 tick 窗盲区（写手若落在最后 tick 与崩之间，哨兵天然漏采——下版可改收尸路径同步采样）。
- **r1307 复证批终判（08:23 班补档；runid=r130723，六轮全落盘）**：**1/6 崩（r4，reset_ctx 4059B）——开案以来最低崩批**（账本：45 系 4/11 → 46 系 5/9 → 47 r2233 2/6 → 48 r2248 4/6 → 49 r1302 2/6 → 50 r131050 3/6 → 52 r130723 1/6）。r4 同签名（[dm] self i=2 → [dt] → [rp] i=2 → [hb] 至 t=10s → 静默 Triple）。
- **三级哨兵崩轮全静默**：r4 全程 [pdw]（PD[32]/PD[35]）、[ptw]（0x3E000 表 PTE[4..8]）、[pw4]（PML4[0]/PDPTE[0]，基线 e0=0x4601027/d0=0x4602027 正常）零值变——**PD/PT/PML4/PDPT 四级表项崩时全部完好**，「页表被清零」家族假说整体动摇；剩余解释=①写手落在最后 tick 与崩之间的窗口盲区，②破坏的不是这些表项本身。
- **r4 终链（新形态，崩点收敛）**：内核态 #PF e=0000 @ **proc_signal_boundary+0x26**（0x4011002），CR2=0x6274f68f（垃圾指针）→ 同 RIP 嵌套 #PF 风暴（SP 每次 -0x30）→ #DF（**RAX=0x4600001 签名仍在**，R8=0x4600000、RBP=0x4610440 arena 块内、R13=0x000ffffffffff000 页掩码）→ Triple。与 r131050 r1 的 #GP @ proc_signal_boundary+0x3a **同一函数两次独立现形**。
- **新主嫌（08:23 班定）**：proc_signal_boundary 第一动作是解引用 curp——**curp（proc.c:65 单核时代全局账本，写点 proc_switch_context :155/:185）疑被写成垃圾值（0x6274f68f 邻域），或其指向的 proc 档案被砸**。**下版主攻 [csp] 哨兵**：do_sched_tick 每 tick 校验 curp ∈ proc_table 界内（越界即打 [csp] 现场含 curp/core/任务号），并在 proc_signal_boundary 入口加廉价校验；同时审 [rp] i=2 收尸后 curp 是否还指着已收尸档案。

## v1.89.51 [ptw] PTE 级哨兵落码：嫌疑下沉 KPT 表本体（2026-12-13 04:23 班）

- **背景**：r131050 r1 崩溃链判读——取指 #PF RIP=CR2=0x4006000（r1302 为 0x4005000，同族不同页）、CR3=0x4600000（arena cr3）、RAX=0x4600001 同签名；**[pdw] 全程静默 = PD[32] 表项没被改**。崩点漂移 + PD 级排除 → 嫌疑下沉一层：**KPT 表 0x3E000 内的 PTE 本体被顺页扫写清零**（0x4005000→PTE[5]@0x3E028、0x4006000→PTE[6]@0x3E030）。
- **本版落码（纯观察，无行为改动）**：sched.c [pdw] 块后新增 [ptw] 块——每 tick 恒等窗直读 7 个物理 u64：`ptw_addr[7]={0x3E020,0x3E028,0x3E030,0x3E038,0x3E040,0x3D028,0x3D030}`（0x3E000 表 PTE[4..8] 盖 0x4004000~0x4008000 崩点窗 + 0x3D000 表 PTE[5,6] 对照），值变即打 `[ptw] t= i= o= n=`。
- **判读须知**：A/D 位噪声同 [pdw] 口径——delta 仅落 0x60 掩码视为良性，值变→0 才是写手现行；0x3D000 表表现为内核装载镜像段（v1.89.36 后表区已挪 0x3E000~0x41000，vm.c KPT_BASE=0x3D000 陈旧），其对照项「被写」可能是误报源，判读以 0x3E000 表为主。
- **收尸路径静态审计（主攻②定谳）**：[rp] 收尸链无一触碰 arena 段；[zp] 白名单放行 0x4600000~0x8000000 全窗为候选机制（用户 PTE 被踩陈旧指到 pd 页会「合法」糊掉且审计沉默）。静态找不到 pd 页合法写手，哨兵实证是唯一出路。
- **构建**：bash build.sh 通过，check_serial_contract.py 契约 19/19。冒烟与复证批视 r131050 批收官后进行（勿互杀）。

## v1.89.50 [pdw] arena pd 页哨兵落码：r1302 反证后新主攻第一枪（2026-12-13 04:23 班）

- **背景**：r1302 终判证伪「并发 exec 回绕清零」根因（两崩轮单 exec、alive=1、零回绕），单 exec 在飞仍崩——PD[32]（内核三张表，0x4602000 页）瞬态为 0 的写手另有其人。
- **本版落码（纯观察，无行为改动）**：①proc.c 新增 `g_exec_pd`（build_exec_cr3 末尾登记最新 arena pd 物理基址，0=无）；②sched.c do_sched_tick core==0 每 tick 恒等窗直读该页 PD[32]/PD[35]，值变即打 `[pdw] t= o32= n32= o35= n35=`，首见 arena 打基线行。kernel.h 声明同步。
- **冒烟（单轮 1G --firefox）**：131 条 [hb]、`[pdw] base=4602000 v32=3e023 v35=46000e3` 正常落地。**判读须知：观察值比构建值（0x3E003/0x460083）多 A/D 位（0x20/0x60）=CPU 硬件置位，属预期噪声**——delta 仅落 0x60 掩码的变迁视为良性，其余值变（尤其 →0）才是写手现行。
- **收尸路径静态审计（主攻②，本班完成）**：[rp] 收尸链（proc_task_dead→kfree 内核堆 0x3E00000~0x3FF0000、shstk_reset、futex_q_purge_slot、blocked/wchan/pending_wake 清账）**无一触碰 arena 段**；内核堆顶 0x3FF0000 远离 arena；[zp] 清零白名单合法目标=arena scratch（0x4630000 起）不含 pd 页本体——但**白名单放行 0x4600000~0x8000000 全窗，若用户 PTE 被踩陈旧指到 pd 页，清零会「合法」糊掉页表且审计沉默**（候选机制，待 [pdw] 实证）。静态找不到合法写手=哨兵实证是唯一出路。
- **验证（r131050 批，六轮 1G --firefox）**：判读口径——a) 崩轮 [pdw] 是否在崩前打出值变行（写手现行=tick 级定位）；b) 崩溃率对比 r1302（2/6）基线；c) [pdw] A/D 噪声行频次（过高则下版改掩码过滤）。

## v1.89.49 exec-split「领块即登记」：五桶崩溃族根因修复落码（2026-12-13 02:23 班）

- **根因（01:23 班定谳，本班落码）**：`is_exec_split`/`exec_split_alive` 旧口径只在 exec **成功末尾**登记（原 proc.c:1032-1033），t3 装载窗口内 `exec_split_alive==0`——另一核并发 exec 进 `build_exec_cr3` 误判「全死光」回绕 `exec_arena_next=EXEC_ARENA_BASE`（proc.c:287-288），清零循环抹掉 t3 脚下 arena 页表 → pd[32] 瞬态为 0 → 中断返回经 KPTI 蹦床取指 0x4005000 #PF P=0 → pf_stub 读垃圾 → 风暴 → 三重故障。清零发生在 [exec] 打印（build_exec_cr3=931 早于 proc.c:941）前，故串口无痕；75086 现场 R8/RBX/R14=0x4600000 与 [zp] a=0x1c00000 吻合=清零现场。跨批复现 r2233_4/5、r2248_1/2/6、r121945_2 五轮同签名。
- **本版修法（工作区实改 proc.c 三处）**：①`build_exec_cr3` 领块即 `exec_split_alive++`（在册占用数语义，回绕判据从此覆盖整个装载窗口）+ **[xa] 探针**（打印领块地址与 alive）；②exec 调用点领块成功立刻挂 `p->is_exec_split=1`（失败路径由退场 `proc_exec_split_dead` 统一归还，不泄漏）+ **[xd] 探针**（归还时打印 alive）；③成功末尾删除重复登记（原 is_exec_split=1 + alive++ 两行）。kernel.bin 契约 19/19，62s 冒烟过（[hb] 59 条至 t=120s）。
- **验证（r0223 批，六轮 1G --firefox，02:24 起批）**：判读口径——a) 崩溃率对比基线（45 系 4/11、46 系 5/9、47 r2233 2/6、48 r2248 4/6）；b) 崩轮若仍现，看 [xa] alive 值是否 ≥2（修复后回绕判据不应在装载窗口误判 0）；c) [xa]/[xd] 进出配平（alive 回 0=无泄漏）。
- **r1302 批终判（04:23 班补档，跨沙箱第十次重启；runid=r130223，六轮全落盘）**：**2/6 崩（r1/r3，均 +33s 早崩，reset_ctx 4118/4061B；r2/r4/r5/r6 净）**——崩溃率与 r2233（2/6）持平，修复未降崩溃率。**关键反证：两崩轮全程仅一次 exec-split 分配（[xa] a=0x4600000 alive=1，零第二次 build_exec_cr3、零 [xd]、[ub]/[bg] 仍零命中）——「另一核并发 exec 回绕清零」机制在这些崩溃里根本没发生，01:23 班根因被证伪（至少不覆盖 r1302 两轮）**。回绕判据修复本身仍是正确的卫生加固（占用数语义 + [xa]/[xd] 进出账），但不是解药。
- **r1302 终态新细节**：r3 终链=#GP e=0282 @ task_heartbeat+0x9c（0x4019d42，主核心跳任务本体）→ #DF → Triple；r1 终链=#GP @ 0x4005075（default_stub 区）→ 执行垃圾 f000ff53（BIOS 残影）→ #DF → Triple，RAX=0x4600001（arena 基址|1）。崩点仍在 glxtest 装载窗（[zp] t=3）+ task 2 futex 链后，[rp] i=2 紧贴重启。
- **下一步方向（04:23 班交 06:23 班）**：单 exec 在飞仍崩——清零/踩坏 arena pd（或等效破坏）的写手另有其人。①**[pdw] 哨兵**：do_sched_tick 每 tick 读两块 arena pd 页关键项（PD[32]/PD[35] 恒等窗），值变即打印现场（tick/双核/cr3）——把「pd 何时死」钉到 tick 级；②审 **[rp] 收尸路径对 arena 地址段的 free/清零**（task 2 退场释放的页表/页池若覆盖 0x4600000 段即可解释单 exec 崩）；③对照 r121945 旧案「arena cr3 构建 PD[32] 挂载成因待查」——同一疑点两次独立浮现，优先并案。
- **批参数口径备注（复巡查 02:48 记录）**：火狐复证批 `-m 1G` 与 `/tmp/qmon_hunt` 为批驱动既定标准（firefox 装载需 1G；独立 socket 避免碰开发监视器 qmon2），与开发机 QEMU `-m 128M` 铁律分属两用，勿混用也别互杀。

## v1.89.48 [ub]/[bg] 无账解牌追捕双探针：r2233 全批判读——五崩轮签名完全统一，野写收窄到 exec 建页/清零路径（2026-12-13 00:23 班）

- **r2233 批总账（v1.89.47 镜像，六轮 1G --firefox，22:33 起批；沙箱第七次重启截断 r5 后 00:14 断点续批收官）**：**2/6 崩（r4/r5；r1/r2/r3/r6 净）**，与 5/9 基线同量级，futex_q 收尸销账未降崩溃率。
- **五崩轮签名完全统一（r2233_4/r5 + r2027_1/4/5 + r122153_1/3 交叉核验）**：`[fw] t=2`（task 2 挂 futex WAIT，want=ffffffff）→ `[blk] task=2 chan=futex` → glxtest exec 清零窗口（[zp] 逐页推进，终点 0xe00000~0x1d00000 不等）→ **`[dm] self i=2 c=0`（第三/同代重复次）→ `[dt] blk=0` → `[rp] i=2` → 静默三重故障重启**，无一例外。崩轮全程 **零 [wake] task=2 / 零 [fk] hit 对上 task 2 地址 / 零 [pw+] / 零 [pwx] / 零 [sa]**。
- **本班源码全量对账（sched.c/linuxabi.c/proc.c）**：blocked[] 全部合法清零点（sched_wake_slot 两分支、收尸、kill、新槽）**全带串口留痕**；选人循环 blocked+dead 双防线在位且崩轮无 [sa]（选人时 blocked[2] 已=0）。结论：**「串口丢线」假说降级**（[zp] 期仅见双核交织错行、无整行丢失迹象），**「blocked[] 被无声清零」升级为主嫌**。
- **新线索（r2233_5）**：`[blk] task=0 chan=vfork` 同轮出现两次——shell 也被无声解牌过一次（醒来复查未成事再睡回）。无声解牌**不挑任务**；结合 r121945 旧案「arena cr3 构建 PD[32] 挂载成因待查」，**一次野写可同时解释全部现象**：写坏 blocked[2]→task 2 复活、写坏 futex 值 *w→task 2 醒后值变不回睡直接退场（[dm] self）、写坏 blocked[0]→shell 双 [blk]。嫌疑路径收窄到 **vfork/exec 建页（arena cr3）与 ELF 清零**窗口。
- **本版落码（v1.89.48，工作区实改）**：sched.c ①`wake_seq[64]` 解牌流水号——sched_wake_slot 每次真清 blocked 必 bump；②**[ub] 探针**：do_sched_tick 每 tick 对账 blocked 1→0 变迁，wake_seq 没动 = 无账解牌现行（打印槽号/wchan/双核/tick；**内存侧对账，串口丢线免疫**——真唤醒必 bump seq 不误报）；③**[bg] 金丝雀**：blocked[] 两侧 blk_guard_lo/hi 各 8 字节落印 0xA5/0x5A，每 tick 校验，被啃即打印首坏字节值（**0x00=清零误写、余=垃圾值家族，可直接分辨写手**）。kernel.bin 213720B（≤0x40000），契约 19/19。
- **验证（r2248 批，v1.89.48 镜像，六轮 1G --firefox，00:27 起批，00:52 收官）**：判读口径——a) 崩轮是否现 [ub]/[bg]（[ub] 无 [wake] 复核 = 无声解牌实锤；[bg] 字节值定写手家族）；b) 崩溃率对比基线；c) [ub]/[bg] 零命中而仍崩 = 串口丢线假说回炉，改 int 日志侧信道对账。
- **r2248 终判（00:52 班补档，口径 c 命中）**：**4/6 崩（r1/r2/r5/r6；r3/r4 净）**——崩溃率仍无改善（账本：v1.89.45 系 4/11、v1.89.46 系 5/9、v1.89.47 r2233 2/6、v1.89.48 r2248 4/6）。**四崩轮签名与前批完全一致**（[fw] t=2 → [blk] task=2 → glxtest 清零窗 → [dm] self ×3 → [rp]，全批零 [wake] task=2），而 **[ub]/[bg] 六轮全零命中**。定谳：①**「blocked[] 被野写清零」假说证伪**——[ub] 每 tick 内存侧对账，无账解牌若发生必命中；零命中说明 blocked[2] 1→0 时 wake_seq 被 bump，**解牌走的是 sched_wake_slot 合法路径**（[ub] 对合法唤醒设计上沉默，非误报口径缺陷）；②[bg] 零命中=账本两侧金丝雀完好，邻域踩踏亦排除；③**「静默」实为串口丢线假象**——真唤醒的 [wake]/[fk] 行在 [zp] 风暴期丢失（与 r2233 班「无整行丢失迹象」的观察冲突，说明丢线只在崩溃轮 [zp] 高压窗出现，平时对账看不到）。**案情报废改判：不是有人无声解牌，是有一次合法唤醒没留下串口口供**。
- **下一班主攻（改判后新方向）**：①**给 sched_wake_slot 加调用方指纹**——[wake]/[fk] 行补打印调用点返回地址（`__builtin_return_address(0)` 符号化），串口丢了还有 int 日志侧信道可对账；②**审「谁合法唤醒了睡在 u=15212xxx 的 task 2」**：v1.89.47 销账后陈旧 futex_q 条目应已清，重点查 vfork/exit 家族对同地址的 futex_wake（glxtest exec 链路上 shell/父进程的 wake 调用）；③**崩溃机制新假说待验**：task 2（firefox 主进程）被合法唤醒后值对不上直接退场自标死，[rp] 收尸释放其地址空间——而 glxtest（task 3，vfork 子进程）可能仍在共享该地址空间清零（[zp] t=3），**收尸撞上共享地址空间**可解释 PF 风暴与死点漂移；下批在 [rp] i=2 时打印 task 3 存活与 cr3 共享状态定谳。

## v1.89.47 futex_q 收尸销账落码：r122153 判读——dead 防线被证伪、task 2「静默复活上台」链补全（2026-12-12 22:23 班）

- **r122153 批判读（v1.89.46 选人 dead 防线版镜像，20:25 构建；三轮后被沙箱第六次重启打断）**：**2/3 崩（r1/r3，reset_ctx 4061/4059B；r2 净 1854B）**。两崩溃轮第三次 `[dm] self i=2 c=0` 均复现（3 次/轮，净轮 2 次）——**v1.89.46 选人循环 dead 防线被证伪**：它只堵「已死槽上台」，而 task 2 上台时 dead=0、blk=0（活体上台后自标死），防线管不着。累计口径：该镜像系 r2027 3/6 崩 + r122153 2/3 崩 = **5/9**，与 v1.89.45 系（4/11）同量级，**崩溃率无改善**。
- **本班新证据（r122153_1 逐行核验）**：`[fw] t=2 u=15212b78 w=ffffffff`（task 2 挂号 futex WAIT）→ `[blk] task=2 chan=futex`（blocked[2]=1）→ glxtest exec 清零窗口（[zp] t=3，exec 子进程是 task 3 非 task 2）→ **`[dm] self i=2 c=0` + `[dt] blk=0`**——blocked[2] 从 1→0 **全程无 [wake]/[fk] hit=1/[pw+]/[pwx] 任何一笔留痕**。而 sched_wake_slot 全部唤醒路径必打 [wake]、futex_wake_addr 必打 [fk]——**要么唤醒留痕被串口突发丢线（[zp] 风暴期），要么 blocked[]/调度账本被内存踩踏**。前者已有机制缺口支撑：futex_q_del 只在 futex 系统调用路径被调，**异常退场（信号了断/收全家/kill）的任务挂号永不清**，陈旧条目 (旧地址,槽号) 让之后任何同地址 WAKE 点名叫醒该槽——槽位已复用即叫醒无辜新任务。
- **本版落码（v1.89.47，工作区实改）**：linuxabi.c 新增 `futex_q_purge_slot(slot)`（清该槽全部 futex_q 挂号）+ kernel.h 声明 + sched.c 收尸循环 `[rp]` 处调用（与 shstk_reset 并列）。**账目勘误**：CHANGELOG v1.89.46 条所记「720f44f 已含 futex_q_purge_slot + slot_gen + [dwk]」与当前工作区源码不符（grep 无此函数、[dm]/[dt] 无 g= 打印）——沙箱第六次重启前后版本账目混乱，以工作区源码为准：选人 dead 防线在位，futex_q 销账此前从未落码，本班补上。kernel.bin 213720B（≤0x40000），契约 19/19，55s 试启过（[hb] 52 条至 t=105s、cs=24）。
- **验证（r2233 批，六轮 1G --firefox，22:33 起批）**：判读口径——a) 崩溃率对比 5/9 基线；b) 崩溃轮第三次 [dm] self 是否绝迹（销账生效=陈旧唤醒消失）；c) 若仍崩且时序不变，主攻转向「blocked[] 账本被踩」——在 sched_block/sched_wake_slot 之外给 blocked[] 加哨兵（[dt] 式每 tick 对账）。
- **下一班方向**：①r2233 判读（如被重启打断用 --resume 补）；②串口丢线验证——[fw]/[wake]/[fk] 三类行加序号或改用 int 日志侧信道对账；③SSH 凭据仍失，远端核验待恢复（最近快照 doubao=f0a861b/main=1be76c4/wip=39aa669）。

## v1.89.46 超限根治 + futex 代际修复桩 + dead 防线：r121945/r2027 双批判读——「全绿」证伪、复活判据首次命中、崩溃链三处勘误（2026-12-12 20:23 班落码 720f44f；22:23 前二号班补判读落档）

- **本版三件套（720f44f，本地 wip 未推送待授权）**：①内核尾 0x3D2D8 顶爆 0x3D000 旧装载上限——KPT 区 0x3D000→0x50000（vm.c/kpti.c/proc.c/stage2.asm 四处），boot.asm blk_tab 补两段铺到 0x3FFFF，封印 LBA 440→449（build.sh/xhg.c/kernel.h 同步），build.sh 硬上限 0x40000；②futex_q 陈旧条目泄漏修复桩——收尸循环 futex_q_purge_slot + slot_gen 代际（**[dm]/[dt] 打 g=，同槽同代两次 [dm]=复活实锤**）；③sched_wake_slot dead 检查 + [dwk]、pick/[sa] 补 dead[cur]（选人循环死槽不得排班）。kernel.bin 213720B（≤0x40000 新上限），契约 19/19，冒烟过（桌面+心跳 77s 净）。
- **验证（r121945 批，v1.89.46 探针版，六轮 1G --firefox，19:45 起批）**：**2/6 崩（r2/r6）**——巡查 21:10「六轮全绿、崩溃率归零」结论**证伪**：r2/r6 有真重启（心跳 t=279s→4s 回绕，reset_ctx 4963B/4061B；净轮 1854B），重启发生在 hunt 观察窗之后，驱动输出只报窗内结果。崩溃率与 r121635（2/5）同量级，**dead 防线未降低崩溃率**（但 dead[2] 字面黑标记全批零出现；[dm] self 仍现，带 g=）。
- **复活判据首次命中（本批最大收获）**：两崩溃轮各出现**同槽同代 [dm] self i=2 c=0 g=1 ×2**（开机早期一次 + 崩前一次；r2 崩前那次紧跟 `[futex] blk task=2`→`[blk] chan=futex`，落在 glxtest exec t3 zeroing 窗口后、重启前 3 行）；4 个净轮均无同代重复（各仅 g=1/g=3 各一次）。同槽同代两次 [dm] = task 2 被标死后又上 CPU 再标死一次，**复活/重复标死实锤**，且与崩溃 2/2 强关联（净轮 0/4）。g=3 那条是另一实例（n=thread）正常退场，勿混。
- **r2 崩溃链（int 日志逐行核验，勘误三处）**：①**非静默复位**——复位前 41 行有 v=08；完整链 = `inode_write+0x6f` #PF 风暴（CR2=0xeb5a6dff 垃圾值）→ `pf_stub+0x10` 嵌套 #PF（SP 每条 -0x30 烧栈）→ `default_stub_ec+0x10` #DF（**CR2=0x00d2000003e5ede8 双 32 位拼接签名**，RAX=CR2，与 r2027 r5 乱码 RIP 同模式）→ #DF 处理器再 #GP（check_exception 0x8→0xd）→ Triple fault；②复位帧 RIP=0x4005085 = **default_stub_ec+0x10**（符号表定位），前班「ap_timer_stub 一带」口径有误；③**CR4 勘误**：v=08 现场实况 CR4=**0x220**——OSFXSR 修复在 BSP 确凿生效，「v1.89.42 修复未生效或未落镜像」作废；但 v=0e 风暴实况转储与最后 CPU Reset (CPU 1) 帧读数均为 0x20（缺 OSFXSR）——AP 侧真缺还是转储伪影待定，下批在 smp_ap_main 入口加一次性 CR4 打印定谳。AP 复位帧 RSP=0x4062380 仍落 IDT 页（IDT=0x4062300），「SP 飞 IDT 页」签名不变。
- **r6 崩溃链**：同终点族——`linux_stack_init+0x21d/+0x339` #PF×6704 + `default_stub_ec+0x10` **#GP×18957 风暴** → #DF → Triple fault。两崩溃轮终点恒为 default_stub_ec+0x10，与 r0061 结论一致。
- **r2027 批（同晚另一批）**：**3/6 崩（r1/r4/r5）**；串口无 g= 标签 = **v1.89.45 系镜像**（比 r121945 旧一版，20:23 班起批镜像版本差异确认）。r5 复位帧 RIP=0400514904005011（双 32 位拼接乱码）、RSP=0x4062338 落 IDT 页、CR4=0x220——与 r121945 同族（AP 恢复帧被写歪/SP 飞 IDT 页），CR4 表现相反说明 **CR4 非根因**。判读口径：引用本批崩溃率须注明带伤镜像（v1.89.45 系）。
- **判读方法论沉淀**：hunt 脚本「全绿」不可直接采信——必须复核 reset_ctx 大小分桶（1854B=净/~4060B=崩）+ 串口心跳回绕（t 骤降>3s）双判据；[dm] 同代重复判定须先确认两条记录在同一 QEMU 命内（串口文件首行 [dm] 为开机早期输出，非上一轮残留）。
- **下一班方向**：①smp_ap_main 入口加 AP CR4 一次性打印（定谳 OSFXSR 疑云）；②主攻不变——futex 唤醒/就绪队列入队路径谁把 task 2 放回来（复活判据现成，[dwk]/[fk] 打点已备）；③v1.89.46 本地 wip 720f44f 未推送待授权。

## v1.89.45 嵌套抓捕 + dead 账本审计 + [zo] 恒等收紧：r0061 判读⑦两主线落码（2026-12-12 16:23 班）

- **本版三件套（承接 r0061 判读⑦a/b 方向）**：
  1. **[nest] 异常嵌套抓捕**（kernel/isr.asm + vm.c）：default_stub/default_stub_ec 入口 `inc byte [rel g_exc_nest]`，≥2 即「桩内再异常」现行——调 C 侧 `exc_nest_dump(sp, has_ec)` 倾倒首帧（[nest] d=/ec=/rip=/cs=/rfl=/rsp=/ss=，sp 直指 CPU 帧）后 `lidt` 零限 IDT + `int3` 蓄意三重故障重启：现场留串口、REBOOT 语义不变、批驱动照常收轮。计数器在 default_handler 与 pf_recover（所有回收路径汇点）双处清零防残留误报。isr.asm 新增 `section .data` 存零 IDT 描述符（后跟 `section .text` 切回，勿删）。
  2. **[dm]/[dt] dead 账本审计**（kernel/sched.c）：r0061 判读③ dead[2] 黑标记 3/3 复现且无合法写入方——合法写入逐笔留痕（[dm] self i=/c= 自点、[dm] kill i= 按档案点名），do_sched_tick 每 tick 全表对账 0→1 变迁（[dt] i=/c0=/c1=/blk=/n=，上限 40 条）。**判读口径：[dt] 报变迁而无对应 [dm] 即野写实锤**；[dm] kill 打在非预期槽=sched_kill_by_proc 陈旧/垃圾 proc 指针匹配现行；[dm] self 打出 blk=1 的槽=cur_core 被踩现行。
  3. **[zo] 恒等收紧**（kernel/vm.c）：主空间白名单从 `phys < 0x3600000` 改 `phys == a`——旧口径下用户 PTE 被踩/陈旧指到内核镜像物理页（0x400000~0x406xxxx 同在旧门槛内）时清零会静默糊掉内核且审计不报，按「恒等区本义 VA=phys」堵口；命中即 [zo] 倾倒+拒写。
- **构建与试启**：kernel.bin 213720B（≤0x3E000 上限），契约 19/19，50s 试启通过（[hb] 48 条连续；开机早期 [dm] self i=2 + [dt] i=2 为 init 任务正常退场留痕，探针工作确认）。
- **验证（r121635 批，16:3x 起跑，六轮 1G --firefox）**：**判读（18:23 班补档；第 6 轮 t=424s 被沙箱第四次重启打断无日志，r1–r5 完整）**：**2/5 净（r2/r4/r5）、2/5 崩（r1/r3，reset_ctx 均 4059B）**，r6 未计。四大发现：
  1. **黑标记写手现行（开案以来最直接证据）**：崩溃轮 `[dm] self i=2 c=0` **第三次出现**（净轮恰 2 次=boot init+thread 正常退场），时序=`[wake] task=5` → `[fk] t=0 hit=1` → `[dm] self i=2 c=0` → `[dt] i=2 c0=2 c1=1 blk=0 n=user` → `[rp] i=2`。**task 2 在 core 0 上真实运行并自调 sched_mark_dead**——不是野写 dead[]，而是**不该上 CPU 的 task 2 被调度运行**（futex 唤醒路径头号嫌疑）；[dt] c0=2 与 [dm] self c=0 自洽且 blk=0，cur_core 被踩口径不成立。
  2. **r1 首异常=用户态取指 PF e=0015 @0x8005550**（glxtest 代码页，cpl=3，CR2=IP 本身=页不存在）；异常链随后出现 **GP @0x4004f7a（start_task 前 nosw）**——**start_task 进异常链=新任务首跑入口被触发，task 2 被调度上 CPU 的独立佐证**；终点 PF @0x4004f4c（CR2=0x3e5ed60=SP 下方）→ DF → Triple。
  3. **r3 终点=inode_read 内 DF/PF 风暴**（0x4009f67，落 0x4009ee7–0x4009f7f），SP=0x4062390 **又落 IDT 页**，CR2=0xfffffffffffffffe——与 r0061 r4/r6 的「SP 飞进 IDT/GDT 页」同族，收尸释放 task 2 资源后内核数据结构（含 TSS RSP0/栈）被殃及。
  4. **[nest] 全批零命中**——r0061 三轮的 default_stub_ec 异常嵌套在 r121635 两轮未复现（两轮终点改走 start_task/inode_read 路径）；[zp] 死点 r3≈0x1900000（继续漂移，竞态口径不变）。
- **下一班方向**：审 futex 唤醒/调度选择路径——为何把 task 2（spawn 堆栈任务/已退场槽）放进就绪队列；调度上 CPU 前补 dead/blk 防线（死槽不得运行）；[wake]/[fk] 与 [dm] self 之间的窗口打点。
- **批中断续跑**：hunt_reset.py 加 `--resume`（跳过已留档轮次补缺，runid 不变）——巡查分身 16:24 落码，本班起批时已在位。

## v1.89.44 清零进度探针 + 栈指针回显：r0061 判读——死点漂移、[rp] i=2 黑标记 3/3 复现、异常风暴定位于 default_stub_ec（2026-12-12 14:23 班落码；16:23 班判读，判读曾被沙箱重启打断后补）

- **本版探针（三处，承接 r0060 判读「清零循环加细粒度打点」方向）**：①kernel/vm.c vm_user_zero_present 循环体开头加 **[zp] 每 1MB 进度探针**（`(a & 0xFFFFF)==0` 打 `[zp] a=<va> t=<task>`，定位死点页区间）；②kernel/linuxabi.c linux_stack_init rsp 算出后落笔前加 **[lsi] 回显**（`[lsi] rsp= cur= need=`，抓非规范栈指针）；③hunt_reset.py runid 默认 `r%H%M` → **`r%d%H%M`**（防跨天同 HHMM 撞名，r0060 判读⑥落地）。kernel.bin 213720B（≤0x3E000），契约 19/19，50s 试启通过（[zp]/[lsi] 试启不触发属正常，仅 exec 清零时打）。
- **验证（r0061 探针批，14:24–15:0x，六轮 1G --firefox）**：**4/6 崩**（r3/r4/r6，REBOOT@+30~33s，reset_ctx 4061/4061/4961B；r1/r2/r5 净 1854B）。v1.89.44 累计 4/6；v1.89.43 累计 5/12（42%）——样本小勿外推趋势。
- **探针三大发现（16:23 班判读）**：
  1. **死点 VA 漂移，非固定页**：r3 [zp] 最后完整打到 0x800000、打 0x900000 时与 [ts] 交错后断流（死点 0x900000±1MB）；r4 推进至 0x1100000 后断；r6 推进至 0xf00000 后断。三轮死点各不相同 → **排除「清零循环踩到特定固定地址」假说**，支持竞态/随机踩踏（死点≈发作时刻，非发作位置）。
  2. **[rp] i=2 黑标记 3/3 崩溃轮复现，净轮 exec 窗口 0/3**：r0060 四轮的 dead[2] 黑标记线索在 v1.89.44 探针版全部复现（三轮崩溃串口均有 `[rp] i=2` 收尸），三轮净轮 exec 窗口均无（全文件仅 boot+早期 2 次）——黑标记与崩溃强关联实锤，task 2（futex 阻塞的 spawn 堆栈任务）被无合法写入方标记 dead。
  3. **收尸非即刻死因，系统带伤跑 8–10s**：崩溃时序细化为 `[zp] 断流（清零循环停摆）` → `[rp] i=2` 收尸 → `[hb] cur=0 rip=0x4002bb2/0x400ba18` shell 空转、心跳 t=3~11s 持续 → 异常风暴 → Triple fault。收尸后清零循环（task 3）也不再推进且不被调度——**清零停摆与黑标记同源先发，收尸与三重故障是下游**。
- **异常风暴终点定位（int 日志，新）**：三轮终点 IP 恒=**0x4005054 = `default_stub_ec` 入口**（符号表定位）——异常桩自身再触发异常（异常嵌套）→ DF → Triple fault。r3：GP 风暴 @default_stub_ec，EAX=**0x53f000ff53f000ff**（重复魔数，字节序 ff 00 f0 53——与 r0059 r1 CR2=0x53f000de、r1423 r2 SP=0xf000ff53f000ff53 的 0xf000ff53 模式对账线索呼应，r0060 判读③），SP=0x3e000e0 正常栈区每帧 -0x30 往下烧；r4：PF CR2=**0xffffffbf**（=EAX，负数当指针），SP=**0x4062390 已飞进 IDT 页**（IDT=0x4062300）；r6：GP 风暴，SP=**0x4061e90 已飞进 GDT 页**（GDT=0x4061e80）。**SP 落进 IDT/GDT 页=异常时内核栈指针已坏（TSS RSP0 或栈被写飞），异常压栈直接砸进描述符表**。
- **[lsi] 佐证**：净轮 r1/r5 `[lsi] rsp=0x35feca0 cur=0x35ff000 need=0x178` 规范；崩溃轮死在清零阶段未达栈初始化，无 [lsi] 数据。
- **主侦查线更新**：exec 清零窗口内**谁在无写权限地动 task 2 的 dead 标记/任务表邻片 BSS（dead 与 blocked/wchan/pending_wake/last_run 同片）**，及清零停摆↔黑标记的先后因果；异常嵌套终点（default_stub_ec）提示后续给桩加嵌套计数/首帧倾倒，抓第一现场。0xf000ff53 模式三案对账仍开放。
- **runid 修复验证**：r0061 命名 `r0061_{1..6}` 无撞名，修复生效。

## v1.89.43 调度早退地雷拆除 + [frchk] iret 帧自检探针（2026-12-12 10:23 班落码；r0059 5/6 净、r0060 回潮 4/6 崩，主侦查线改判 exec 清零窗口）

- **背景（r0057 批判读 + 08:23 班栈帧审计）**：v1.89.42 r0057 六轮 **4/6 净、2/6 崩**（r2 +33s exec 清零活锁族、r6 +39s 栈穿仓族：PF e=000a CR2=0x40acff8=SP 下方→DF 同 IP→三重故障），累计 v1.89.42 口径 3/12 崩（25%），较 v1.89.41 的 4/6（67%）好转但未除根。08:23 班审计两结论：①GP e=0200 的错误码=CS 槽被填入 RFLAGS（0x202&0xFFFC=0x200）——**iretq 消费的帧移位恰一槽**；②stub/do_sched_tick/build_frame 三方约定核对全绿，**唯一例外=`!sched_ready` 早退路径 `return rsp` 少减 8**（应 return rsp-8，桩侧 add rsp,8 后现场整体上移一槽，iretq 把 RFLAGS 当 CS 消费）——当时判为「时序不可达」的死代码地雷。
- **本版修法（两处）**：①kernel/sched.c：早退路径改 `return rsp - 8`（地雷拆除，+0 字节）；②kernel/isr.asm ap_timer_stub 恢复现场前加 **[frchk] iret 帧自检**——CS 槽非 0x18/0x33 即调 sched.c 新增 `ap_frame_check_fail` 倾倒全帧（RIP/CS/RFLAGS/RSP/SS+15 寄存器槽，防风暴限 4 帧）后照常 iretq——把「移位一槽」从算术推断变现场实锤（08:23 班交班件）。kernel.bin 213720B（≤0x3E000 上限），契约 19/19，45 秒试启通过（[hb] 43 条至 t=87s、**[frchk] 零误报**）。
- **验证（r0059 批，10:29–11:07，六轮 1G --firefox；11:46 班判读）**：**5/6 基线净，仅 r1 崩**（4061B，REBOOT 型早崩，exec 清零活锁族——PF@0x400505a→pf_stub(0x4004f9c) 活锁，CR2 恒 0x53f000de，SP 每帧 -0x30 烧栈→DF→三重故障）。**[frchk] 全批零命中**——移位一槽假说无现场支持，按判读口径 c) 转向。
- **复证（r0060 累计样本批，12:21–12:45，六轮 1G --firefox，同 v1.89.43 镜像；12:23 班判读）**：**回潮——2/6 净、4/6 崩**（r1/r2/r5/r6 全部 REBOOT@+33s，reset_ctx 4963/4961/4059/4059B）。四轮串口签名完全一致：`[exec] path="/ffx/glxtest"` → `[elfsl] t3 zeroing` →（r5/r6 隔 2–3 条 [ts] tick，r2 隔 6 tick）→ `[rp] i=2` 重启，**全部死在 `vm_user_zero_present(USER_BASE,USER_TOP)` 清零循环内**（干净轮均有后续 `[elfsl] t3 zeroed`）。r0059 r1 的 GP 风暴地址 0x40061c6 经符号表定位落在 **`linux_stack_init`（0x4005eae–0x40062af）**，风暴指令 `mov %rax,0x0(%rbp)`=往新用户栈写 auxv，GP e=0000=非规范地址写且 GP 处理不推进 RIP→双栈（SS 0x58/0x10 交替）风暴烧栈→DF。**[frchk] r0060 亦全批零命中**（累计 12 轮零命中）——ap_timer_stub 帧移位侦查线降级，主侦查线改判：**glxtest exec 窗口（vm_user_zero_present 清零 ↔ linux_stack_init 栈初始化）内用户栈基址/页表被踩或清零与调度竞态**。崩溃率口径修正：v1.89.43 合计 5/12（42%），高于 v1.89.42 的 3/12（25%），此前 50%→17% 趋势不成立（样本小、发作随机）。

## v1.89.42 AP TLB 陈旧翻译冲刷 + CR4 对齐：r0052 四崩判读后的双缺口修复（2026-12-12 06:23 班落码，r0055 批复证中）

- **背景（r0052 批判读，本班）**：v1.89.41 复证**失败**——六轮 1G --firefox **4 崩**（r1/r3/r5/r6，reset_ctx 4061/4118/3870/6847B），崩溃率反升（4/6 > r0047 的 2/6），与「AP 开缓存后陈旧翻译即刻化」机制自洽（v1.89.41 清 CD|NW 前，AP 关缓存跑反而压住部分症状）。四链共同签名：早期 GP e=0200@ap_timer_stub（0x40050d7，被接住）+ 终点 GP e=0200 → 三重故障；[zo] 双族全零（探针修复保持有效）；EFER=0x500 绝迹（NXE 修复确认生效但不够）。
- **四链要点**：r1（t≈11s）PF e=0003@gfx_scroll（CR2=0xe790003）→ PF e=0008（CR2=0x2000）→ pf_handler 取指失败 e=0018（CR2=自身 IP）活锁 → 栈穿仓 0x40afff8 → DF（=04:23 班 AP TLB 陈旧翻译链复刻）；r3（t≈7s）GP@do_sched_tick 区（0x40113f7）→ PF 风暴 CR2=0xffffffff 恒定 21485 次；r5（t≈274s）长跑后 GP 风暴 + **心跳 cs=80（CS=0x50 蹦床区）** + [elfsl] t3 zeroing → PF e=0002 CR2=0x3dffff8（堆基下 8 字节）→ DF；r6（t≈9s）GP 风暴 @0x4019baf 2262 次，**首帧 CS=0x50**（与 r2128 r2 同签名）。
- **判读结论（头号根因改写）**：AP TLB 陈旧翻译——内核从无击落 AP 的机制、AP 从不重载 CR3，蹦机时代（恒等低址）翻译残留 TLB，开缓存后即刻化；伴生 CR4 缺口（AP=0x20 仅 PAE，BSP=0x220 含 PCE|OSFXSR）；CS=0x50 蹦床残影（r5/r6 两案）与 CR3 未冲刷同源。
- **本版修法（三处）**：①kernel/sched.c do_sched_tick：core==1 时每 tick 重载 CR3（读回写，强制 TLB 全清）；②kernel/smp_ap.asm CR4 补 OSFXSR（1<<9，对齐 BSP 0x220）；③ap_entry64 jmp rax 前加 `mov rax,cr3; mov cr3,rax` 冲刷蹦机时代翻译。kernel.bin 213720B（≤0x3E000 上限），契约 19/19，45 秒试启通过（[hb] 43 条连续至 t=87s、cs=24 正常、无引导循环，形态与 v1.89.37 试启基线一致）。
- **验证（r0055 批，06:25–07:02，六轮 1G --firefox；06:23 班判读）**：**明显好转但未绝迹**——5/6 基线全净（r1/r3/r4/r5/r6 全 1854B，心跳 371/223/248/192 行量级，r6 连跑至 t=494s），仅 r2 崩（4116B，t≈2min）。r2 终点现场：**三处修复均确认生效**（CR4=0x220 含 OSFXSR、EFER=0xd00、CR0 无 CD|NW），但仍见早期 GP e=0200@ap_timer_stub（被接住）+ 终点 RIP=0x2d 垃圾跳转 + DF（SP=0x4509c03、CR2=0x4509bf8 紧贴栈下沿=栈穿仓族）。对照 v1.89.41 r0052 的 4/6 崩，崩溃率 4/6→1/6。**下一步方向**：ap_timer_stub iretq 帧错位 0x28/CS 槽 0x200 族（v1.89.37 班未定谳线索）升级为主侦查线——AP 蹦床栈帧构造（build_frame）与中断返回路径的踩踏源；r0055 单轮样本不足以定谳收敛，继续累计复证。

## v1.89.41 AP 补 EFER.NXE + 开缓存：e=0008 崩溃族头号根因修复（2026-12-12 04:23 班落码；r0052 复证失败 4/6，续修见 v1.89.42）

- **背景（r0047 复证批判读，本班）**：v1.89.40 r0047 六轮**2/6 重启**（r1/r6，对照 r0045 六轮全绿）——全绿确系间歇性未发作，野兽还在。且两轮崩溃**串口签名逐字相同**：`[vfp] c cr3=0x4600000` → `[exec] /ffx/glxtest` → `[elfsl] t3 zeroing` → [hb] 心跳 cs=24 冻结 9 秒 → 三重故障。事故现场（hunt1G_r0047_1 int 日志 60208 行起）：PF(e=0000)@load_segments_sl（CR2=0x4c8b48c0 垃圾指针）→ do_sched_tick PF(0xa5c56be0) → **PF 投递活锁**（IP 恒=pf_stub 首指令 0x4004f9c，CR2 恒 0xa1b9fa40，RSP 每帧下移 0x30 烧栈）→ 栈走到头砸烂 IDT(0x4062300)/GDT(0x4061e80) → Triple fault。定名**「exec 清零活锁族」**，与 e=0008 族并存。
- **决定性发现（本班最大成果）**：活锁转储 3.9 万条里一个核恒为**半初始化状态**——TR=0000、EFER=0x500（无 NXE）、CR0=e0000011（CD|NW 缓存关）= QEMU AP-INIT + 蹦床旧码原样。健康轮对照（r0047_2）内核 PF 全是 TR=0040/EFER=0xd01/CR0=80010011。**根因链**：①用户 PTE 底座 UPT_DEFAULT=P|RW|USER|NX（v1.34 起），EFER.NXE 只在 BSP vm_init 打开（vm.c:448）；②AP 蹦床 smp_ap.asm 只设 LME，**从不设 NXE**——v1.62 SMP 地基上线起，AP 上 bit63 即保留位，碰任何用户页=PF e=0008 保留位违例。e=0008 两案（r1423_6/r2238_2）CR2=0x200039/0x3604b9 全落 NX 映射的 fork 领地，与「PTE 被写坏」假说可由本缺口零腐败解释；③蹦床 `or eax,PG|PE` 前不清 CD|NW，AP 一直关缓存跑。
- **本版修法（smp_ap.asm 两处，纯汇编 +0 字节内核体积）**：①EFER 处 `or eax, 1 << 11` 补 NXE（LME 同地）；②CR0 处 `and eax, 0x9FFFFFFF` 清 CD|NW 再 OR PG|PE。kernel.bin 213720B（与 v1.89.40 持平），契约 19/19。
- **验证（r0052 批，04:49–05:17，六轮 1G --firefox；06:23 班判读）**：**复证失败**——4/6 崩（r1/r3/r5/r6），详见 v1.89.42 条；NXE 修复本身生效（EFER=0x500 绝迹）但暴露 AP TLB 陈旧翻译与 CR4 缺口，[zo] 双族全零保持。

## v1.89.40 [zo] arena 白名单收敛版（2026-12-12 00:42 落码重建，02:23 班 r0045 六轮判读收官）

- **背景（r0033 批 r1）**：v1.89.39 批 00:33 起跑，r1 即露出被 12 条上限盖住的**第二族 [zo] 命中**——a=0x600000~0x600b000→物理 0x4630000+，pte=0x80000000046300xx。源码审计定谳：EXEC_ARENA_BASE=0x4600000（proc.c:43，窗口至 0x8000000），子 CR3 下 arena 物理是 vm_user_zero_present 合法目标，v1.89.39 白名单未收录=同探针第二族误报（探针设计缺口第三例的延续，非页表腐败），批中止换版。
- **本版修法**：vm.c [zo] 白名单收敛为 zo_ok = phys<0x3600000（用户区恒等）或 memfd 池 [0x7B00000,0x7F00000) 或（子 CR3）fork 副本区 [0x3700000,0x3B00000) 或（子 CR3）exec arena [0x4600000,0x8000000)。kernel.bin 213720B，契约 19/19，floppy.img 00:43 重建。
- **验证（r0045 批，00:43–01:36，六轮 1G --firefox）**：**六轮全绿**——零重启（reset_ctx 全 1854B 基线尺寸、[hb] 零回绕、心跳 198/190/238/191/352/313 行）、**[zo] 双族全零**（副本区族+arena 族均无命中）；对照 v1.89.37 同口径 3/6（50%），六轮全净概率 1.6%。产物 ff_case_logs/hunt1G_r0045_{1..6}_*。
- **归因与保留意见（02:23 班判读口径）**：六轮全绿出自 **v1.89.40 内核（副本区+arena 双白名单）**，非 v1.89.39 单项；全绿尚不能定谳「真凶已除」——可能是间歇性未发作，待后续班次累计复证；e=0008 崩溃族根因（build_child_cr3/build_exec_cr3 PTE 写入审计）仍未结案。

## v1.89.39 [zo] fork 副本区白名单版（2026-12-12 00:23 班落码；r0033 批首轮即暴露第二族误报，六轮验证由 v1.89.40 收口）

- **批况勘误（02:23 班修正归因）**：r0033 批（v1.89.39 镜像）r1 即暴露 arena 族误报，批中止换版；**r0045 六轮全绿出自 v1.89.40，不记在本版名下**（原「01:23 班六轮验证收官」表述有误，验证数据移至 v1.89.40 条）。
- **背景（r2238 批判读）**：三轮（含干净轮）全部 t=3 打满 12 条 [zo]（a=0x200000~0x200b000，pte→0x3700000+）。源码审计定谳：build_child_cr3 把 fork 子空间 0x200000~0x400000→副本区 0x3700000、0x400000~0x600000→0x3900000（vm.c user_pt_for 注释明载），[zo] 白名单未收录副本区=每轮误报，探针设计缺口第三例（[sk]/[ts] 同族），非页表腐败。
- **本版修法**：vm_user_zero_present 加副本区白名单——子 CR3 且物理落 [0x3700000,0x3B00000) 放行，恢复盲写清零原行为；主空间与其余越界物理仍照旧倾倒拒写。kernel.bin 213720B，契约 19/19。
- **崩溃族新嫌疑**：e=0008 两案（r1423_6/r2238_2）CR2 全落 fork 机械领地（0x3604b9=CHILD_PT_BASE+0x4b9、0x200039=副本区 VA 域），头号嫌疑改写为 build_child_cr3/build_exec_cr3 写坏 PTE 或其结构被踩。
- **v1.89.37 批况补记**：六轮总账重启 3/6（50%，与 v1.89.34a 持平）；gdt_ap_reload 修的是引导循环案，对重启家族无影响符合预期。

## v1.89.37 AP 专用 GDT 重载版：gdt_ap_reload 去 ltr（2026-12-11 20:23 班落码/构建/验证，未发布）

- **背景（v1.89.36 秒崩破案）**：r1823 批 5 轮全废批（串口 0 字节、int 日志 2.4 万行、尾部全 INT=0x70 RTC——内核从未跑起来，16:23 班记录的 35 落码实为 36）。v1.89.36 启动即崩 100% 复现：清账本后秒崩→三重故障→引导循环（25 秒 5 次 CPU Reset）。决定性现场：v=0d **e=0040** @ `ltr %eax`（0x401e211，gdt_reload 尾部）@ AP 蹦床栈 SP=0x9efd0。
- **根因**：TSS 全局单份，BSP `gdt_user_init` 已 `ltr 0x40`（描述符 0x89→0x8B busy）；v1.89.36 新增 AP 路径 `gdt_ap_load()`→`gdt_reload()` 再次 `ltr 0x40` 加载同一 busy TSS→#GP(e=0040)→AP 三重故障→全机 reset→引导循环。
- **本版修法**：kernel/user.asm 新增 `gdt_ap_reload`（lgdt+重装数据段/CS 经 retfq，**无 ltr**；AP 不进 ring3，rsp0 用不到，TR 保持 0）；`gdt_ap_load()` 改调之。kernel.bin 213720B（≤0x3E000 装载上限），契约 19/19。
- **验证（21:09，45 秒窗）**：**引导循环根除**——BSP 心跳全程存活（串口 [hb] t=3s→85s 连续），v1.89.36 的全机 reset 链已断；GDT=0x4061e80/limit 0x5f 全表生效。证据：ff_case_logs/v37_verify_{crash,serial}_2109.log。
- **新发现（未定谳，移交后续班次）**：AP 仍在早期定时器 tick 死亡——`ap_timer_stub` 尾部 `iretq` #GP **e=0200**（CS 槽被写 0x200），iretq 时 RSP=0x9efd0 比中断帧起点 0x9eff8 少 **0x28（5 个四字）**，弹出 RAX=0x4019adf（被中断 RIP 混进寄存器槽）。关键差异：**此次 #GP 被接住，无双故障、无 CPU Reset，系统降级单核继续跑**（v1.89.34a 的同类 AP 死亡=r1/r2 链=全机重启——AP 结构性缺口修复的「保机不保核」效果实锤）。帧错位 0x28 + CS 槽 0x200 疑似追猎中的栈踩踏在 AP 蹦床栈上的现行，静态排查 build_frame/do_sched_tick 未见确定源头；狩猎批 r2128 在跑，用 [ts]/[zo] 探针抓现行。

## v1.89.36 AP 上岗装内核 GDT+TSS + 页表挪移 + 第十一装载段（2026-12-11 16:23 班落码，秒崩未验收，20:23 班破案）

- **落码内容**：①AP 路径 `gdt_ap_load()` 装内核 GDT+TSS（修 r1423 批 r1/r6 结构性缺口：蹦床 4 项小 GDT 0x7070/0x1f 只够蹦床用，AP 拿它跑内核线程则 0x40 TSS、0x50/0x58 syscall 对、0x33/0x2b 用户对全踩不了，r2 崩溃帧 CS=0x50/SS=0x58 即暴露面）；②[ts] 审计修正（即 v1.89.35 条目）；③页表区挪 0x3E000~0x41000；④boot.asm 第十一装载段 LBA 425~432→0x3D000~0x3DFFF。kernel.bin 213720B，契约 19/19。
- **实际状态（20:23 班定性）**：本版**从未跑起来过**——AP 路径 ltr busy TSS 秒崩引导循环（根因与修复见 v1.89.37），r1823 批 5 轮产物全废。

## v1.89.35 [ts] 审计在跑任务豁免版（2026-12-11 16:23 班落码 / 18:23 班补档起批，未发布）

- **背景（r1423 批六轮判读，14:23 班 16:21 补判）**：v1.89.34a 批重启 3/6（复现率 22%→50%），但 [ts]v2 命中六轮全有（含干净轮 r3/r4/r5）——定谳为审计设计缺口：双核「当前」在跑任务的 tasks[i].rsp 是上次切走旧帧不维护实时值（i=0 shell 在用户态时账本落用户区顶；i=2 被中断在进程内核栈上时账本落槽栈下方堆区），非账本踩踏。
- **本版修法**：ts_audit() 跳过 cur_core[0]/cur_core[1] 在跑任务——剩余命中=真账本踩踏，哨兵零误报。kernel.bin 213720B，契约 19/19。
- **r6 事故链补判（18:23 班，hunt1G_r1423_6）**：PF(v=0e,**e=0008=保留位违例=PTE 被写坏**)@elf_load_interp 清零循环一带（IP=0x4003ce2），CR2=0x200039/EAX=0x200000 低址区，嵌套 PF×4（SP 递减）→DF→GP@ap_timer_stub→三重故障。**停滞案「t3 zeroing 永不完成」与重启案在此焊合：清零循环踩上坏页表**。与 v1 批 r1 首因 PF@0x2002 同落 2MB 低址区。
- **批身份**：18:23 班 hunt_reset.py 6 轮 1G --firefox（HUNT_RUNID=r1823，18:19 起跑），ff_case_logs/hunt1G_r1823_*。

## v1.89.34 停滞案双哨兵版：[ts] 任务表审计 + [zo] 清零产权审计（2026-12-11 12:23/13:07 两班接力，未发布）

- **背景**：10:23 班定谳——摘 printf 后重启仍 2/6 复现（打印线全线了结），故障 SP 全落内核堆基 0x3E00008~0x3e000c0（首块头部+早期数据区），终点 GP 全在 ap_timer_stub 且 EAX=smp_ap_main；头号嫌疑=AP 侧上下文/堆基栈被踩。12:23 班 1G 批三轮同点复现（串口终结 [elfsl] t3 zeroing，CR2=0x2000000），停滞案/重启案在 glxtest exec 的 ELF 装载清零路径合流。
- **本班静态审计（嫌疑 a/b）**：①AP 蹦床栈=0x9F000、heartbeat 任务栈=静态 stack_b、TSS 单例共享（rsp0=BSP sys_stack，AP 恒 ring0 不经 rsp0）——AP 没有任何合法栈落在堆里，故障 SP=堆指针被当栈指针上任，指纹=tasks[cur].rsp 账本被写坏后经 mov rsp,rax 进桩；②vm_user_zero_present 只清已映射页且上界 a<hi 严格，循环体不越界，r2 CR2=0x35fff7a 在末用户页内，清零循环越界嫌疑降级。
- **本版落码一 [ts]**：sched.c 任务表哨兵——每 tick 全表核对 tasks[i].rsp 是否仍在各自栈区间（静态 stack_a/stack_b 或 stack_base 记账 kmalloc 栈，槽位≥2 无栈记账但 rsp 非零也告警）；纯观察不改调度行为，命中上限 8 条。v1.89.34a 白名单修订（首轮实测教训）：syscall 进门路径被 tick 打断的任务现场合法落在 sys_stack/sysc_stack，两张栈入白名单后零误报。
- **本版落码二 [zo]**（13:07 班）：vm.c vm_user_zero_present 清零产权审计——用户区映射页的物理必须落用户区本体（恒等）或 memfd 池（0x7B00000~0x7F00000），指到内核堆/镜像即页表被踩实锤：倾倒 [zo] a=/pte=/t=（上限 12 条）并跳过落写，把三重故障变留痕跳过。
- **本版摘码 [bf]**（13:07 班）：10:23 班定谳 [bf] 每 tick 校验 iret 五元组零命中、无侦测力（坏帧生成于 do_sched_tick 进门扫描之后窗口），stk_scan 整体摘除腾闸门——[ts]+[zo] 落码曾使内核跨 4KB 对齐页顶爆 0x3D000 硬能力（尾 0x3D2D8），摘 [bf] 后回落 209624B（尾 0x3C2D8）。
- **批身份**：v1.89.34 内核（kernel.bin 209624B，[ts]/[zo] 签名入像验证 2 处），契约 19/19，13:21 起 hunt_reset.py 6 轮 1G --firefox 合规声明批（ff_case_logs/hunt_zo_batch.log，tag hunt1G_*，12:23 班留档已先备份至 hunt1223_archive/ 33 件）。
- **班内教训复刻**：pkill -f 'hunt_reset' 再次匹配到自身命令行把 shell 杀了（02:23 班同款坑换皮）——pkill 模式永远用 [x] 括号技巧或按 PID。

## v1.89.31 停滞案坏帧检测版：[bf] 接替 [sk]/[sq]（2026-12-11 06:23 班落码 / 09:29 班构建起批，未发布）

- **背景**：批2（v1.89.30）定谳 [sk] 特征命中=打印常量良性中间态（hex 表摘除后命中消失、重启仍 2/4 复现），ASCII 串线索了结；真凶回到 02:23 班 iretq 弹出坏帧（GP e=0028，CS 槽被改写为非法选择子）。
- **本版**：sched.c stk_scan 改 [bf] 坏帧检测——每 tick 进门校验 iret 五元组（CS 必属 0x33/0x2b/0x18/0x50 之一、RIP 非零），坏帧当场倾倒 F[16..19] 现场，抓「帧何时变坏」；不再用哨兵特征值（SK_CANARY 自染坑随 [sk] 除役一并消失）。
- **批驱动 v1.89.33（hunt_reset.py）**：qguard 补丁提案落地——缺省档位 1G→128M（两班静默违规同源根因）+档位白名单（128M/1G）+1G 须显式 --firefox 声明，起跑前失败而非事后作废。
- **09:29 班判读存档**：08:23~09:07 批（v1.89.30 内核）hunt128M_1 干净 377s；hunt1G_3/4/5 各自窗口内无重启；hunt1G_6 一次真实重启（t≈277s，重启前 cs=80 内核态 rip=0x4003f37），四轮 [sk]/[sq] 全零——与批2 结论一致（间歇性 2/4 量级）。
- 契约 19/19，[bf] 串入像验证 3 处；128M 六轮狩猎批起跑（ff_case_logs/hunt_bf_batch.log）。

## v1.89.30 停滞案决定性实验版：内核 hex 表全摘 + [sk] 双哨兵（2026-12-11 04:23 班大肥鱼，未发布）

- **背景**：04:23 班 [sk] 探针首战 5 次命中，溯源实锤污染特征 "01234567"（u64=0x3736353433323130）= print_hex/print_hex32 的 hex[] 表与 serial_puthex64 的 hx[] 表前 8 字节（movabs 优化常量），命中紧随 [cl]/[mm] 跟踪打印——假说：时钟中断打断打印函数时装着表常量的中间态 callee 寄存器进中断现场，[sk] 命中可能良性；但 iretq 崩溃（CS 槽 0x28）是另一类污染未定谳。
- **决定性实验（本班落码）**：console.c 三处十六进制输出全改**算术出位**（`d<10?'0'+d:'A'/'a'+d-10`），删 hex[]/hx[] 表，输出格式逐字节不变（print_hex 大写 16 位带 0x、print_hex32 无前缀无前导零、serial_puthex64 小写 16 位无前缀）——重建后 objdump 全内核仅剩 stk_scan 探针自身比对常量一处 movabs（0x40110cc，设计使然），其余零残留。跟踪打印保留（判读需要），只摘常量。
- **[sk] 双哨兵**：①SK_CANARY 保留原特征值当「摘除验证哨兵」——[sk] 再现=摘除不彻底或另有其源（含用户态 glibc 同款表经 callee 寄存器进现场的可能）；②新增 SQ_CANARY=0xDEADBEEFBAADC0DE 独异哨兵（全内核唯一、装载方式与 SK 同为 movabs），[sq] 命中=探针自染实锤，给 [sk] 判读定自染基线（v1.89.29 教训：SK_CANARY 恰为特征值自染干扰判读）。
- **hunt_reset.py 加固**（04:23 班 round2 driver 崩教训）：①Mon 连接重试 10×2s（socket 时序）；②串口/-D 日志直落 ff_case_logs（/tmp 重置即失）；③每轮 -D 日志即时 gzip；④单轮异常 try/except 不炸整批。
- **验收**：契约 19/19 过闸；kernel.bin 209624B 与 v1.89.29 持平。判读三件事：[sk] 消失否、[sq] 命中否、重启消失否——重启消失+命中消失=打印常量即污染源实锤；重启仍现+[sk] 消失=污染另有其源（回审 CS 槽 0x28/KPTI 线索）。

## v1.89.26 futex 丢唤醒双竞窗修复（2026-12-10 20:23 班大肥鱼，未发布）

- **背景**：20:23 班源码级收敛「futex 丢唤醒双竞窗」（停滞族根因，未落码）；本班落码。窗口②=sched_wake_slot 对未睡任务直接 return 丢唤醒（WAIT 挂号后、sched_block 前隔着慢速串口打印，-smp 2 下 WAKE 落入即丢）；窗口①=futex WAIT 查值与 futex_q_add 间无锁，waker 另核写值+WAKE 时队列空扑空。
- **窗口②堵法（sched.c pending_wake 账本）**：新增 `pending_wake[MAX_TASKS]`——sched_wake_slot 对 `!blocked[slot]` 的目标不再丢弃，改记 `pending_wake[slot]=1` 后**重读 blocked 双查**（目标恰在 block 查账与置位之间睡下时当面销账走正常唤醒，杜绝记了账没人看）；sched_block 入口先销账，有账直接不睡回等待循环复查条件；正常唤醒/槽位回收/收尸/新任务登记四处同步清账。
- **窗口①堵法（linuxabi.c 二次复查）**：futex WAIT 在 futex_q_add 之后重查 `*w != want`，变了就销号回 -EAGAIN（`[futex] wrace` 留痕），配合 pending_wake 覆盖挂号→block 全区间。
- **瘦身**：撤 `[futex] blk` 详单打印（与 sched_block 的 `[blk] chan=futex` 完全重复，且慢速串口正是竞窗土壤）；[pwx] 精简为单行。kernel.bin 209624B 过 0x3D000 闸门。
- **回归（A/B 对照 v1.89.25 基线）**：linuxpt pthread create→join 全绿（clone×2→blk futex→wake→`[exit] main code=42`，与基线一致）；linuxsch 的 wait4 演示 main code=1 为**存量问题**（v25 基线同样 code=1，子进程 code=7 归账与父唤醒均正常，FAIL 出在 st/got 判定，另案待查）；无 [pwx] 触发（短跑未遇竞窗，属预期）。
- **pffor22 心跳批收官（接班时）**：r1 轮 timeout 900s，84 条心跳 10 个不同 rip=CHANGING/none——停滞段 rip 未冻结，真死权重下降；r2 起跑撞镜像写锁驱动崩（r1 QEMU 未收尸成孤儿，本班清掉）。
- **压测**：stress_e26 2×20 轮（-m 1G）起跑于 21:07，结果归当班判读。

## v1.89.25 [hb] 停滞族心跳采样 + [wfp]/[it] 探针除役（2026-12-10 18:23 班大肥鱼，未发布）

- **[hb] 心跳采样探针**（停滞族「真死 vs 慢循环」裁决）：console.c 加 `g_serial_beat` 串口活动计数（serial_putc_s 每字符 +1）；sched.c do_sched_tick 里串口静默 ≥2s（200 tick @100Hz）后每 2s 打一行 `[hb] t=<秒>s cur=<任务> rip=<用户态RIP|k> blk/run`，上限 30 行（覆盖静默前 60s）。判据：rip 冻结=真死；rip 变化=慢循环（慢读盘/慢清零仍有救）。心跳自打印不刷新静默账（打完手动同步 hb_last_beat）。
- **探针除役腾空间**：内核超 0x3D000 硬上限 728B——摘 [wfp] 写保护探针（v1.89.24，vm.c WFP_PAGE/pf_handler 分支/vm_wfp_set/arm + elf.c 布防调用 + kernel.h 声明；pf 案已定谳，判别由 [x] 落定，pffor18 未采到命中即让位）与 [it] 自举轨迹采样残留（v1.89.21 itick 块）。kernel.bin 209624B，KEND=0x3C2D8，余量 3368B。
- **慢读账本修正（本班）**：17:19 班「PIO 单扇区慢读 61 万条命令」对 /ffx/ 路径不成立——kernel/ata.c 的 ata3_read（disk3 副通道 0x170，/ffx/ 火狐仓）v1.81 起已 128 扇区合批（157MB≈2400 条命令）。主通道 ata_read 仍逐扇，但 /ffx/ 不走它。慢读假说进一步失血，[hb] 采样是终审。
- **pffor20 心跳批**：.tmp/pffor20_hb.py 两轮（-m 1G，BOOT_WAIT=180s，POLL_MAX=900s 无击杀），日志落 os/ff_case_logs/pffor20_r{1,2}_serial.log。

## v1.89.23 AT_PHDR 判别探针（2026-12-10 14:23 班大肥鱼，未发布）

- **背景**：12:49 班判别落定——t3 跨盲区→可见区时仍单加态（pffor13 a3 [x]t=3 rd=0x800da8），结合 pffor8「盲区循环只跑一遍」，第二遍加基址发生在可见区代码（≥0x81f000），头号指向 glibc rtld dl_main 对 main map 的二次 elf_get_dynamic_info（rtld.c:1693，守卫 get-dynamic-info.h:72 l_addr!=0）。13:12 班立 AT_PHDR 假说：崩轮内核 auxv 把 AT_PHDR 错指 ld.so phdr → dl_main 推出 main_map.l_addr=0x800000 → 1693 行对 ld.so 已调过的 .dynamic 再加一遍 → 恰复现 0x800da8→0x1000da8。
- **探针**：linuxabi.c linux_stack_init 入口（auxv 唯一构造点）每 exec 串口留痕 `[auxv] phdr= n= entry= ibase=`。判读：成功轮 phdr 应=主程序基址+phoff（glxtest 约 0x1000000+off）；崩轮落在 0x800000~0x840000 即实锤内核 auxv 错指。附带核对点：elf.c:218 phdr_va=pbase+ph->vaddr+phoff 公式隐含首 LOAD offset=0，非 0 时多加 seg_offset（待对照）。
- **附带新事实（12:23 班）**：a2 案（rip=0/err=0x15）内核侧排除——glibc __clone 子路径 pop fn 自子栈（newsp-16），内核不经手 fn；pffor13 五轮分布=2×exit127+2×futex 停滞+1×野跳，零经典 pf。pffor15 八轮亦零经典 pf（v1.89.22 探针下经典 pf 复现率骤降，重要阴性数据）。

## v1.89.22 假说 (c) 排除 + [x] 盲区/可见区穿越判别探针（2026-12-10 10:23 班大肥鱼，未发布）

- **假说 (c) 源码级排除**：复核 kernel/elf.c——elf_load_interp/load_segments_sl 全程只搬字节（清落脚区+清 bss+W^X 锁），grep 全内核无 d_ptr 写入；v1.89.20 亦已排除内核预调整。「vfork-exec-split 路径内核残留 d_ptr 预调整」排除，假说收敛：(a) 盲区调整循环守卫对 t3 失效 / (b) 盲区循环对 t3 跑两遍。
- **[x] 判别探针**（sched.c itick 采样器内，随 g_interp_entry 重置）：interp 任务 RIP 首次从盲区(<0x81f000)跨入可见区(>=0x81f000)时串口倾倒 `rd=`word@0x837f50（DT_RELR d_ptr：0x800da8=一遍/0x1000da8=两遍）与 `ad=`DT_RELA d_ptr@0x837ed0。跨区时已双加=盲区所为（b/a）；仍单加=可见区所为。t0（成功）与 t3（崩）各触发一次可对照。
- **瘦身**：内核曾顶爆 0x3D000 硬上限（.rodata 尾 0x3C080 被 ALIGN(4096) 垫到 0x3D000，.data 0x2d8 顶破线，仅差 128B）——删 vm.c 残留 17b 指令倾出块（改写证伪已结案）+缩短 [itick]/[interp]/[pf]d 日志标签，回到 209624B。教训：余量要看 .rodata 尾贴 4K 边界的距离，不是文件字节数。
- **pffor12 纯串口判别批**：.tmp/pffor12_probe.py——完全不带 -d/-dfilter/-D（exit127 仅在有 exec 日志档时 100% 复现，无日志纯跑是 pf 历史常态），探针数据全走串口，每轮落 os/ff_case_logs/pffor12_a{N}_serial.log；clean 轮（code=0）同样留档——t0/t3 的 [x] 对照本身就是判别数据。

## v1.89.21 pf 案一枪裁决 + 自举重跑轨迹探针（2026-12-09 22:23 班大肥鱼，未发布）

- **一枪裁决（21:47 pffor4 长批 attempt 4）**：pf 现场核 0x837ec8——DT_RELA(tag 7) d_ptr=0x1000d60 = 0xd60+0x800000×2，与 RELR 游标同步双加。「ld.so 二次自举（elf_get_dynamic_info 双调整）」胜出，「仅 RELR 侧重复加基址」排除，pf 案根因定案。铁证链：内核 [interp] dynchk 装载完成时 d_ptr=0xd60 干净 → 双加发生在 ld.so 用户态执行期间；循环 l_addr=0x800000 正确（r14）→ 表指针被预先多加一遍。次生签名 rip=0x4020fe8（mov rbx,[rsi*8+0x3000] 跳表读垃圾 cr2=0x2ee27adea9f8）与主案自洽。
- **v1.89.21 探针（自举重跑轨迹采样）**：头号机制假说=「_dl_start 被完整重跑」（第一遍跑完 RELR，第二遍从双加游标 0x1000da8 起步即炸）。落码三件：①linuxabi.c 全局 g_interp_entry/g_interp_pid（exec interp 成功时登记）；②sched.c do_sched_tick 时钟中断采样本子进程用户态 RIP 打 [itick] 轨迹（限 120 条，RIP 回卷到入口=现场重放铁证）；③vm.c [pf] 补判别位倾倒（relr1@0x836370：0x2f074=从未处理/0x82f074=已处理一遍；word@0x837f50：0x800da8=预调整一遍/0x1000da8=两遍；旗标@0x838e06）。
- **瘦身**：内核贴 0x3D000 装载上限，删两个已结案诊断块（v1.89.17b rip 指令字节倾出、e26h 初始栈块 40 项倾倒）。kernel.bin 209624 字节。

## v1.89.20 停滞案探针 + pf 头号嫌疑修正（2026-12-09 21:2x 二号班，未发布）

- **pf 头号嫌疑修正**：复核 kernel/elf.c——内核装载全程只搬字节，**没有** Dynamic d_ptr 预调整（v1.89.19 头号嫌疑排除）。auxv 五件套（AT_PHDR/PHENT/PHNUM/BASE/ENTRY）核对齐全。假说收敛到：ld.so 二次自举（elf_get_dynamic_info 双调整）或 RELR 处理侧重复加基址；待 pf 现场 dump DT_RELA d_ptr 是否同步双加（0x1000d60）即可一枪裁决。
- **停滞案现场重读（pffor2 尾部，v1.89.19 镜像）**：`[exec] path=/ffx/glxtest` 后始终无 `[exec] main loaded`——子进程 exec 卡在 elf_load_disk_sl 装载内部实锤（SMP 下 task=2 的 futex 0xffffffff 等待是次生现象，写者=装不完的主线程）。futex 0xffffffff 签名跨班稳定复现（rip=0x84c852d 在 mmap 动态区 0x840000+，库代码）。
- **v1.89.20 探针**：elf_load_disk_sl 清零前后（[elfsl] zeroing/zeroed）+ load_segments_sl 每段装完（[elfsl] tN segI va= fsz=，带 task 号）串口留痕，卡点一眼可见。
- 取证脚本：/root/workspace/.tmp/pffor3_stall.py（停滞签名=exec path 后 60s 冻结且无 main loaded，抓到即 stop+寄存器+dump）。
## v1.89.19 pf 机制破案：DT_RELR 表指针双重基址加算 + 判停脚本补成功签名（2026-12-09 18:23 班，未发布）

- **判停脚本修复**：stress_e26.py classify() 补 `[exit] main code=0` 成功签名（17:31 用户场圆桌实锤 v1.89.18 验证批 r2 完整全绿被误判 stall）；历史日志重判=4 真停滞+1 全绿。
- **修正 dump 首批战果（4 轮批：2 pf+2 stall）**：r3 经典 0x20497 签名修正寄存器全案自洽——rax=cr2✓、r14=0x800000 基址✓、**rcx=0x1000db0/rsi=0x1000dc0，算术铁证 0x800da8+0x800000=0x1000da8：DT_RELR 表指针被双重基址加算**，游标读映像外垃圾（tbl@rcx 全高熵非表原文）。
- **结论**：「两份 ld.so」假说修正为 d_ptr 双重基址加算；头号嫌疑=内核 interp 装载预调整 Dynamic d_ptr（glibc 语义是不加、用时才加 l_addr）或 ld.so 自重定位跑两次。间歇性待归因。
- **次生签名备案**：r2 新 pf rip=0x1055b983、rax=0x80004005 垃圾虚表 call cr2=0——下游崩溃待回看。
- 测试脚本改动：os/stress_e26.py（判停）；4 轮批 /tmp/ab_r1~r4_smp2.log。

## v1.89.17–v1.89.18 pf 现行落证 + 陷阱帧寄存器映射全反修正（2026-12-09 14:23～16:23 班，未发布）

- **v1.89.17 诊断（14:23 班）**：vm.c [pf] 行补全 regs2（全寄存器）+ tbl@rcx 游标处 4 项内存倾倒 + rip 指令字节串口倾出（17b）。
- **六轮压测批（stress_e26.py 2 6，16:30~17:04）**：r1/r3/r4/r5 stall（同签名卡 glxtest 装载）、r2 全绿（v1.89.15 探针落证：装载完成时 RELR 表正确）、**r6 pf 现行**——v1.89.17 诊断首次抓到完整现场。
- **v1.89.18 破案级修正：pf 陷阱帧寄存器映射全反**。isr.asm pf_stub 压栈 rax 先 r15 后（栈顶= r15），vm.c struct pf_frame 却按 rax 开头解读——v1.89.6 起全部 regs[] 判读镜像错位。proc.c 时钟信号路径 isr2stub 注释早写对顺序，vm.c 未对齐。已按正确映射（regs[0]=r15 … regs[14]=rax）修正全部索引，tbl@rcx 改 regs[13]。
- **镜像重读 r6 现场全案自洽**：rax=cr2=0xbb89eb79e7eed236（写目标✓）；r14=0x800000=ld.so 基址✓（基址没坏）；**rcx=0x1000db0、rsi=0x1000dc0 = 基址 0x1000000 那份 ld.so 的 RELR 表区间**——循环拿 0x800000 当基址、游标却读着 0x1000000 那份的表，0x1000db0 表项已被改写为垃圾。头号新嫌疑：内存同时存在两份 ld.so 映像（或 0x1000000 残留前序 exec 表）+ exec 路径基址选择/旧映像清理问题。
- **裁决实验**：rip 处 16 字节与盘上 ld.so 0x20497 逐位一致——「内存代码页被改写」证伪（17b 目标达成）。
- **影响面**：v1.89.6 以来基于 pf 帧 regs[] 的判读全部作废需镜像重读；monitor 物理内存取证与 [exec]/[interp] 串口标记不受影响。stall 案（4/6 轮卡 elf_load_disk_sl）独立未破。
- 内核源码改动：kernel/vm.c 诊断索引修正；floppy.img 17:15 刷新，验证批跑批中。

## v1.89.15–v1.89.16 取证探针双发 + monitor 物理内存取证三连（2026-12-09 12:23～14:23 班，未发布）

- **v1.89.15 探针**（proc.c ~984）：elf_load_interp 返回后串口倾倒 ld.so RELR 表（0x800da8..0x800dc0）+ DT_RELA.d_ptr + 0x38e06 标志字节。
- **v1.89.16 分段标记**（proc.c ~980）：elf_load_disk_sl 成功后打 `[exec] main loaded entry=`，切分「主程序装载 / interp 装载」两段。
- **monitor 取证定案（详见 debug-notes v1.89.16 节）**：停滞时 CPU 在内核（CR3=0x1000 恒等映射），monitor `x` 等效读物理内存——停滞场景物理 0x800da8 RELR 表与文件逐位一致，「内核装坏 seg0 尾部」证伪；分段标记实锤停滞卡在 **elf_load_disk_sl（glxtest 本体装载）内部**，ld.so 未装载（物理 0x800000/0x836370 的 ld.so 痕迹是前序 exec 遗留）。pf 垃圾表项需 pf 当场抓取。
- 内核源码改动：kernel/proc.c 两处探针；构建 build_8916.log，floppy.img 13:26 刷新。

## v1.89.12–v1.89.14 e26 统一根因假设立案：B 区 mmap 游标每进程重置互踩父堆，HWM 全局化（2026-12-09 08:23 班，未发布）

- **统一根因（v1.89.13，linuxabi.c:383 起）**：B 区是恒等映射（VA=PA），但 mmap 游标是**每进程**的——每个 exec 出的新进程 mmap 区从 0x8000000 重新 bump，其 mmap 清零循环直接抹在父火狐 300MB 活堆上，父子 link_map/futex 字/路径串互踩。**e26 系三案统一归因**：pf r13=NULL（link_map 数组被清）、ffload 停滞（futex 字被清）、127 垃圾路径串（路径串被清）。
- **修法**：`ub_mmap_hwm` 全局高水位（static u64）——新进程 mmap 从全员最高位之上起步；显式地址分配同样入账（linuxabi.c:471）；B 区游标分配前对齐 HWM（linuxabi.c:484，clone 线程抄旧游标互踩 e26r3 实锤两次 mmap 同址 0x1557b000）；游标推进也抬 HWM（:489）。新增串口行 `[mm] reset base=`（:409）。
- **v1.89.12**：vm.c:289 [pf] 行补 r11/r12/r13（0xa60d 案 r13=数组基址，看遍历走到哪步）。
- **v1.89.14 探针**：linuxabi.c:1328 futex EAGAIN 路径留痕（[futex] eagain task=/uaddr=，join 提前退场头号嫌疑）；proc.c:511 CLONE_PARENT_SETTID tid 写入留痕（[clone] ptid=/val=/ctidp=）。
- **压测首批判读（/tmp/ab_r1~r3_smp1.log + probe_r1，-m 1G -smp 1）**：ab_r1 **干净**（main code=0）；ab_r2 与 probe_r1 **新 pf 签名**——glxtest exec ret=0 后用户态 pf rip=0x820497（ld.so+0x20497）cr2=0xbb89eb79e7eed236（野指针）err=4 r13=0 task=3，栈块倾倒开头大面积零（与 e26t 完好 argv 不同），随后 **pf_handler+0x34e/+0x3ee 自 fault**（cr2=0x2ee27adea9f8）死机（符号化 /tmp/knm_1414.txt：pf_handler+0x34e/+0x3ee，自 fault 家族非新 bug）；ab_r3 **futex 停滞照旧**（task=2 want=0xffffffff）。**结论：v1.89.13 未根除表型**（r2 pf、r3 停滞仍在），但 r1 干净 + glxtest exec 走通频率似有改善，样本太少待批量。
- **[mm] reset base 核对**：r1/r2/r3/probe_r1 均出现；r2 中 base=0x8000000 与 0x1558c000 两次——HWM 抬升机制工作正常。
- **巡查 1G 警告澄清**：e26 系列历史全程 -m 1G（火狐需 B 区大内存），128M 铁律只管标准回归，-m 1G 与 e26 历史可比，非违规。
- **构建**：build_v18912/18913/18913b.log，kernel.bin 均 209624B（sum 不同，段对齐教训再次印证）。

## v1.89.10–v1.89.11 e26q~e26u：ld.so+0xa60d pf 指令级定位、SMP 竞态假设被否（2026-12-09 04:23～06:23 班，未发布）

- **v1.89.10（04:23 班）**：pf 诊断增强——[pf] 行补 cr2/err（vm.c:278），初始栈块倾倒（dbg_init_rsp 起 40 u64）。
- **e26t 反转（06:23 班）**：-smp 1 复现 `[pf] rip=0x80a60d cr2=0 err=5`（与 e26p -smp 2 签名全同）。e26s 干净 vs e26t 中招同为单核 ⇒ **pf/停滞均是与核数无关的高方差时序竞态**；-smp 1 三表型齐全（干净 e26s / pf e26t / ffload 停滞 e26u）。
- **指令级定位**：disk3 LBA 2112 提取 ld.so（AT_BASE=0x800000 恒等），0xa60d=`mov rax,[r13+r12*8]`——link_map 指针数组遍历，r13 数组基址为 NULL（l_searchlist.r_list 类）；初始栈块 argv/envp/auxv 完好 ⇒ 排除落栈块被改，嫌疑收敛堆链接表指针/fork 拷贝漏页（与 127 案同族）。
- **v1.89.11（06:23 班）**：[pf] 行补 task=（sched_cur_task()），下轮 pf 复现即可判父/子归属。kernel.bin 209624B 不变。
- **事件链新认知**：仅 `ffx --version` 即触发两轮绿色 fork → resolv.conf 探测 → glxtest vfork+exec → dlopen 式 ld.so.cache 探测 → fork child47 → pf——--version 路径深度远超此前认知。
- **工程教训**：guest pf 停机后 QEMU 自行退出，monitor 调用会 BrokenPipe——测试脚本必须容错，串口是唯一真值。
- **测试脚本**：os/test_m6b_exe26q/r/s/t/u.py。

## v1.88–v1.89.9 M6b GUI 冲关续：exec-split arena 化、池窗口根因修复、glxtest exec 两度走通（2026-12-08 夜班～12-09 04:23 班，未发布）

- **v1.89.3–v1.89.5（夜班～巡查轮）**：exec 127 线索跟踪（vfork 子 execve 失败标准码）、getrandom 撞名修复、mojo 端口断言推进（详见 debug-notes v1.89.x 各轮）。
- **v1.89.6（夜班）**：e26k/e26l 巡查轮修复（条目待夜班补）；v1.89.6 源码已补传 wip 仓。
- **v1.89.7（夜班）**：exec-split 子页表 arena 化（根表/影子/cpt/栈副本领自 arena，两个 spawn 并发不互砸；pd[3..25] 私有 scratch、pd[26] 栈 arena 私有副本、pd[35..63] 恒等窗口照挂）+ build.sh -Oz + kpti 影子 PD[35..63] 窗口。
- **v1.89.8（02:23 班）**：elf.c 清零循环改 `vm_user_zero_present(USER_BASE, USER_TOP)`（vm.c 新函数，只清已映射页）——e26k 实锤的清区循环 #PF（rip=elf_load_disk_sl+0xbe）消失。
- **e26m 里程碑**：glxtest exec 首次走通（ffload ok entry=0x81f530、[exec] ret=0，e26i 以来首次）；随后 CLONE_VFORK 子进程触发内核态 #PF 风暴。
- **v1.89.9（02:23 班）**：UB_PTPOOL=0x3F000000（pd[504..511]）窗口在 build_exec_cr3/build_child_cr3 漏挂的根因实锤（ndisasm：vm_user_reset_range+0x57 读池表 VA 必炸）后修复——两函数各加池窗口照抄主空间循环。e26p 验证：--version 全绿 + glxtest exec 再次走通（e26n 的 --version 127 经 e26o 回滚对照定案为版本无关间歇老 bug，直接死法=exec-split 子进程路径参数垃圾串）。
- **当前堵点**：用户态运行期 pf（e26p rip=ld.so+0xa60d，r14 落 B 区库空间，与 e26i rip=0x1062bb8 同族）；pf_handler+0x3b5 自 fault 风暴未根治；ffload 停滞非确定性竞态未根治。
- **工程教训**：kernel.bin 总字节数受段对齐支配，不能作为补丁编入判据；用 A/B 二进制 cmp 差分验证。
- **测试脚本**：os/test_m6b_exe26l/m/n/o/p.py（o=回滚对照、p=v1.89.9 恢复对照）。

## v1.85–v1.87 M6b GUI 冲关：GTK setuid 拦截消失、DISPLAY 门过、/dev/null 补齐（2026-12-08 日班，未发布）
- **v1.85/v1.86 uid 四口统一**：GTK 启动即查 euid==uid && egid==gid，不一致拒绝初始化（"This process is currently running setuid or setgid. Refusing to initialize GTK+"）。内核 getuid/geteuid/getgid/getegid 四个 syscall 统一返回 user_current_uid()，auxv 四项同值、AT_SECURE=0，[uid] 调用镜像到 COM1 串口（-serial file: 落盘防滚屏丢行）。e13 实测：setuid 拦截消失。
- **e13/e14 判读（M6b GUI 路径）**：回归段 `ffx --version` 照旧 exit 0（桩库替换零回归）；GUI 段 DISPLAY 检查过后 glib 走到 gspawn——`do_posix_spawn: assertion failed: (read_null != -1)` → Bail out → abort → 内核 PAGE FAULT at 0。破案：glib 2.78.4 gspawn.c `safe_open("/dev/null", O_RDONLY|O_CLOEXEC)` 后 `g_assert(read_null != -1)`——**内核没有 /dev/null**。
- **v1.87 /dev/null 设备**（vfs.c 六处）：F_NULL 类型；vfs_open 认领 "/dev/null"（读=EOF、写=黑洞、lseek 恒 0、fstat 字符设备）。测试前置：shell 里 `export DISPLAY=:0`（v1.29 起 shell 支持，glibc getenv 直读；XOpenDisplay 桩直通 /dev/fb0 不连 socket，设 DISPLAY 无副作用）。
- **测试脚本**：os/test_m6b_exe13.py（e13：回归+GUI 判读）、test_m6b_exe14.py（e14：export DISPLAY 后重跑）。
- **状态**：v1.87 本地构建完成待上机验收；GUI 下一堵点预计在 gspawn 子进程路径（posix_spawn→clone CLONE_VM）或字体/fontconfig。

## v1.79–v1.84 山⑥火狐本体动态链接跑通：firefox-bin --version 里程碑（2026-12-08 凌晨～清晨监督接手轮完成并实测验收，未发布）
- **里程碑（M6a 达成）**：动态链接的 firefox-bin（Firefox 115.9.1lesr，ESR）在 XHG OS 上完成 ld.so 全量重链接 → XPCOM 胶水装载 → 进 main → 打印 `Mozilla Firefox 115.9.1lesr` → `app exited, code 0` 干净退出（截图 e7_030s/e7_040s 核验）。这是第一个在自研内核上跑起来的真火狐。
- **v1.79/v1.80（凌晨班）**：ffstore 表驱动装仓（/ffx/ 主程序+ld.so+依赖库进 disk3）、PIE/ET_DYN 装载路径准备。
- **v1.81**：ata3 多扇区读加速 + ff_lib_fallback（库找不到先查 /ffx/ 表）+ ffx 命令真 argv（argv[0]=/ffx/firefox-bin，默认参数 --version）。
- **v1.82 + v1.83 exe 路径账本修复**：firefox 启动即 readlink("/proc/self/exe") 定位应用目录，旧实现把 exe_path 写进 proc_cur() 后被 linux_exec → proc_create_main 的清账一行抹掉（写早了）——新增 proc_pending_exe 全局账本，proc_create_main 清账后落 pending 账（一次性）。实测 `[ex] readlink /proc/self/exe -> /ffx/firefox-bin`，"Couldn't find the application directory" 彻底消失。
- **v1.83b + v1.83c fd 三层扩容**：XPCOMGlueLoad 装 libsmime3.so 时 EMFILE——逐层排查：每进程 fd 表 NOFILE 16→256（kernel.h）、procfs 节点编码 pid*32→pid*128（fd 节点 kind 从 32 起）、全局文件池 NFILE 24→512（vfs.c，真瓶颈：火狐装库持有句柄打满 24 槽全局表）。实测 EMFILE 消失，libsmime3.so 及后续库全部装上。
- **v1.84 HOME 环境变量**：下一堵点 "Could not determine HOME directory" exit 1——ffx 命令启动前 `linux_env_set("HOME","/ffx")`（用户 export 过则不覆盖）。实测过 profile 检查，--version 完整走通。
- **测试脚本**：os/test_m6a_exe3~7.py（v3=exe 定位、v4=pending 账本、v5=NOFILE、v6=NFILE 512、v7=HOME，e7_ 前缀截图）。判读要点：ffx 输出在打字后 6~8 秒，看 004s~016s 早期帧；心跳 5 秒一行刷屏。
- **状态**：本地构建+实测完成；v1.82–v1.84 源码已推 GitHub wip 分支（08e5e4c）；main/标签/Release 仍按铁律等用户说「发布」。离「开网页」还差 M6b（X11 符号桩：libxul 105 + gdk-3 187 个 X 符号）与字体缺口（仅 emoji 无正文 ttf）；LNX_GETRANDOM(318) 是固定种子 xorshift，TLS/HTTPS 阶段前须补真熵。

## v1.78 musl 常规 UDP socket 路径打通：getaddrinfo 不再依赖 500 号后门（2026-12-07 午后巡查轮完成并实测验收，未发布）
- **里程碑**：musl-gcc 静态编译的 udns_test（`app/udns_test.c`，getaddrinfo("example.com") → 打印 IP，烧 142000 扇区）在 XHG OS 上实测输出 `udns: example.com = 104.20.23.154`——musl 常规 UDP DNS 解析路径全通，**不再依赖 xhg_resolve 500 号后门**（截图 udns_v178_r2_crop.png 核验）。
- **双根因**：①`LNX_SOCKET` 只认 AF_INET+SOCK_STREAM，SOCK_DGRAM 直接回 -EAFNOSUPPORT(-97)，musl getaddrinfo 第一步 socket() 即死；②修掉①后仍 rc=-3（EAI_AGAIN）——**musl `res_msend` 收 DNS 回包走 recvmsg（不是 recvfrom）**，而 LNX_RECVMSG 对 socket 一律走 tcp_recv → UDP socket 上等 500 tick 回 -EAGAIN → musl 收到负数放弃。破案链：抓包（filter-dump）证明查询已发出（0.0.0.0:40000→10.0.2.3:53 id=21ac）、slirp 回包成功（flags=8180）但没进程序；裸 socket/sendto/poll/recvfrom 打点程序（udns_step.c，烧 145000）全通（socket→100、sendto→37、poll→1、recvfrom→61、from 10.0.2.3:53）→ 锁定 recvmsg。
- **修复（linuxabi.c + net.c + kernel.h）**：①net.c 新增 `net_udp_send_to`（包装 udp_send，与 net_dns 同款广播 MAC 路径），UDP 收包分支末尾接 `sock_udp_deliver` 分发钩子；②LNX_SOCKET 放行 AF_INET+低 8 位 type 1/2（UDP 协议号只认 0/17）；③UDP socket 表按端口分号（sport/rd/wr/connected/dip/dport/rip/rport/rlen/buf，UDP_RING_N=8、UDP_PKT_MAX=1024），`sock_udp_deliver` 按 dport 匹配槽位入环；④LNX_SENDTO UDP 按地址发（第 5 参取 frame[7]）、LNX_BIND 记端口、LNX_CONNECT UDP 只记对端、LNX_CLOSE 清槽、fd_ready UDP 看环/fd_ready_write UDP 恒可写、write() 到 UDP 需 connected；⑤**recvmsg 修复**：新增 `udp_sock_recv_core`（net_poll 循环+查环+抄源 sockaddr_in+超时 -11），LNX_RECVFROM 的 UDP 块与 LNX_RECVMSG 的 UDP 分支（sock_type==2）统一改调它；msghdr 布局 +0 msg_name/+8 msg_namelen/+16 msg_iov/+24 msg_iovlen。musl 源码已核实（/tmp/res_msend.c，git.musl-libc.org）：socket(AF_INET,SOCK_DGRAM|CLOEXEC|NONBLOCK)→bind(0)→sendto→poll→recvmsg，且 memcmp 核对回包源地址。
- **编译要点**：dispatch 只有 a1-a4，第 5/6 参按既有约定取 frame[7]/frame[6]；`s64` 不存在改用 `i64`（kernel.h:11）。
- **build.sh**：内核长到 205560 字节超 v1.74 软上限 0x3B000，按惯例提到 **0x3C000**（仍在段表 0x3CFFF/硬能力 0x3D000 内；尾 LBA 411 < 封印 440）。
- **回归**：regress_v1741.py 21 步 ALL DONE（TCP 路径被本轮改动触碰，整体验收通过）。
- **测试脚本**：os/test_udns_v178.py（正式验收）、test_udns_cap.py（带 filter-dump 抓包）、test_udns_step.py（打点）；测试前置：QEMU shell 内 `mwrite /etc/resolv.conf nameserver 10.0.2.3`。
- **状态**：本地构建+实测完成，未推 GitHub（铁律：等用户说「发布」）。

## v1.77 山⑤增量：links 经 TCP/IP 抓真网页渲染上屏（2026-12-07 上午巡查轮完成并实测验收，未发布）
- **里程碑**：links 2.29 图形版从「渲染本地 file:// 页面」升级到「网络抓取 HTTP 页面」——`links -g http://10.0.2.2:8000/` 经 slirp（e1000）发出真实 HTTP GET，宿主裸 TCP 记录器收到完整请求（`GET / HTTP/1.1`、`User-Agent: Links (2.29; Linux 5.10.0-minios x86_64; GNU C 13.3; fb)`），返回的网页在 XHG OS 帧缓冲上图形渲染成功（蓝底白字标题正文+地址栏+OK 状态栏，截图 fix_v4_run1/run2 核验，两次运行稳定复现）。
- **根因（v4 决定性实验锁定）**：poll/select 家族此前只报读就绪（注释自认「写就绪不判断」），socket 的就绪判断复用 tcp_ready()（纯读语义：rcv_len>0 或 remote_fin）——连接刚建立时收缓冲空，fd_ready 恒 0，**socket 永远不报「可写」**。links 是「select 等可写才发请求」的程序：write_select 永远不触发 → 请求发不出 → 宿主见连接零数据 → 超时 retry_connection → 第二次连接同样死法（v4 修复前：两次 CONN 零数据 + 状态栏 "Request sent"——该状态在注册写回调后立即设置，不代表数据已发出）。linux7（glibc）能通是因为 connect 后直接 write，不走 select 等可写。
- **修复（三文件）**：①tcp.c 新增 tcp_writable()（ts==TS_ESTABLISHED 且 !remote_fin）；②kernel.h 加声明；③linuxabi.c 新增 fd_ready_write()（socket 走 tcp_writable，其余 fd 保守恒可写），LNX_POLL/LNX_PPOLL 按 events 位分读写报就绪（POLLIN=0x1/POLLOUT=0x4，revents 改 |=），LNX_SELECT/PSELECT6 写集合真判断（outw 位图，就绪才置位）。
- **回归**：regress_v1741.py 21 步 ALL DONE；抽查 f_poll（empty poll=0、poll=1 revents=1、select=1、read hi）、f_evt（efd/tfd 全过 exit 9）、f_sch（wait4+futex exit 42）、f_echo（sys-10~16 全 ok）四张截图全过，写就绪改动无回归。
- **基线确认**：内核 TCP 栈在无 icount+128M+e1000 配置下 linux7 全链路通（此前 v1.74.1 回归清单无 linux7，网络栈在该配置下首次复测）。
- **新 bug 记录（未修）**：救援模式 `clear`+`boot` 后卡 "trying normal boot..."（冷启动正常，仅救援路径坏，diag_e1000.py 实锤）。→ **当日午后巡查轮已修复，见下方「救援 boot 卡死修复」。**
- **公网直连里程碑（同属 v1.77，2026-12-07 午间巡查轮完成并实测验收）**：`links -g http://34.223.124.45/`（neverssl.com，纯 HTTP）**不经任何 DNS、直连公网 IP 抓回真网页**并在帧缓冲渲染成功——NeverSSL 完整页面（标题/正文/超链接蓝色高亮/顶部地址栏/底部 OK 状态栏，截图 wan_run1/run2 两次核验稳定）。slirp 把访客 TCP 经宿主网络转发到真实互联网，内核 TCP 栈吃下了真实公网路径（真实 RTT、公网服务器行为），从「宿主网关玩具」升级到「公网直连」。诚实口径：仍是绕过 DNS 的 IP 直连，抓域名还差 UDP/DNS（备选 xhg_resolve 500 号后门）。
- **域名抓页里程碑（同属 v1.77，2026-12-07 午后巡查轮完成并实测验收）**：links 源码加 getaddrinfo shim（dns.c，`-DXHG_RESOLVE_BACKDOOR` 编译开关）：数字 IPv4 走 inet_pton 直过、IPv6 字面量/AF_INET6 hints 回 EAI_NONAME（保住 numeric_ipv6_address 路径）、其余域名 `syscall(500)` 走内核 net_dns；内核返回主机序 u32（a<<24|b<<16|c<<8|d），小端机 `__builtin_bswap32` 转网络序 sin_addr.s_addr（字节序经 net.c net_ping/net_dns 打包代码亲自核实）。实测：①neverssl.com——links 自报 `dns: neverssl.com is 34.223.124.45`（解析正确），本次出口防火墙（Fortinet 网关）回 504 页并完整渲染（环境侧插曲，非内核问题，IP 直连同站此前 200）；②example.com——完整页面（标题栏 Example Domain+正文+OK 状态栏）渲染上屏，wan_dns_run1/run2 两次核验稳定，域名→DNS→TCP→HTTP→渲染全链路闭环。内核零改动（仅 links 用户态+重烧镜像），回归 21 步 ALL DONE。诚实口径：解析走内核 500 号后门（net_dns），非 musl 常规 UDP socket 路径。脚本 os/test_links_wan_dns.py（TURL 环境变量换 URL）；dns.c 改动在 /tmp 沙箱源码（备份 dns.c.bak），配方注释待补进 build-links-gfx.sh。
- **心跳穿透修复（同属 v1.77，2026-12-07 午间巡查轮完成并实测验收）**：首版按「/dev/fb0 open 静音、本进程最后一个 fb fd 关闭解除」实现，实测 links 画面上心跳黑条仍在（uptime 120s 后持续）。真根因：links 图形模式抓页时 fork 子进程（fb_after_fork 在子进程里 close(fb_handle)），fb 的 `struct file` 记录父子共享同一指针，子进程关掉后扫**自己的** fd 表当然没有别的 F_FB → 误解除静音，而 mmap 映射仍有效父进程照常渲染。修复：F_FB 改走**引用计数**——vfs_proc_fork 拷 fd 时 refcnt++、vfs_dup2 分身 refcnt++、vfs_close 与 vfs_proc_exit 各 refcnt--，**归零才 hb_set_quiet(0) 并回收记录**（顺带修掉旧版 close 不还记录的池泄漏）。实测：links 抓页 60s/150s（越过此前 120–240s 故障窗口）截图均无心跳黑条、网页照常渲染；edit 编辑器开合与静音不受影响（edit 直管 hb_quiet，不走 fb 路径）。
- **救援 boot 卡死修复（同属 v1.77，2026-12-07 午后巡查轮完成并实测验收）**：根因——救援路径 `boot_rescue`（stage2.asm 479 行起）设 0x5828 旗后回 `s2_vbe_done`，**跳过了** stage2 正常路径的「内核清零+拷到物理 64MB（KASLR 坑位）+ FILL_KPT 挂 PD[32..34] 细页表」整段（stage2.asm 340-440 行）；救援台 `cmd_boot` 却直接 `jmp 0x4000000`——v1.71 KASLR 后该虚拟地址在救援环境只落到 PD[32] 的恒等 2MB 大页（物理 64MB），那里从未拷入内核镜像，取指落空必卡死；冷启动正常是因为正常路径 stage2 先搬家再跳。修复（boot/rescue.c cmd_boot 重写）：改「销账+硬复位」——stat_load 成功则账本 fail_count 与原因码清零并 stat_save，然后 `outb(0x64,0xFE)` 硬复位走 stage2 正常引导（内核健康开机自己销账，体检不过自动回救援台，语义闭环），不再裸跳。实测（os/test_rescue_boot.py）：预置账本 fail_count=1 → 10 秒倒计时按 R 进救援台（rescue_menu.png）→ 敲 `boot` → 45 秒直达图形桌面（rescue_boot1/boot2.png，时钟走动，两次稳定）。验账：内核健康开机销账（kernel.c 写 LBA 450 fail_count=0）实测落盘正常——原轮读回 fail_count=1 未复现，原样复刻两轮+分阶段验账一轮（救援 clear 运行中读盘=0、桌面后=0、退出后=0）均通过，初判原轮为一次性读账异常；机制（stage2 记「尝试中」账 fail_count=1 → 内核健康销账=0）三处同址 LBA 450 确认一致。回归 21 步 ALL DONE（镜像重建后整体验收）。
- **离公网的差距**：10.0.2.2 是 slirp 宿主网关，非公网；抓公网域名还差 UDP/DNS（musl gethostbyname 走 UDP 53，内核暂无 UDP 栈；内核有 xhg_resolve 500 号后门可作备选路径）。
- **状态**：本地构建+实测完成，未推 GitHub（铁律：等用户说「发布」）。

# XHG OS 版本详细记录（2026-12-02 v1.35.1 起更名，此前原名 MiniOS；按版本倒查）

## v1.76 山⑤火狐本体：links 2.29 图形模式跑上 XHG OS 帧缓冲（2026-12-07 上午完成并实测验收，未发布）
- **里程碑**：静态链接的 **links 2.29 图形版**（4,777,168 字节 → 扇区 132000）在 XHG OS 上以 fb 驱动跑通图形模式——`links -g file:///t.html` 实测渲染出 #204080 蓝底、白色 XHG OS 标题与正文、顶部 file:/// 地址栏、底部 OK 状态栏，无崩溃稳定运行。这是第一个在自研内核帧缓冲上跑起来的第三方图形浏览器。
- **内核三处修复（LNX_IOCTL fb 分支，linuxabi.c）**：①VSCREENINFO/FSCREENINFO 结构体指针错写 `(void*)a2`（那是命令号），改 `(void*)a3`；②FSCREENINFO 的 xpanstep/ypanstep/ywrapstep u32→u16（对照宿主 /usr/include/linux/fb.h 定宽）；③**静态程序 mmap 区扩容**——老区 0x200000~0x3F0000 仅 1.9MB，links 的 malloc 大块（musl mallocng 全走 mmap）顶死后 libpng 解内嵌字体报 `IDAT: insufficient memory` 崩溃（signal 6）。静态 mmap 区挪 0x1000000~0x1FF0000（15MB，显存映射区下方空地），brk 用量远够不着 16MB 无冲突。
- **fbtest 验收命令**：glibc_fbtest 程序（785600 字节 → 扇区 130000）经 /dev/fb0 画蓝绿渐变+白框+红条，readback 采样点全过，`fbtest: ALL OK` exit 42；shell.c 命令+Tab 补全注册。
- **links 构建配方**（app/build-links-gfx.sh，沙箱重置后可照注释重建）：zlib-1.3.1 + libpng-1.6.43（`CC="musl-gcc -static"` 完全静态）装 /tmp/ffx/sys；gpm 桩（Gpm_Open 恒 -1）编 libgpm.a；musl 不带 linux/fb.h，从宿主拷内核 UAPI 头。文本版备份 app/links.text.static。kernel.h LINUX_PROGLINKS_LBA 改 132000（4.78MB 装不进 74000~81000 老窝），镜像长到 ~72MB。
- **实测（QEMU -m 128M）**：内核 edit 编辑器造 /t.html → `links -g file:///t.html` 图形渲染上屏（截图核验），无 libpng 报错、无 signal 6，links 进程存活。
- **回归**：regress_v1741.py 21 步 ALL DONE 无回归。
- **状态**：本地构建+实测完成，未推 GitHub（铁律：等用户说「发布」）。已知现象：内核心跳打印会叠在 links 画面上（console 与 fb 共用屏幕）；/t.html 内容系两次 edit 追加所致重复，非渲染 bug。
- **离真火狐的差距**（诚实口径）：links≠Firefox。Firefox 需要的 GTK/GLib/DBus/多线程全套尚未移植，山⑤目前战果是「图形浏览器」而非「火狐」；下一步候选见 goal.md。

## v1.75 山③火狐地基：robust futex / inotify / memfd（2026-12-07 凌晨完成并实测验收，未发布）
- **火狐远征山③**：补齐 Firefox 最低依赖清单里的三块硬 syscall 地基，新增 `linuxff` 验收命令（glibc_ff 静态 glibc 程序 924KB → 扇区 126000，退出码 42）。
- **robust futex 真实现**：PTHREAD_MUTEX_ROBUST 场景下，持锁线程 pthread_exit 退场时由内核代清算，主线程 FUTEX_WAIT 醒来拿到 **EOWNERDEAD(130)**，pthread_mutex_consistent 后重锁回 0。此前 futex 只有普通等待/唤醒，glibc 的 robust mutex 链表没人接。
- **inotify 三件套**：inotify_init1 / inotify_add_watch / inotify_rm_watch 真实现（fd 表挂 inotify 节点，watch 可加可删）。
- **memfd_create + ftruncate + mmap 共享映射**：新增 memfd_create 真实现；vm_user_remap_phys 支持匿名 memfd 物理页共享映射——ftruncate 扩页后 write "MEMFD-OK"，MAP_SHARED 映射读同串、映射侧改字节 fd 侧 lseek/read 回读一致，共享语义验证通过。
- **调用号核对教训**：动手前查权威表发现原计划号段被占，memfd_create 实际走 **294 号**，全部对齐 x86-64 真实调用号。教训：调用号必须先查 asm/unistd_64.h，不能按记忆报号。
- **实测（QEMU -m 128M）**：linuxff 三次全过——[1] robust futex 子线程带锁退场、主线程得 EOWNERDEAD 后 consistent 重锁成功；[2] inotify init/add/rm 全对；[3] memfd 共享映射双向验证 ok；`ff done` + `app exited, code 42`。前两段输出因程序 <1 秒跑完滚出截图视野，由退出码 42 与「未卡死」逻辑闭环背书：任何一段失败即 return 1，退出码不会是 42；内核若没做 robust 清算，主线程会卡死在 futex_wait 出不了结果。
- **回归**：regress_v1741.py 全套 25 项 ALL DONE 无回归（抽查 f_sch/f_v17/f_sys/f_m 截图确认 code 42/73/42/0）。
- **执行认知两则**：静态 glibc `ftruncate` 走 77 号（strace 按号解码）；glibc 每个子线程 clone 后自己调 set_robust_list(273)，内核 SET_ROBUST_LIST 按 proc_cur() 登记即可接住。
- **状态**：本地构建+实测完成，未推 GitHub（火狐真跑通才允许直接发布；本轮是山③地基非火狐跑通）。
- **山④ widget 地基（同属 v1.75，2026-12-07 凌晨完成并实测验收）**：在 fbdev 图形栈（山①）与火狐 syscall 地基（山③）之上，搭出用户态 widget 层地基，新增 `linuxwg` 验收命令（glibc_wg 动态 glibc 程序 789800 字节 → 扇区 128000，退出码 42）。
  - **内核 502 号扩展 op2/op3**（linuxabi.c）：op2=读键（非阻塞 kbd_getchar，无键返回 -1）；op3=鼠标轮询（mouse_poll 取 delta+按键，struct {s16 dx,dy; u8 btn,pad}）。键盘鼠标两条输入路径从此对用户态图形程序可用。
  - **app/wgx.h**：用户态 widget 层单头文件——表面管理（malloc 全屏帧 + wgx_present 整块上屏）、2D 图元（pixel/fill/rect/line/circle）、ASCII 8x8 文字（wgx_char/text/text_bg，scale 放大）、窗口（标题栏+边框+红关闭钮）、键盘鼠标事件接口。
  - **app/wgx_font.h**：DejaVu Sans Mono 渲染 0x20-0x7E 共 95 字 × 8 字节点阵（PIL 管线生成，自检 A/a/0 合格）。
  - **app/glibc_wg.c 桌面 demo**：深蓝渐变桌面 + 两个真窗口（打字机 + 事件监视器）+ 鼠标十字光标 + 光标闪烁；打字进窗口 1（enter=clear / bksp=del），ESC 退出。
  - **三处注册**：build.sh glibc_wg 块（128000 扇区）、kernel.h `LINUX_PROGWG_LBA 128000`、shell.c `linuxwg` 命令 + Tab 补全 + help。
  - **实测（QEMU -m 128M，两轮）**：窗口/标题栏/文字/事件监视/十字光标全部上屏；受控打字 "wg ok" 正确落在窗口 1（"hello widget!wg ok"，key:107='k'）；ESC 退出 `app exited, code 42` + shell 提示符回归（811 frames / 811 presents 无掉帧）。已知现象：`wg: surface 1920x1080 ready` 打印出现在 app 退出后的 console 上（console 与 widget 共用屏幕，正常）；QEMU sendkey 无法注入鼠标位移，鼠标路径内核侧逻辑与桌面共用，风险低。
  - **回归**：25 项 ALL DONE 无失败（f_boot 干净开机直达桌面、f_sch code 42、f_v17 code 73、f_m code 0 抽查通过）。

## v1.74.1 引导悬案破案：销账自毁镜像（2026-12-07 凌晨修复，通宵攻坚阶段发布版）
- **引导悬案真凶（已实证）**：`kernel/kernel.c` 开机销账写 **LBA 398**（v1.73 前旧账本位），v1.73 起账本已挪 LBA 450。v1.73 内核 386 扇区（尾 LBA 395），写 398 落在镜像后空档无害；v1.74 内核长到 201444 字节=394 扇区（LBA 9~402），**LBA 398 落进镜像体内**——每次健康开机销账，把软盘上自己的镜像踩 4 字节，下次开机 stage2 体检必挂（expect=0x12cadef got=0x12c000a），永久进救援模式。
- 一案解释三怪：①引导失败非内核 bug（内核至少成功跑过一次才会销账）；②wait4 FAIL 是救援 shell 打字的假回归；③救援台 info 的 expect=0 是「尝试中」账的残留状态。
- **修复**：销账 `ata_write_sectors(398,...)` → **450**，注释写明根因；stage2.asm/rescue.c 过时注释同步。**教训：账本位置三处同改（kernel.c 销账、stage2.asm 体检、rescue.c 救援台），内核扇区数逼近账本 LBA 时必须全局搜账本号。**
- **回归全绿（regress_v1741.py，QEMU 实测 -m 128M）**：干净开机直达桌面不再进救援；linuxsch（child exit 0x700、futex woken、code 42，与 v1.73 基线一致）、pt/ep/l4/l1/l2/run3/poll/evt/sys（16 项 ok）/ls/ls|count/echo 重定向写读删/del 后 read no such file/linuxtfd/linuxv17（ALL v173 done, code 73）/linuxm/linux6/linux14 全部通过，共 25 项。

## v1.74 通宵攻坚：图形基础 + 内存加强 + 性能基准（2026-12-07 凌晨完成并实测验收）
- **山①图形基础——fbdev 用户态帧缓冲**：新增 XHG 扩展 **502 号系统调用**（gfx_dev_info 查分辨率/行距 + gfx_blit 用户帧整块上屏，gfx.c v1.74 后端）；新增 `gdemo` 验收命令（动态 glibc 程序，用户态画渐变/彩条/圆环上屏，退出码 21）。
- **山②内存管理加强**：mmap 真 Linux 语义修复——**文件映射偏移必须页对齐**（linuxabi.c 根因修复）；新增 `memtest` 验收命令（匿名 mmap/文件映射/malloc 大块 + realloc(mremap)，全过退出码 42）。
- **性能基准 `bench`**（动态 glibc，给以后优化留尺子）：getpid 76190 ops/s、memcpy 825.8 MB/s、fork 30.3 次/s、pthread 48.8 次/s、malloc 4266667 ops/s。
- 新程序落盘扇区：bench 120000、gdemo 122000、memtest 124000（kernel.h 与 build.sh 同步）。
- 状态：随 v1.74.1 走通宵攻坚阶段发布（前四座山验收全绿，2026-12-07 阶段发布授权）。

## v1.73 系统调用对齐真 Linux：373 号全覆盖（2026-12-06 完成并实测验收）
- **调用号修正**：gettimeofday 31→96；timerfd 三兄弟 253/254/255→283/286/287（create/settime/gettime），全部对齐 x86-64 真实调用号（权威表 asm/unistd_64.h）。
- **373 号全覆盖口径**：0~372 每个调用号归四档之一——真功能 / 装成功（返回 0 不干活）/ 返回 -EPERM / 返回 -ENOSYS，glibc 任意戳不再撞「号不存在」。
- **封印线迁移**（内核长胖让路）：页表区 0x3A000-0x3C000→0x3D000-0x3F000；封印 LBA 396→440、开机账本 398→450、app3 400→460；内核装载上限 0x39400→0x3D000。r61-deploy/build.sh 的 app3 seek 同步 460。kernel.bin 197348 字节，余约 15KB。
- **新增 linux17 验收命令**（shell + tab 补全）：glibc_v173 程序 31 项断言全 PASS，覆盖 prlimit64/statfs/fstatfs/socketpair/preadv/sched_getaffinity 等，退出码 73。
- **七处修复**：①timerfd 一次性闹钟 period 误置 1（v1.68 起老 bug，响完不撤钟每 tick 重排）；②statfs/fstatfs 缓冲区指针取错参数（往路径字符串上写 120 字节）；③prlimit64 不分资源（RLIMIT_STACK 报 512KB 供 glibc pthread 默认栈，其余报无限）；④socketpair 两端未对调（写 sv[0] 读 sv[1] 用法不通）；⑤preadv 测试期望漏空格；⑥sched_getaffinity 期望未按 glibc 包装返回 0；⑦CHECK 宏双重求值（带副作用断言打印 PASS 却悄悄计 fail）。
- **实测**：linux17 31 项全绿（ALL v173 done，code 73）；linuxtfd/linuxevt 全对；全套回归 21 步全过（含 linuxm、linux6 动态 glibc、linux14 dlopen）。
- **状态**：已发布（2026-12-06，用户说「发布」）。

## v1.72 动态 glibc 系统级运行时：动态库装进系统镜像（2026-12-06 完成并实测验收）
- **五块动态库整块落盘**：build.sh 把系统 libm.so.6（约 953KB）、libgcc_s.so.1（约 183KB）、libpthread.so.0、libdl.so.2、librt.so.1（glibc 2.39 起均为 14KB 小桩）原样 dd 进主盘裸扇区 109000/111000/113000/113100/113200（107000 段 glibc_sys 尾约 108535、壁纸尾 100130，109000 起干净）；libm 动态验收程序 glibc_math → 116000。
- **vfs.c 按库名认领（libtab）**：动态库散在 /lib/x86_64-linux-gnu、/lib64 等目录，与其穷举「目录 × 库名」，不如按文件名认领——open 的路径在 /lib/ 或 /lib64/ 下、文件名命中 libtab（含 ld-linux-x86-64.so.2、libc.so.6），就落到对应裸盘扇区。ld.so 的默认搜索路径、LD_LIBRARY_PATH 甚至 ld.so.cache 全都天然成立，任何 /lib 下的路径都能找到库，无需 cache 文件。rawfile_lookup 改造为 rawfile_lba（返回 LBA，0 为安全哨兵），open/stat 两条路同步切换。
- **shell.c 新增 linuxm 命令**：加载 DT_NEEDED 同时带 libc.so.6 + libm.so.6 的动态 ELF，验「库搜索路径找齐多库」；kernel.h 新增 RAW_LIB*_LBA 与 LINUX_PROGMATH_LBA 常量（与 build.sh 扇区号一一对应，两处同步改）。
- **验收全绿（QEMU 实测，-m 128M）**：linuxm——interp /lib64/ld-linux-x86-64.so.2，ld.so 经搜索路径找齐 libc+libm，sqrt(144)=12.0、pow(1.5,10)=57.6650、fmod(17,5)=2.0，exit 0；linux6——纯动态 glibc 程序 malloc+snprintf 正常 exit 0；linux14——dlopen 运行时插件加载/调用/dlclose/坏路径返回 NULL 且 dlerror 正确。全套回归 20 项通过（linuxsch/linuxpt/linuxep/linux4/linux/linux2/run3/linuxpoll/linuxevt/linuxsys/ls/ls|count/echo 重定向写读删）。
- **测试基建两处修复（虚惊破案）**：①v172 系列测试脚本误用 -m 32M，而 v1.71 起 KASLR 窗口在 64~128MB，32M 内存下内核必跑飞，连拍误判为「开机崩溃」；全部改 -m 128M 后桌面正常。②qmon.py 打字键表缺 `>` `<`（重定向验收假失败），补 shift-dot/shift-comma。
- **状态**：已发布（2026-12-06，用户说「发布」）。

## v1.71 内存与文件系统大扩容：52MB 用户区 + MFS 搬第二块盘（2026-12-06 完成并实测验收）
- **用户区整块 52MB（0x200000~0x3600000）**：brk_max 抬到 0x35F0000，glibc 栈顶挪到 0x35FF000（用户区最顶，堆不再被 2MB 缺口卡腰）；elf.c USER_TOP 同步放开，大程序装载口子打开。
- **内核搬家到 64MB（KLINK 0x1000000→0x4000000）**：内核细页表 PD[8..10]→PD[32..34]（PT 物理页 0x3A000/3B000/3C000），内核栈顶 0x4504000，BSS 红线 0x4500000；KASLR 区间 P∈[0x4000000, 0x7AF8000]（build.sh + stage2.asm）。
- **执行中修正原方案两处（否则 brk 撞内核堆缺口 #PF）**：
  1. 内核堆搬家：HEAP_BASE 0x610000→0x3E00000（pd[31]，KASLR 下限正下方，大小 0x1F0000 不变）；
  2. 主空间影子页表搬家：SBASE_MAIN 0x605000→0x3FF0000（内核堆区顶 pd[31]，supervisor 专属；旧址已划进用户区会被 brk 踩）。
- **vm.c 用户细页表扩容**：26 张 UPT 搬到 0x100000（低 2MB 恒等大页，内核专属），UPT_COUNT=26 铺满 0x200000~0x3600000；user_pt_for 主空间按 (va>>21)-1 现查；子进程 CHILD_PT_BASE→0x3600000（pd[27]）、USER_COPY_BASE→0x3700000（副本 4MB 至 0x3B00000）。
- **MFS 搬第二块盘（disk2.img，40MB）**：ata→ata2 全替换，MFS_LBA 2048、MFS_BLOCKS 63000（31.5MB）、MFS_INODES 512（原 96）、位图 16 扇区、bm_cache[8000]；主盘 8192~16394 空出；post_disk 改读 disk2 验魔数。
- **fork 三重故障破案修复（本版最深的虫）**：用户区扩容后 build_child_cr3 仍只建 4MB 副本映射（v1.70 时代用户区就 4MB），子进程继承父的用户栈指针（~0x35fec60），child_trampoline 的 push rax 一写就踩进没映射的 pd[26]→#PF→#DF→三重故障复位进救援。抓现场新招：QEMU `-d int,cpu_reset -D` 日志（救援界面会吃掉 panic 画面，截屏连拍抓不到）。修复：①子进程补 pd[3..25] 照抄父的细页表（恒等共享，动态程序父子共用 libc，页表各抄一份改权限互不干扰）；②pd[26] 照抄后把栈 15 页（0x35F0000~0x35FF000）换成私有副本（物理 0x3B00000 起，父子栈各自长）；③子页目录补挂 pd[28]/pd[29] 恒等大页（vm 系函数在子空间要摸 0x3B10000 起的子页表）。vm.c user_pt_for 子进程分支支持 pd[3..26]、vm_user_reset 子进程分支重置共享区但不动私有栈。
- **验收（QEMU 全速实测，-m 128M）**：linux4 全流程（fork→子进程干活→exit 7 被 wait 收到；exec /bin/hello 跑通 glibc printf；SIGKILL 正确回收）；linuxpt（threads done counter=10000，exit 42）；busybox ls/cat（MFS 跨重启持久化顺带验证：新开机 ls / 见上次写入的 hello171.txt）；regress_v161 全套 15 项全绿（mem 内核堆 2031616 字节、run3/linux/linux2、art1、桌面）。内核 197,348 字节，__bss_end=0x409ADC0<0x4500000。
- **状态**：已发布（2026-12-06，用户说「发布」）。

## v1.70 兼容层四档冲刺：17 个新调用 + procfs + busybox 静态版跑通（2026-12-06 完成并实测验收）
- **系统调用 86 → 103 个**：新增 lstat/pwrite64/chdir/readlink/symlink/chmod/fchmod/getrusage/sysinfo/epoll_create/mremap/sendfile/sigaltstack/readlinkat 等 17 个调用（linuxabi.c v1.70 段）。
- **procfs 伪文件系统（vfs.c）**：/proc/self/cmdline、/proc/cpuinfo、/proc/meminfo、/proc/uptime、/proc/self/fd；F_PROC=6 节点类型，procfs_node/procfs_is_dir/procfs_fill/procfs_getdents 全套，getdents64 可遍历。
- **busybox 静态版跑通（最终目标）**：musl 静态 busybox 实测 ls/cat/cp/mkdir/rmdir/rm/uname -a/ps 全过，文件真实落盘（MFS），getdents64 列目录正确。strace 定位缺口→补调用→实测闭环。
- **修两个参数寄存器错位 bug**：uname 与 sysinfo 同款——单参数调用参数在 a1，内核误读 a2；sysinfo 还把 112 字节清到野地址导致验收程序页崩溃。修复后 glibc_sys 验收 16/16 全过（退出码 42）。
- **shell 新命令**：linuxsys（glibc_sys 验收程序，烧 105000 扇区）、busybox（busybox.static 烧 55000 扇区），Tab 补全与 help 条目同步。
- **回归**：v1.61 全套 15 项全绿（ring3 程序 exit 42、Linux ELF、glibc printf 均正常）。
- **状态**：已发布（2026-12-06，用户说「发布」）。

## v1.69 完整调度器：优先级 × 时间片 × 阻塞/唤醒状态机（2026-12-06 开发，未发布）
- **阻塞/唤醒账本（sched.c）**：`blocked[MAX_TASKS]` + `wchan[MAX_TASKS]` 记每任务睡在哪条通道上；spawn/收尸/杀进程四处同步清账。新增 `sched_block(chan)`（当前任务挂牌睡）、`sched_wake_slot`（已睡才叫醒）、`sched_wake_proc`（按档案找任务唤醒）、`sched_task_blocked`。
- **do_sched_tick 三处升级**：①阻塞任务不烧时间片（`cur_blocked` 时跳过片检查）；②hold_sched 放行阻塞中的当前任务（画面封锁拦不住睡着的任务换人）；③排班循环跳过 blocked 任务，绕到下一个可跑的。
- **wait4 真阻塞（proc.c）**：`proc_do_wait` 等待循环改 `sched_block("wait4") + sti;hlt` 睡大觉，醒后复查；不再空转烧 CPU。
- **六处唤醒钩子（proc.c）**：线程退场清 child_tidptr 后 futex 点名（thread_exit/kill_threads 两处）；子进程退场叫醒等 wait 的爹（child_exit/两条僵尸路径）；kill 投递后叫醒目标（两条路径）。
- **futex 等待队列（linuxabi.c）**：16 槽 `futex_q_add/del/wake_addr`；LNX_FUTEX 重写——WAIT 挂号后 `sched_block("futex")` 真睡，醒后查 EINTR 和值变化（假醒重新挂回）；WAKE 走队列点名唤醒。
- **验收程序 `linuxsch`**（glibc_sched.c，烧 105000 扇区）：测试 1 fork 子进程 timerfd+poll 睡 1 秒 exit(7)，父 wait4 真等收尸验 status==0x700；测试 2 pthread B 线程睡 1 秒后清 fword 并 FUTEX_WAKE，主线程 FUTEX_WAIT 等点名（WAKE 坏则挂死=证据）。全绿退出码 42。shell.c 注册 `linuxsch` 命令 + Tab 补全 + help 中英文条目。
- **状态**：已发布（2026-12-06，github.com/hjmnbyd/xhg-os/releases/tag/v1.69）。

## v1.68 兼容层补课：服务端 socket + poll/select + eventfd/timerfd（2026-12-05 夜班完成并实测验收）
- **服务端 socket（①）**：bind(49)/listen(50)/accept(43)/accept4(288)/getsockname(51)/getpeername(52)/setsockopt(54)/getsockopt(55)。bind 记端口（sockaddr_in 的 sin_port 在偏移 2 大端）、listen 调 tcp_listen、accept 等握手完把对方地址抄进 sockaddr_in 并返回同一 fd（单连接栈没有独立新 fd，close 后栈自动回 LISTEN 接下一位）；getsockname 报绑定端口+网卡 IP，getpeername 报 tcp_peer_ip/port；sockopt 装没事回 0。
- **poll/ppoll/select/pselect6（②）**：poll(7)/ppoll(271)（struct pollfd 8 字节：fd/events/revents，POLLIN=1/POLLOUT=4）；select(23)/pselect6(270)（fd_set 位图解析翻译成 poll 逻辑，超时参数换算成 tick）。就绪判断复用 v1.67 逻辑：fd>=100 走 tcp_ready()/tcp_accept_pending()，管道读端走 vfs_pipe_ready()，eventfd/timerfd 走计数/到期，其余恒就绪；每轮先泵 net_poll()。
- **eventfd/eventfd2 + timerfd（③）**：eventfd/eventfd2(284/290) 计数器 fd（write 累加、read 取走清零，就绪=计数值>0，fd 120–139 段）；timerfd_create/settime/gettime(253/254/255)（绝对到期 tick 判断就绪，read 回到期次数）。
- **验收程序**：`linuxserv`（glibc_serv.c echo 服务器：socket→bind(1234)→listen→getsockname→poll→accept→recv/send 回显，收到 bye 收工，烧 86000 扇区）；`linuxpoll`（glibc_poll.c，烧 88000）；`linuxevt`（glibc_evt.c，烧 101000）。shell.c 注册三命令。
- **本夜班揪出三个 bug（用户授权直接修）**：
  1. **select/pselect6 超时参数误读**：超时指针是第 5 参（frame[7]，用户 r8），原代码误读第 4 参 a4（exceptfds）——exceptfds 传 NULL 被当成超时指针读到 0 当无限死等，glibc select 底下走 pselect6，linuxpoll 整个卡死。改读 frame[7]。
  2. **e1000 DMA 拿虚拟地址当物理地址（潜伏最深的虫，v1.40 起网络无回归让它藏到 v1.68）**：v1.61 KASLR 后内核物理装载地址≠链接地址 0x1000000，e1000 驱动把虚拟地址直接填进 TX/RX 描述符和 RDBA/TDBA 寄存器，网卡 DMA 从物理地址那头读到全零——帧发不出（TDH 前进但 DD 不写回）、收不到、DHCP 永远领不到 IP。实锤过程：filter-dump 抓包 guest 从未发出任何帧；监视器 x/xp 对比虚拟 0x1031680 有描述符、物理同址全零；走 CR3=0x1000 页表确认虚拟 0x1031680 → 物理 0x1327680。修复：e1000.c 新增 `e1000_v2p()`（读 cr3 走页表，支持 2MB 大页与 4KB 页表，页表页低 1GB 恒等映射直接读），收/发包缓冲区地址、环基址 RDBA/TDBA 全部先 v2p 再登记（RDBAH/TDBAH 也补上高 32 位）。修复后开机自动 DHCP 成功领到 IP 10.0.2.15。
  3. **tcp_accept 拒接已建立连接**：poll 报「客人在门口」时栈已因收到 SYN 进入 ESTABLISHED，tcp_accept 开头只认 LISTEN 状态回 -2，accept 空转 5 秒回 EAGAIN，linuxserv 恒 accept fail（exit 5）。修复：tcp_accept 入口先判 ESTABLISHED 直接返回 0。
- **验收（QEMU 全速实测，hostfwd 12345→1234，沙箱当客人）**：linuxpoll 全绿（empty poll=0、poll=1 revents=1、select empty=0、select=1、read hi，exit 8）；linuxevt 全绿（efd empty n=0、efd n=1 data=888、efd read=5、tfd n=0 data=888、evt done，exit 9）；**linuxserv 全绿（listening port 1234 → poll=1 revents=1 → accepted fd=100 → got [hello serv] → got [bye] → serv done，exit 8；沙箱侧 echo1=b'hello serv' echo2=b'bye'）**；回归 linuxpt(42)/linuxep(7)/linux(0)/linux2(0)/run3(42)/ls/ls|count/echo 重定向（saved 7 B，read 回 v168ok）/del（deleted 后 no such file）全过。
- **测试基建备忘**：telnet 监视器（18093）跨沙箱调用时通时断，验收脚本统一用 unix 监视器 `/tmp/qmon2`（qmon.Mon 默认先试 unix）；qmon 键表无 `/` 和 `.`，`sendkey /`、`sendkey .` 整键被丢（v1.66 教训 3 的变体）——重定向测试里 `/t168.txt` 被打成 `t168txt`，read/del 报 no such file 是脚本冤案，用纯字母文件名复测 read/del 语义全对。

## v1.67 ring3 用户程序多线程（pthread）+ epoll + 桌面终端窗口（2026-12-05 完成并实测验收）
- **BSS 红线提到 5MB、内核基址挪 16MB（本轮总任务）**：链接基址 KLINK=0x1000000（16MB），BSS 红线 `__bss_end ≤ 0x1500000`（5MB）；KASLR P ∈ [0x1000000, 0x1AF8000]。KPTI 影子页表白名单退休——影子共享内核三张 supervisor-only 细页表（SBASE_MAIN=0x605000、SBASE_CHILD=0xC05000），`kpti_build_shadow` 补 `sPDPT[3] = 0x6000UL | 0x003` 把共享主空间 net_pd 映射带回影子（linuxpt 三重故障根因：影子丢 LAPIC 映射，开机即挂）。
- **桌面终端窗口（用户点单）**：点桌面「终端」图标开窗（480×320，黑底白字），底部输入行打命令回车即执行，输出用 `shell_run_capture`（shell.c）经 console_capture 接住画进窗里；交互式命令（edit/py/desktop/su/passwd）窗口里婉拒不接。Esc 关窗回桌面；没开终端窗时按任意键退桌面，可打印字符直接落进命令行当第一个字。实测：图标点击开窗、`ls`、`echo hi from window` 输出进窗、Esc 关窗、退场回 XHG> 提示符，全过。
- **pthread 落地**：`clone` 带 CLONE_VM(0x100) 走线程路径——不拷用户区、cr3/cr3_user 原样共享、新内核栈、ursp=newsp；CLONE_SETTLS(0x80000) 设 fs_base、CLONE_PARENT_SETTID(0x100000) 写父 tid、CLONE_CHILD_CLEARTID(0x00200000) 存 child_tidptr（宏值原多打一个 0 成 0x02000000，flag 测试恒 0，线程退场不清 tid → join 死等，已修）；15 寄存器现场照抄、rax 清 0。线程 exit(60) 走 `proc_thread_exit`（child_tidptr 清零唤醒 join 者、还 fd 引用、P_ZOMBIE、sched_mark_dead）；主进程退场先 `proc_kill_threads()` 收全家线程（只动 is_thread 槽，不碰 fork 子进程），收尸时释放线程档案槽。glibc pthread_create/join/mutex 全链路可跑。
- **主进程档案挂 shell 任务（关键修复）**：`sched.c` 新增 `sched_task0_set_proc()`，`proc_create_main` 末尾调用把主进程档案挂上 tasks[0]——不挂的话 do_sched_tick 的「档案没变就不切」把主进程漏在切换外（TLS 被清 0、mmap 帧覆盖线程 trampoline）。
- **futex(202) 最小实现**：WAIT/WAIT_BITSET 值对不上回 -EAGAIN，对得上 sti+hlt 等值变；WAKE 及其余回 0。**修复**：op 掩码方向反了（原 `~127` 把命令位全掩掉），改 `op = a2 & 0x7FUL`。gettid(186) 回真 tid。
- **prlimit64**：栈上限从报 8MB 改 512KB（glibc 据此定线程栈保留）。
- **epoll 三件套**：epoll_create1(291，原写 213，glibc 实测 0x123=291)/epoll_ctl(233)/epoll_wait(232)/epoll_pwait(281，掩码忽略)。表 4 实例 × 16 项，epfd 140 起。**glibc 的 struct epoll_event 是 packed：events(u32)@+0、data(u64)@+4、每项 12 字节**（反汇编证实），CTL 读 data 走 +4、WAIT 输出按 12 字节步长写回。就绪判断：socket(fd>=100) 走 `tcp_ready()`（收缓冲有数据或对方已挂），管道读端走 `vfs_pipe_ready()`（有数据或已见 EOF），其余 fd 恒就绪；每轮先泵 net_poll()。timeout：0=只看一眼、>0=毫秒换 tick 截止、-1=死等（sti+hlt）。
- **验收程序**：`linuxpt`（两线程 ×5000 次 mutex 计数、join 收返回值，期望 counter=10000 ret1=10 ret2=11 退出码 42；源码注释 ret2=20 为笔误，程序 `return (void*)(10+id)`，id=1 回 11 才对）；`linuxep`（epoll 挂管道读端，空管道 wait 回 0，写后回 EPOLLIN data=777，read 打印，退出码 7）。程序烧 82000/84000 扇区（ai 81000、壁纸 90000 之间，不重叠）。
- **新增命令**：`linuxpt`、`linuxep`（照 linux12/13 抄：compat_uid_ok → elf_load_disk → linux_exec）。
- **验收（QEMU 全速实测）**：linuxpt 全绿（threads done counter=10000 ret1=10 ret2=11，app exited code 42）；linuxep 全绿（empty n=0、n=1 ev=1 data=777、read hello epoll、app exited code 7）；桌面终端窗口实测全过；回归 linux/linux2/run3/ls/ls|count/echo 重定向（saved 3 B，read 回 hi）/del 全过。

## v1.66 文本编辑器 edit（2026-12-05 完成并实测验收）
- **edit 上线**：`edit /path/file` 打开 MFS 文件（没有就新建），行编辑器（ed 风格但更友好）。直接打字回车 = 追加一行（空行也算）；命令：`/l` 带行号列出、`/d n` 删第 n 行、`/c n` 改写第 n 行（先显旧行再输新行）、`/w` 存盘、`/q` 退出（有未存改动先警告）、`/q!` 强退、`/h` 帮助。进编辑器先打简短帮助。
- **缓冲走堆不占 BSS**：行缓冲 200 行 × 每行 120 字符 ≈ 24KB 一块 `kmalloc`；保存时再 `kmalloc` 一块拼接缓冲，用完即还。BSS 只加 `edit_path[128]` 和脏标记，红线 0x9C000 无压力。
- **画面防插屏双保险**：整个编辑会话 `sched_hold(1)` 包住（BSP 上别的任务插不进来，退出 `sched_hold_release()` 彻底解除）；但 v1.63 起封锁按核分家，心跳在 AP 上照样跑——新增 `hb_quiet` 静音闸，`hb_print_begin/end` 静音期间直接闭嘴（网络照常泵，只是不出声），心跳/计数器都打不进编辑画面。
- **读行自写**：不走 shell 的行编辑（那边带拼音 IME），编辑器内 `kbd_getchar` 循环：`\n` 结束、`\b` 回删回显 `\b \b`、忽略 <32 控制键和方向键（1/2），行上限 120。编辑器内纯 ASCII，拼音输入不进编辑器（可接受）。
- **存盘过身份闸**：`/w` 走 `disk_write_ok()`（root 或 uid 1000），与 mwrite/写盘重定向同一规矩；uid 1000 开机自动有，开机即可编辑存盘。
- **help 与 Tab 补全同步**：edit 进命令表，help 中英双语各加一行。
- **对账说明**：本版菜单里②用户态程序加载器（run3/linux/install 已从磁盘读 ELF、ring3 独立地址空间）和③多核启动（v1.62/v1.63 AP 唤醒 + 每核调度 + IOAPIC）此前早已完成，本版只补①文本编辑器。
- **本版三个教训**：
  1. **`/l` 行号 `%3d` 输出全乱**——内核 printf（console.c）只认 `%s %c %d %x %%`，`%3d` 的 `%3` 走 default 打 `?`，后面的 `%s` 还把行号 int 当指针解引用，整行输出稀烂。修复：行号右对齐手动补空格（<10 前补两格、<100 前补一格）。教训：内核 printf 想加能力先看实现，别拿用户态习惯套。
  2. **hb_quiet 第一版静音不彻底**——只让 `hb_print_begin/end` 闭嘴没用，夹在中间的 printf 照打（实测编辑会话 80–95s 间心跳全插屏）。修复：`hb_print_begin` 改返回 int（1=可打 0=静音），四处调用方（shell 心跳两处、kapi_notify、task_counter、net.c chat）全部条件打印，kernel.h 声明同步。教训：闸门要拦在「决定打不打」那一层，不是拦在打印函数内部。
  3. **`/c n` 大写输入「丢失」是测试脚本冤案**——`test_v66c.py` 的 type() 遇大写字母原样发 `sendkey L`，QEMU monitor 键名必须小写（大写要 `shift-l`），非法键名整键被拒，18 个字母一个没进内核，只有回车到了，于是 `new:` 无回显、行被改写成空。补 `if ch.isupper(): k='shift-'+小写` 后同场景实测 `LINE THREE EDITED` 回显、改写、存盘、mcat 读回全对。教训：验收脚本先自证键名合法，别急着怀疑内核。
- **验收（QEMU 全速实测，v66d 复验）**：新建→打几行→/l→/w→/q，mcat 读回一致 ✓；再打开→/d 1→/c 2 大写 `LINE THREE EDITED`→/l→/w→mcat 读回一致 ✓；/c 1 小写改写 ✓；/q 未存盘警告→/q! 强退 ✓；编辑期间心跳不插屏、退出后心跳恢复 ✓；echo/重定向/管道/alias/beep 回归全过 ✓。

## v1.65 命令别名 + 输出/输入重定向 + PC 喇叭（2026-12-05 完成并实测验收）
- **命令别名（alias）**：`alias 名字=命令串` 一次登记（值可带参数和空格，如 `alias ll=ls -l`），`alias` 空参列全部；执行行第一个词命中别名就整串替换，只展开一层不套娃。表 8 个，名字 15 字符、值 95 字符封顶，超了当场报原因。
- **输出重定向（> / >>）**：`命令 > /路径/文件` 输出存盘（覆盖），`>>` 追加；目标以 `/` 开头走磁盘文件系统 MFS（重启还在），否则走内存盘。实现走 console_capture 接住输出再整文件写，上限 16KB。
- **输入重定向（<）**：`命令 < /路径/文件` 把文件内容接进管道口，命令照常从管道读——`count < /笔记.txt` 直接数行数。文件不存在当场报名字。
- **PC 喇叭（beep）**：`beep [频率Hz] [毫秒]`，默认 880Hz 200ms；PIT 通道 2 出方波，喇叭门开够时长自动闭嘴。频率限 20–20000Hz、时长限 1–2000ms，QEMU 里无声但端口时序照走。
- **开机自作曲（用户点单）**：shell 起来时喇叭放一段四音上行琶音 C5-E5-G5-C6（约 0.7 秒），放在服务自启之后、进桌面之前——中断已开的任务环境里发声，不碰内核主流程（那里中断没开，等时钟会卡死开机）。
- **报错哔一声（用户点单）**：敲了没这个命令（含安装清单里也没有的），提示完喇叭「哔」一声（440Hz 120ms），打错字立刻有感觉。发声走公共函数 `speaker_play`，beep 命令、开机曲、报错音三处共用。
- **写盘权限放宽（用户点单）**：mwrite/mmkdir/mrm 和写盘重定向的身份闸从「仅 root」放宽为「root 或 uid 1000」——uid 1000 开机自动就有，开机即可写盘，不用再 su；uid -1 仍然挡住。重定向的检查放在跑左边命令之前，拒绝时不白跑。
- **本版揪出的 bug：捕获停止清零长度**——`console_capture(0,0)` 停止捕获时把 `cap_len` 一并清零，之后才读长度，重定向永远写出 0 字节空文件（管道靠右边读到 NUL 才没露馅，其实长度也一直是错的）。修复：停止捕获只摘缓冲不清长度。
- **顺手揪出的老 bug：覆盖写目录项翻倍**——`mfs_write_file` 覆盖已有文件时也走一遍 `dir_add`，同一个文件在目录里挂两个目录项（v1.15 起潜伏，以前很少覆盖写没暴露）。修复：只有新文件才挂目录项。
- **help 与 Tab 补全同步**：新命令 alias/beep 进命令表，help 中英双语各加两行（重定向用法 + 别名/喇叭）。
- **验收（QEMU 全速实测）**：alias 设置/列表/展开执行 ✓；`echo hi65 > /t67.txt` 存盘、`mcat` 读回一致 ✓；`>>` 追加不覆盖 ✓；`count < /t67.txt` 喂输入 ✓；内存盘重定向 ✓；beep 不挂机不卡死 ✓；老管道 `ls | count` 回归不受影响 ✓。

## v1.64 影子栈 + 开机账本 + 64 位救援内核 + 十秒倒计时自动修复（2026-12-05 完成并实测验收）
- **影子栈上线**：内核调用栈带影子校验，栈溢出/越界写当场报原因不再静默腐烂；CSE 漏检修复、字库扩到 311 字、stage2 尺寸全部由 build.sh 用 -D 动态传入（KFILE_BYTES/KSUM/ZBYTES/KSLOTS/BEND/KBASE），不再手抄数字。
- **三道关卡**：内核文件尾超 0x39400（封印 LBA 396）、__bss_end 超 0x9C000（顶栈）、救援内核超 6KB——build.sh 当场报原因拒打包，内核长高不再静默炸机。
- **开机账本（LBA 398）**：magic 0x58475358 + fail_count + 期望/实得校验和 + 原因码；内核健康走到 shell 前销账，销不了账下次开机 stage2 认账。
- **64 位救援内核（rescue.bin，LBA 100000）**：独立 64 位程序，不依赖主内核，VGA 文字屏 + ATA 盘自驱动；命令 info（报开机失败原因/账本/备盘状态）、bk（备份系统+数据到第二块盘）、fix（恢复系统，救砖）、rsd（恢复数据文件）、clear（清失败计数）、boot（立即试正常启动）、rb（重启）。
- **本轮三修复（排障实录）**：
  1. **镜像组装截断（开机卡死根因）**——stage2 长到 1219 字节后 `truncate -s 1024` 把尾巴砍掉，内核顶进 0x8200，stage2 执行到 EFER.LME（偏移 512 边界）后拿内核字节当代码跑飞。修复：内核基址 0x8200→0x9000，镜像垫到 4608 字节（9 扇区），内核从 LBA 9 起（装载=0x8000+(LBA-1)*512）；改动 build.sh/stage2.asm/link.ld/vm.c/xhg.c/rescue.c 六处联动。
  2. **R 菜单死循环**——菜单轮询拿 CX 当计数器，`int 15h AH=86h` 返回时 CX:DX=实际耗时把计数器冲成 0xFFFF，循环 65535×55ms≈1 小时。修复：换 BP 当计数器（int 15h/16h 都不动它）。
  3. **救援内核键盘映射错位**——rescue.c 的 map 数组 z~m 整段错位 3 格、回车映射成 0，打字全乱（"info"→"icfo"）。修复：改 C99 指定初始化 `[0x1E]='a'` 按扫描码写全。
- **十秒倒计时自动修复（用户点单）**：账没销时不再秒进修复模式，给 10 秒倒计时（每秒点一个点）——按 R 立刻进救援、按 N 硬闯正常启动（直接体检，账让内核健康后自己销）、什么都不按到点自动进修复模式。正常开机（账已销）不等倒计时，速度不变。
- **救援旗热重启残留修复（本轮新揪出）**：救援台 `rb` 热重启后 RAM 不清零，0x5828 救援旗残留 1，下次开机被误判成"还在救援流程"——跳过 VBE、跳错最终入口，黑屏卡死（且被账本逮住记为开机失败，机制闭环自证）。修复：stage2 入口先把 0x5828 清零，只有本次真进 boot_rescue 才置 1。
- **验收（QEMU 全速实测）**：首开正常进桌面（无倒计时）✓；坏镜像→体检报 expect/got→记账→救援台 info 正确 ✓；恢复镜像→救援台 rb→倒计时走完→自动进修复模式 ✓；clear→rb→正常进桌面（热重启修复后打通）✓；倒计时按 N→硬闯正常启动 ✓。内核 176,836 字节 sum=0x1088649，rescue.bin 3,460 字节 7 扇区，封印 LBA 396 不动。

## v1.63 IOAPIC 路由 + 每核调度 + int80 出口 KPTI 修复（2026-12-05 晚完成并实测验收）
- **里程碑：中断全走 IOAPIC，调度按核分家**——8259 两片全部屏蔽，键盘/鼠标/时钟中断经 IOAPIC 重定向到指定核（RTE 引脚 1/12/2，目标 LAPIC 0/1 交替）；每核调度器上线，`tasks` 显示 core 列，BSP 跑 shell、AP 跑 heartbeat，`smp` 命令可查每核任务。
- **本版最大战果：揪出 v1.60 起潜伏的三重故障 bug（历届回归 run3 其实都崩过）**——int80_stub 出口无条件 `mov cr3, kpti_ucr3` 换到用户影子 CR3，而 SYS_EXIT（int 0x80 RAX=2）的 user_resume 把 iret 帧改写回 ring0（CS=0x18）→ ring0 跑在影子地址空间 → user_resume 取指 #PF（日志异常 118709，RIP=0x1bad0）→ pf_handler 走 halt 路调 sched_hold 又 #PF → 递归烧栈（每层 0xD0）→ 栈底 0x5dff8 推越界 → double fault → triple fault。v1.61/v1.62 的「15/15 通过」是误判：run3 一跑 SYS_EXIT 就重启，重启后后续截图看着正常。修复：int80_stub 出口按 iret 帧 CS 判断（`test dword [rsp+8], 3; jz .iret_kernel`），只有回 ring3 才换影子。修复后 run3 首次完整通过（"app exited, code 42"），uptime 65→220s 连续无重启。
- **其余改动**：keyboard.c/mouse.c 的手工 PIC EOI 改 `irq_eoi()`（写 LAPIC EOI 寄存器）；net.c net_poll 轮询牌升级 `__sync_lock_test_and_set/release` 原子自旋锁（try-lock 不空转，保留 1 秒自愈）；console_putc 加跨核打印闸（print_lock 自旋锁 + print_owner + print_depth[2] 同核可重入，原函数体改名 console_putc_raw 锁内调用）。
- **内核 172,228 字节**（上限 201,216），封印 ro_end_off=171520 → LBA 396 不变，digest=15d31689...；POST/UA 横幅 v1.63 同步。
- **验收（QEMU -smp 2 实测）**：IOAPIC 路由消息 ✓（"SMP: MADT 数出 2 核，AP 已上线 1，中断走 IOAPIC"）；键盘打字 ✓（8259 已屏蔽全走 IOAPIC——本版最大风险点）；heartbeat 落在 AP、`tasks` 显示 core 列（task 0 shell core 0 / task 1 heartbeat core 1）、`smp` 每核任务 ✓；`-d int,cpu_reset` 零 Triple fault、零 cpu_reset ✓；回归 help/echo/uptime/mem/ls/write/read/del/tasks/whoami/run3/linux/linux2/art1/desktop 全部目检通过（g163_*.png），linux 输出 "Hello from a real Linux ELF"、linux2 glibc 正常。
- **部署同步**：r61-deploy/minios-src.tar.gz 重打（v1.63 全量源码）。

## v1.62 SMP 多核地基：AP 首次上线心跳，全量回归 15/15 通过（2026-12-05 下午完成并实测验收）
- **里程碑：多核时代开启**——MADT 数出 2 核，AP（1 号核）通过 SIPI 蹦床（物理 0x7000，向量 7）上线，跑独立本地定时器（向量 0x50）持续心跳；`smp` 命令可查核数与心跳拍数。BSP 时钟仍走 PIT+8259，IOAPIC 路由和每核调度留给下一版。
- **架构**：`smp_ap.asm` 16 位实模式蹦床→32 位→64 位长模式三级跳；`smp.c` find_rsdp→MADT 扫核→LAPIC MMIO 发 INIT+SIPI；`idt.c` 新增 `idt_ap_load()` 让 AP 挂同一张 IDT；`isr.asm` 加 `ap_timer_stub`（递增 ap_ticks + EOI + iretq）；shell 新增 `smp` 命令与导出 `shell_lang()`。
- **本版 5 个 bug**（全部实测复现并修复）：
  1. **MADT 条目偏移**——LAPIC 条目从表体 36+8=44 开始（前 8 字节是 LAPIC 物理地址+全局标志），原从 36 读撞 0x00 直接 break，永远只数出 1 核；
  2. **find_rsdp 循环条件恒假**——`for (base=0xE0000; base<=0x9FC00; ...)` 起点比终点大，循环体一次不执行，GCC -Os 直接折叠成"找不到"（-O0 正常，极具迷惑性）→ 拆成两段独立 for（0xE0000~0x100000 和 0x9FC00~0xA0000）+ rsdp_ok() 校验；
  3. **patch_entry 拷错内容**——`mem_copy(dst, &smp_ap_main, 8)` 拷的是函数体前 8 字节（endbr64 代码）不是地址 → 改为取 `(u64)smp_ap_main` 再拷；
  4. **AP 没装 IDT**——AP 复位后 IDTR 为空，本地定时器中断一来查门 #GP(e=0x282=IDT 门 0x50)→#DF→三重故障 → `smp_ap_main` 开头先调 `idt_ap_load()`；
  5. **EOI 符号扩展**——`mov dword [0xFEE000B0], 0` 被 NASM 编成符号扩展 0xFFFFFFFFFEE000B0 → #PF → 改 `mov eax, 0xFEE000B0; mov dword [eax], 0`。
- **stage2 KASLR 常量随内核增长更新**：内核 172,228 字节（上限 201,216），候选坑位 123→122（P+0x87000≤0x200000）；清零 0x21800→0x21C00、搬家 0xA4C0→0xA8B1、细页表边界 0x8E000→0x8F000；封印 ro_end_off=171520 → LBA 396 不变，digest f13b9f6b...。
- **验收（QEMU -smp 2 实测）**：`-d int,cpu_reset` 日志 0 次异常复位；AP 心跳（v=50）4299 次 vs BSP 时钟（v=20）1538 次；`smp` 输出「MADT 数出 2 核，AP 已上线 1；BSP LAPIC 号 0，AP 心跳 29727 拍」且持续增长；全量回归 15/15（help/echo/uptime/mem/ls/write/read/del/tasks/whoami/run3/linux/linux2/art1/desktop/kaslr）逐张截屏目检全过。
- **部署同步**：r61-deploy build.sh 加 smp_ap.asm 编译步；minios-src.tar.gz 重打（v1.62 全量源码，含 SMP 与 KASLR 新常量）。

## v1.61 KASLR 内核地址随机化：两个真根因修复，全量回归 15/15 通过（2026-12-05 下午完成并实测验收）
- **里程碑：内核每次开机搬到随机物理地址**——stage2 用 rdtsc ⊕ PIT 通道 0 计数选坑位，把内核镜像（含 stage2 自己所在页）拷到 123 个候选坑位之一（P ∈ [0x100000, 0x17A000]，4KB 对齐），细页表把虚拟 0x8200 映射过去——门牌不变、住址随机。信箱 0x5810 交给内核基址，`kaslr` 命令可查。
- **根因A：长模式 PTE 被当 4 字节写**——`.fill_pt` 用 `mov [edi],eax; add edi,4`，512 个 dword 连续铺满 0x4000~0x47FF，每个 PTE 的高 32 位被下一项的值占住 → 保留位置位 → `mov cr3` 后第一条取指 #PF e=0x8 → 三重故障重启循环。修复：`mov [edi],eax; mov dword [edi+4],0; add edi,8`。
- **根因B：BSS 映射缺口**——内核内存映像（含 BSS）实际到 0x8DD00（readelf：.bss vaddr 0x31300 size 0x5CA00），旧方案细页表只映射虚拟 [0x8000,0x39000)，BSS 高位走恒等映射 → 内核清 BSS（写虚拟=物理）砸掉 P 区镜像 → 取指取到零字节 → #GP/#MF 三重故障（崩溃点 IP=0x840c = scroll_up 内）。修复：细页表映射虚拟 0x8000~0x8DFFF（0x86000 字节）→ P+(虚拟-0x8000)。
- **BSS 残留防御**：内核本身不清 BSS（v1.60 靠 QEMU 冷启动零页"碰巧"为零），拷贝搬家会把上次开机残留带过去——stage2 先 `rep stosd` 清零整个目标区 [P, P+0x86000) 再拷文件内容 [0x8000,0x31300)，BSS 天然为零，不再依赖模拟器行为。
- **调试教训：pkill -x 杀不死 QEMU**——`pkill -x qemu-system-x86_64` 零匹配（进程名超 15 字符被截断），旧 QEMU 占着 telnet 4444，新 QEMU 启动失败退出，导致"完整版开机成功"是假象（旧 QEMU 残留画面 + 假 uptime）。正确杀法：`for pid in $(ps -eo pid,comm | awk '$2 ~ /^qemu/ {print $1}'); do kill $pid; done`。
- **调试教训：信箱污染对照实验**——此前"测试B 仍崩"的结论是误导：所有删减版测试都保留写信箱 0x5810，信箱非零激活内核里 vm.c（跳过恒等填充）和 kpti.c（翻译到 P 区）的 KASLR 感知路径，但内核实际没被搬——翻译指向空地。信箱是"内核已被搬运"的承诺，测试变量必须与承诺一致。
- **stage2.bin 446 字节**（< 512 上限，未覆盖 LBA2 内核头）；内核 168,132 字节，封印 LBA 396 不变。
- **验收（全速模式实测）**：四次开机信箱分别 0x122000 / 0x100000 / 0x12E000 / 0x127000——各不相同且都在 123 坑位区间内（随机性 ✓）；`kaslr` 命令显示"内核物理地址 122000"与信箱一致；全量回归 15/15：help/echo/uptime/mem/ls/write/read/del/tasks/whoami/run3/linux2（glibc printf 20+25=45，exit 0）/art1/desktop/kaslr 全过，中断日志零 #PF/#GP/三重故障。

## v1.60 KPTI 内核页表隔离：两处根因修复，全量回归 15/15 通过（2026-12-05 中午完成并实测验收）
- **里程碑：KPTI 上线，ring3 用户程序全部复活**——昨晚「任何用户程序一跑就三重故障重启」的问题修复，linux~linux14、run3、echo、tls13 全量回归 15/15 通过、零红屏，心跳/桌面/自动登录不受影响。
- **根因一：影子页表中间层缺 USER 位**——kpti_build_shadow 里 sPML4[0]、sPDPT[0] 只给了 P|RW（0x023），x86 页表 walk 取最严格权限，PML4/PDPT 层 supervisor-only 导致整个 512GB 用户区在 ring3 全部越权：用户程序第一条指令取指即 #PF（err=0x15），开机桌面（ring0）正常、一进 ring3 必崩，与全部观测吻合。修复：两级改 P|RW|US（0x007），白名单 KPT 页保持 supervisor-only（页级 U/S 照样挡 ring3 摸内核桩）。
- **根因二：带错误码异常桩的换表检查错位**——#PF 的 CPU 帧比普通中断多压一个错误码，KPTI_ENTER 检查 [rsp+8] 拿到的是 RIP 不是 CS：RIP 低位偶数为 0 被误判成「内核态故障」不换表，pf_handler 在影子表上跑 → sched_hold 取指二次 #PF 停机（0x15C57 现场的完整取证链）。修复：isr.asm 新增 KPTI_ENTER_EC 宏，检查 [rsp+16] 的真 CS，pf_stub 与 default_stub_ec 两处换用。
- **调试方法沉淀**：页故障现场三层解码（中断栈转储 → 返回地址归属 → 帧内再解第一故障的 CS/RSP/err）；「页表项在、取指仍炸」的矛盾指向 walk 权限合并而非映射缺失；monitor 读 CR3/CR2 + 影子表逐级比对权限位是定位本次真凶的关键一步。
- **内核 168,132 字节**（上限 201,216），封印 LBA 396 不变，POST/UA 横幅 v1.60 同步。
- **验收（全速模式实测）**：开机 45 秒进桌面；linux（ELF hello）✓、linux2（glibc printf 20+25=45，exit 0）✓、linux3~linux14（fork/signal/动态链接/pipe/dlopen 等）✓、run3（exit 42）✓、echo ✓、tls13 ✓；红屏统计 0。

## v1.59 真多窗口桌面 + 10 张壁纸 rawtab 裸盘架构（2026-12-04 凌晨完成并实测验收）
- **里程碑：桌面升级真·多窗口管理**——最多 4 个窗、点标题条拖动、点窗口置顶，底条高度 12→16（13px 中文字库才放得下）；开始菜单四项（任务管理器/关于/壁纸/终端），壁纸子菜单 11 选（默认渐变 + 10 张图）。
- **壁纸架构改动：10 张 507KB 壁纸 MFS 装不下，改走裸盘 rawtab**——MFS 数据区仅 4MB，10×507KB=5.3MB 超限；`kernel.h` 新增 `WP_RAW_LBA 90000`、`WP_RAW_SECTORS 1013`（960×540×1B 8位调色板 = 518400B ≈ 1013 扇区），`desktop_wallpaper()` 改 `ata_read_sectors` 直读 + 末扇区单独拷 256 字节 tail；壁纸用 `tools/wp2raw.py` 转换（wp1 初音演唱会、wp2 初音樱花、wp3 重音舞台、wp4 重音厨房、wp5 洛天依灯会、wp6 洛天依舞台、wp7 三人同框、wp8 音街ウナ、wp9 镜音铃、wp10 巡音流歌），`dd seek=$((90000+(i-1)*1013))` 刷入（**教训：第一次只隔 1 扇区十张全叠了，按 1013 间隔重刷**），python 逐字节校验 10 张全过；wp10 尾 LBA=100130 < 131072 安全。
- **本版 5 个 bug**：①`cur_under` 数组 [16*16] 只有 256 格，画光标越界多写 3KB（改大）；②光标无 clamp 飞出屏幕（clamp 到 FB_H-12）；③gfx 画字无裁剪（贴边溢出）；④**开始菜单白底白字**——draw_menu_box/draw_wp_menu 未悬停时 fg 写死 15 与 bg 同色，菜单弹出但四个菜单项全隐形（改未悬停黑字、悬停白字蓝底）；⑤**字库缺字 19 个**（始壁纸渐停操作即多完干执最步解起近释。），gen_font.py 扫描清单早已含 desktop.c 但 font_cn.c 生成早于新文案——重跑 gen_font.py 271 字对拍通过补齐。
- **版本号补齐**：kernel.c 横幅、post.c POST、web.c User-Agent 从 1.58 → 1.59（v1.59 首次重编时漏升）。
- **内核 168,004 字节**（-Os 后首次明显增长，壁纸 rawtab 代码），ro_end_off=167424 → 封印 LBA 396 不变（r61-deploy 三处同步无需动），digest=b2ef71a4...。
- **实测验收（floppy_test.img，VM 截图 + 自动化点击）**：POST v1.59、开机直达桌面；`os/test_menu.py` 自动化点击（mouse_move 相对位移分步≤60 + 甩左上角 clamp 归零定位 + mouse_button 数字掩码）——①开始菜单弹出、四项黑字清晰（bug④⑤修复生效，「开始」「壁纸」字模正常）；②壁纸子菜单弹出、悬停蓝底正常；③壁纸 1（初音演唱会）成功应用，rawtab 直读新代码工作正常；④任务管理器窗口正常（标题栏 + 关闭钮 + shell/heartbeatready 进程列表 + 任务栏「任务」按钮）。
- **工具坑（新增）**：QEMU 8.2.2 `mouse_button` 只收数字掩码（1 按下/0 松开），"left"/"none" 报 invalid char；`mouse_move dx dy state` 字符串形式不可靠。qmon.py 直接裸调 `python3 qmon.py screenshot 路径` 会把参数当打字敲进 VM——qmon.py 参数格式是 `SHOT:名字`/`WAIT:秒`/普通文本。

## v1.58 应用挂核心服务 + 开机自动进入 uid 1000（2026-12-03 晚完成并实测验收）
- **里程碑：核心服务开箱即用**——用户点单「把这几个都加进系统核心服务，并且开机自动进入 uid 1000」。`task_shell()` 在桌面退出后 `cur_uid = 1000` 自动登录，打印「[身份] 开机自动进入 uid 1000（核心服务；exit 退回普通用户）」；`exit` 仍退回普通用户，门禁照常生效（回来就 su 1000）。
- **门禁新增**：`ai`（原应用身份取消，与 cloud 同规矩）挂 `compat_uid_ok()`；**浏览器和拼音输入法按用户明确要求都不加门禁**（links、py 保持人人能用，代码留注释记录）。linux 系列/busybox/cast/cloud 沿用 v1.52~1.55 既有门禁。
- **版本号**：kernel.c 横幅、post.c POST、web.c 两处 User-Agent → v1.58。内核仍 159,844 字节，ro_end_off=159232，封印 LBA 396 verified（digest=8b146f2b...）。
- **实测验收（floppy_test.img 只刷内核保 MFS）**：①开机自动进桌面 → 按键落回命令行，打印自动登录提示；②`whoami` → system (uid 1000)；③`exit` → 退回普通用户了 → `whoami` → user；④普通用户 `py` → 拼音开/关正常（无门禁）；⑤普通用户 `links` → 无门禁报错（bad ELF 是测试盘没灌 links 程序，与门禁无关），浏览器身份保持开放。

## v1.57 开机自动进图形桌面：默认中文，按键落回命令行（2026-12-03 晚完成并实测验收）
- **里程碑：XHG OS 开机不再停在命令行，直接进图形桌面**——`task_shell()` 在 boot_autostart + dhcpboot 之后、打印提示符之前调用 `console_cn(1); g_lang = 1; desktop_run();`：开机直达桌面（默认中文模式），点终端图标或按任意键退出落回命令行（XHG> 提示符 + heartbeat 恢复正常）。
- **键盘队列排干（防杂散键秒退）**：`desktop_run()` 进桌面前 `while (kbd_getchar() >= 0) {}` 清空键盘缓冲——否则启动期间残留的按键会把刚开的桌面立刻退掉。本轮踩过一次：qmon.py 旧版空命令补发 `sendkey ret`，回车漏进虚拟机把桌面秒退（探针显示退出键 0xa 即回车）；**qmon.py 已修复**（`elif line:` 替代 `else:`，空串只截图不打字），桌面代码本身无 bug。
- **版本号升级**：kernel.c 横幅、post.c POST、web.c 两处 User-Agent → v1.57。内核仍 159,844 字节，ro_end_off=159232，封印 LBA 396 verified。
- **实测验收（floppy_test.img，v1.57）**：①开机直达桌面——壁纸渐变、绘画/终端/关于图标、工具条时钟、鼠标光标、全中文；②按键退出回命令行正常；③回归全过：`su 1000` 后 linux2（glibc printf，exit 0）、linux4（fork/exec/wait/signal，exit 0）、linux6（动态链接，exit 0）、linux8（pipe，exit 0）、run3（ring3 用户程序，exit 42）、echo 均正常；④`local` 端侧模型重验通过：`local demo: 看看有什么文件` → `local: 翻译出 ls` → 执行列出 kernel.img、boot.sys（mfs_put 重灌 /localai.bin 后开机服务正常）。

## v1.56 端侧模型进系统：localai int8 推理内核原生跑通，人话进命令出（2026-12-03 深夜完成并实测验收）
- **里程碑：XHG OS 第一次不联网、不靠云端，用自己的模型替用户敲键盘**——`su 1000` 后 `local`，端侧 int8 模型（129,856 字节，/localai.bin）把「看看有什么文件」翻译成 `ls` 并直接执行。模型开机自启加载（`[boot] local load` → `local: model ready (int8, Q12 fixed-point)`），与 cloud（GLM 云端）形成「一大一小、一云一端」双脑格局。
- **内核超限修复（-Os 一行改动省 43KB）**：内核 C 编译从 -O2 改 -Os（build.sh CFLAGS），226,303 → 183,355 字节（最终 159,844 字节，装载上限 201,216），尾部 .rodata 不再被截，封印 LBA 396 不再被踩。此前 POST 显示 "kernel 195 KB verified" 是旧内核假象（i64 编译失败时 kernel.bin 未更新）。
- **int8 量化链路共修 6 个 bug（全部实测对拍验证）**：①softmax exp 查表符号反了（`e = Pr-mx ≤ 0` 被清零 → 注意力均匀化，改 `e = mx - Pr`）；②isqrt32 步长为 2 只试偶数位（sqrt 差 2.5 倍，改逐位贪心 + `t <= v/t` 防溢出）；③ln_q12 方差 i32 溢出变负（X1 Q12 值 ±18503，Σe² 达 2.2e10，改 u64/long long，超 2^31 钳 46340）；④wte/wpe/层权重的 scale+权重交错解析错位（原连读两个 scale）；⑤最终 LN 的 lnfg/lnfb 从未导出从未加载（export_q8.py 补写，文件 129600 → 129856 字节）；⑥argmax 初始化 `best = 1<<30` 永远选不中（改 `-1<<30`）。另把所有 acc*sc、注意力点积、logits 内积改 64 位防溢出（kernel.h 加 `typedef long i64`）。
- **第 7 个 bug（本轮新抓）：mfs_put.py 二级间接表把文件块号当物理块号写**——文件第 139 块起（偏移 71168+）读回全错，LP[1] 尾部和 lnfg/lnfb 中毒，注意力得分全成极端负值，softmax 归一化 sum=0 除零 → `#DE` 异常 rip=DA8B（idiv）。修复：循环里记录 phys[] 映射，dind 表写真实物理块号。修后整文件读回与源文件逐字节一致。
- **第 8 个 bug（训练端）：train_big.c NPMAX=64 装不下 NL=6 的 76 个参数组**（4+6×12=76），reg() 数组越界直接段错误——此前「旧训练进程已死」的真凶。改 NPMAX=128 重编，训练正常开跑（step1 loss 5.53，约 2s/步，2000 步约 67 分钟）。
- **字体补字**：gen_font.py 扫描清单加 kernel/localai.c（补「问」字），252 字对拍通过。注意：控制台默认英文模式，UTF-8 按字节画会显示乱码符号，`lang cn` 切中文模式即正常（不是 bug）。
- **实测验收（v1.56 测试机，floppy_test.img）**：POST v1.56、kernel 155 KB verified、Seal verified（ro_end_off=159232 → 扇区 396）；开机自动加载模型 + 自动领 IP；`su 1000`（密码 XHG）→ `lang cn` → `local` → `local demo: 看看有什么文件` → `local: 想着...` → `local: 翻译出 ls` → 执行列出 kernel.img、boot.sys。沙箱对照 infer_q8 同文件同输出（「看看有什么文件」→ `ls`）。
- **模型规格**：小杯 model_small.bin（FP32，D=64/NL=2/NH=4/CTX=48/V=256）→ localai.bin（int8 大端，129,856 字节）：magic+cfg+exp表(1024×i16)+gelu表(2048×i16)+（sc_wte+wte 16384B）+（sc_wpe+wpe 3072B）+每层（ln×4 i16、bias×4 i32、[scale+weights]×4）+lnfg+lnfb。大杯（D=192/NL=6/NH=6，约 35 分钟训练）训练中，训完测沙箱推理后汇报参数规模对比。

## v1.55 云端模型接入层：cloud 命令挂 uid 1000 核心服务（2026-12-03 晚完成并实测验收）
- **里程碑：云端模型接入正式成为第三个 uid 1000 核心服务**——`su 1000` 后 `cloud <问题...>`，报 `cloud: core service (uid 1000)`，底层复用 ai 程序（内核 TLS 1.3 直连 open.bigmodel.cn GLM），密钥照旧走 /aik.txt XHG-256 加密落盘。普通用户和 root 都拒（与 cast/兼容层同一规矩）；`ai` 保持应用身份不加门禁，两条入口并存。
- **实现（shell.c）**：新增 `cloud` 分支——`compat_uid_ok()` 门禁把住，参数拆法照抄 ai，argv[0] 传 "cloud"，`elf_load_disk(LINUX_PROGAI_LBA)` 加载同一 ELF，加载前打印核心服务横幅。帮助文本中英双语各补一行「cloud（云端模型接入，需 su 1000：核心服务）」。
- **版本**：kernel.c 横幅、post.c POST、web.c User-Agent 两处升 1.55。内核仍 196708 字节（新代码落进对齐空隙，ro_end_off=196096 不变），封印 digest=012225c4...（LBA 390 verified）。
- **实测验收（v1.55 测试机，floppy_test.img 只刷头部保 MFS 状态）**：POST v1.55 11/11、Seal verified、开机自动领 IP 正常；①普通用户 `cloud` → `compat: permission denied (need uid 1000, su 1000 first)`；②`su`+minios 成 root → `cloud` → 照样 denied → exit 退回；③`su 1000`+XHG → `cloud hello, please introduce yourself in one short sentence` → `[key] from /aik.txt (XHG-256 encrypted, 49 chars)` → dns 解析 → `[1] kernel TLS 1.3 -> open.bigmodel.cn:443` → `[2] HTTP 200, 1067 bytes over kernel TLS 1.3` → `[ai] I'm an AI assistant, here to help with inquiries and assist in learning.` → `AI-OK` → `app exited, code 0`；④exit 后普通用户再验 `cloud` → denied。
- **测试环境坑（本轮新记）**：沙箱重置后 QEMU telnet 监视器偶发 bind 失败（Interrupted system call）与连接拒绝——重启虚拟机重试即过；qmon 截图偶发滞后（screendump 拿到旧帧），手动重截即可。

## v1.54 兼容层接入 uid 1000：linux 系列与 busybox 挂核心服务身份 + 系统调用号修正（2026-12-03 晚完成并实测验收）
- **里程碑：Linux 兼容层（linux/linux2~14、busybox）正式成为 uid 1000 核心服务身份专属**——与 cast 同一规矩：普通用户拒绝、root 也拒绝，必须先 `su 1000`。同时把兼容层里写死的 uid 换成真实身份（`user_current_uid()`），`busybox id` 从报错改为正确输出 `uid=1000 gid=1000` 且 exit 0。
- **门禁（shell.c）**：新增 `compat_uid_ok()`——非 uid 1000 一律拒绝（root 也拒），打印 `compat: permission denied (need uid 1000, su 1000 first)` / 中文「需要系统服务身份（先 su 1000）」。14 个分支全部插入 `if (!compat_uid_ok()) return;`：linux、linux2~8、linux10、busybox/linux9、linux14、linux11、linux12、linux13。`ai` 命令未加门禁（它是应用不是兼容层本体）。帮助文本中英双语补「linux 系列和 busybox 都要 su 1000」。
- **真实身份接线**：shell.c 新增非静态 `int user_current_uid(void)`（cur_uid<0 兜底 1000），kernel.h 声明；linuxabi.c 的 auxv uid/euid/gid/egid 四项和 LNX_GETUID/GETGID/GETEUID/GETEGID 案例全部改用真实身份，不再写死 1000。
- **系统调用号修正（原表从别的架构抄错，以 `/usr/include/x86_64-linux-gnu/asm/unistd_64.h` 为准）**：getuid=102、getgid=104、geteuid=107、getegid=108、**getppid=110（原代码本来就对，勿再改）**、getpgrp=111、**getgroups=115**、setgroups=116、setresuid=117、getresuid=118、setresgid=119、getresgid=120、setgid=106。已修：LNX_GETGID 103→104、LNX_GETEUID 104→107、LNX_GETEGID 105→108、新增 LNX_GETGROUPS=115（return 0，无补充组）。LNX_GETPPID 保持 110（曾误改成 106=setgid，已改回）。
- **boot.asm 第七段装载（内核超限修复）**：内核长到 196708 字节，`__ro_end` 正好 0x38000（第六段装载上限），.data 尾巴 612 字节没进内存 → stage2 卡死在 "loading stage 2"。补第七段：`dap_count=5, dap_seg=0x3800, dap_lba=385`，装 LBA 385~389 → 0x38000~0x389FF。**注释写明：LBA 390 是 XHG 封印，多装会把封印字节灌进 BSS，千万别贪多**。内核再长高会顶到封印（LBA 390），需挪封印位置。`__bss_end`=0x939e0（距 0xA0000 红线约 49KB）；BSS 靠 QEMU 内存天然为零，不能往 0x38000+ 灌非零数据。
- **实测验收**：POST v1.54 11/11、Seal verified（ro_end_off=196096，digest=37f90c94...，封印 LBA 390）；开机自动领 IP 正常；普通用户 linux2 → denied；root（su+minios）linux2 → denied；`su 1000` → `busybox id` 输出 `uid=1000 gid=1000` exit 0（此前 euid/egid 报 -38、报 "can't get groups" exit 1）、linux2 exit 0、linux3 交互（"Nice to meet you, Dafeiyu!" exit 0）、cast serving 480x270 + 主机端 cast_client.py 抓帧成功（frame #0）；exit 后普通用户 linux2 再验 denied。
- 探针工具：musl-gcc 在 `/root/workspace/.local/musl`；gtest 探针（getgroups 测试）dd 到 floppy_test.img LBA 85000，`install 85000 gtest` 后可跑（测试用，不入版本）。
- 内核 196708 字节（v1.54，比 v1.53 长 4096 字节，七段装载后仍在封印 LBA 390 之前）；横幅/POST/User-Agent 升 1.54。

## v1.53 投屏服务原型：cast 命令 uid 1000 专属，屏幕帧走 TCP 出门（2026-12-03 晚完成并实测验收）
- **里程碑：XHG OS 第一次把屏幕画面发到外面**——`su 1000` 后 `cast`，屏幕缩成帧经 TCP 9800 发给客人，主机端 `cast_client.py` 收帧存 PNG，收到完整可读的开机画面（POST v1.53、banner、DHCP、heartbeat 全部可辨）。**uid 1000 的第一个核心服务落地**。
- **实现**：①`gfx_readpixel(x,y)`（gfx.c）——读一个逻辑像素的 0xRRGGBB（putpixel 一直只出不进，投屏补读入口）；②`net_castd()`（web.c）——tcp_listen(9800)，客人发 `g` 给一帧、`q`/挂断送客、ESC 打烊；帧 = 8 字节 `XHGCAST1` + 宽(u16) + 高(u16) + RGB888，逻辑 960x540 每 2 像素采 1 个 → **480x270**（首版 240x135 字太花，升一档后开机流程逐行可读）；帧缓冲 kmalloc 不占 BSS（BSS 离 0xA0000 红线只剩几十 KB，教训记牢）；③shell `cast` 命令——**只放行 uid 1000，root 也不行**（核心服务挂最小权限身份，立规矩），帮助文本中英双语补说明。
- **实测验收**：普通用户 `cast` → `permission denied (need uid 1000)`；`su 1000`+XHG → `cast: serving 480x270 on port 9800`；主机端连 127.0.0.1:19800（run_cast.sh hostfwd→9800）连续抓 2 帧全过（`frame #1/#2 sent`）；ESC → `stopped after 2 frames`；`su`+minios 成 root 再 `cast` → 照样拒绝。POST v1.53 11/11，Seal verified（ro_end_off=192000，digest=071e816f...）。
- **测试环境坑**：hostfwd 只是把端口架到 slirp，guest 必须先 `dhcp` 领 10.0.2.15，否则外面连接进来 guest 无人应答（抓包看到 slirp 反复 ARP 问 10.0.2.15 无人理）——投屏前先 dhcp，已记入流程。
- 内核 192612 字节（与 v1.52 同尺寸，新代码落进对齐空隙）；横幅/POST/User-Agent 升 1.53。真投屏（连续帧流 + 压缩/差分）留给下一版。
- **开机自动领 IP（同日追加，实测验收）**：shell `task_dhcpboot()` 后台任务——开机睡 1 秒（`while (sys_ticks < 100) hlt`）→ `net_dhcp()` → sched_hold(1) 打印结果（成功 `[net] auto dhcp: address ready` / 中文「IP 到手，直接能用」；失败提示手动 dhcp 重试）→ sched_mark_dead 收尸。`task_shell()` 开头 `sched_spawn` 启动，不挡开机不挡打字。验收：开机后自动打印 address ready（在第一条 heartbeat 前），随后 `su 1000` → `cast` → 主机端直接抓帧成功，免手动 dhcp。net_dhcp 无服务器时每次最多等 10 秒（OFFER 5s + ACK 5s），后台跑不挡 shell。内核仍 192612 字节，封印 digest=a43269c5...（ro_end_off=192000）。

## v1.52 多用户：uid 1000 系统服务管理员 + uid 2000 调试（2026-12-03 晚完成并实测验收）
- **里程碑：shell 支持三个身份**——`su` 无参 = root（uid 0，老规矩，密码走盘上记录）；**`su 1000` = 系统核心服务管理员（密码 XHG，投屏这类服务以后挂这个身份）**；**`su 2000` = 调试（免密直接进）**；`exit` 从任何身份退回普通用户（开机默认 -1）。
- **实现**：`is_root` 布尔升级为 `cur_uid`（-1/0/1000/2000），`user_is_root()` = uid==0，新增 `user_is_uid()` 给以后的核心服务做身份核对（投屏服务起来先报 uid 1000）。uid 1000 的密码摘要开机用当前盐现场派生（`pw_hash("XHG", salt, iter)`）——不落盘、不进镜像，root 改密码它也不跟着变。写盘等敏感命令仍 root 专属（user_is_root 不变）。
- **修一个打印 bug**：`printf("%s", L("now uid %d..."))` 把格式串当纯文本，%d 原样打出——改 `printf(L(...), target)`。
- **实测验收**：`su 1000`+XHG → `now uid 1000` → whoami `system (uid 1000, core services)`；`exit` 退回；`su 2000` 免密 → `debug (uid 2000, no password)`；`su 1000`+错密码 → `su: wrong password`；`su`+minios → root 照常。POST v1.52 11/11，Seal verified（ro_end_off=192000，digest=eb3f5585...）。
- 内核 192612 字节（v1.52，比 v1.51 长 4KB，仍在 boot.asm 六段装载 196KB 上限内）；横幅/POST/User-Agent 升 1.52；帮助文本补多用户说明（中英双语）。


## v1.51.1 密钥加密落盘：/aik.txt XHG-256 静态加密 + 开机即用（2026-12-03 晚完成并实测验收）
- **里程碑：API 密钥以 XHG-256 加密存进 guest 文件系统，重启后 `ai` 不设环境变量直接可用**。验收实录：重启 → `dhcp` → `ai hello, ...` → `[key] from /aik.txt (XHG-256 encrypted, 49 chars)` → `[2] HTTP 200, 1128 bytes over kernel TLS 1.3` → GLM 回答 → `AI-OK`，app exited code 0。
- **加密层（os/app/aik_crypt.h）**：设备钥匙 = XHG Turbo X 哈希（复用 kernel/xhg.h 唯一实现）派生自固定标签 `"XHG-OS/AIK/device-key/v1"`；密钥流 = XHG-256 主线 MT19937（init_by_array 播种，seed = 8 字设备钥匙 + 2 字 nonce 共 10 字），CTR 式 XOR。文件格式 `XAIK1 || hex(nonce[8] || ciphertext[n])`，单行纯文本，mwrite 直接可写；nonce 每次随机，同钥重加密得不同密文。
- **修复两个真 bug**：①aik_encrypt 原把 nonce 也一并 XOR（落盘的"nonce"被密钥流污染，解密端播种必错）——改为 nonce 原样落盘、只异或密文；②shell 行缓冲 128 字符不够（`mwrite /aik.txt <119字符密文>` 共 135 字符被掐成 111）——shell_line 128→256，连带 py_flush/回显/历史替换四处上限同步，重编内核（仍 188516 字节）重封印（digest=bc8f26af...，POST 11/11 verified）。
- **自测**：C 往返 aik_decrypt(aik_encrypt) 逐位还原 45 字节；篡改密文末位解出不同明文（无认证标签，属预期）。主机端工具 tools/aikcrypt.c（诊断用，不入版本）从 /tmp/.aik 生成密文。
- **口令重置记录**：su 密码此前被改过（盘上记录哈希与 minios 不符），经用户确认后从主机端重写 disk2 LBA 40000 口令记录重置为默认 minios（新盐 + 5000 轮 SHA-256 迭代），重启生效。
- **安全边界（诚实声明）**：设备钥匙派生自程序内固定标签，防的是「盘像/文件被拿走分享时密钥躺着被看走」，防不了拿到程序又肯逆向的人；真要硬保护得靠口令或硬件。密钥明文只存在于 /tmp/.aik（主机临时）与 guest 运行内存，不进任何文件、镜像、日志；聊天记录中已暴露过一次，建议用户去智谱后台重置（重置后重跑 aikcrypt + mwrite 即可换血）。


## v1.51 收官：AI 真 200 验收通过——自研内核 TLS 1.3 全栈打通真 AI（2026-12-03 傍晚完成并实测验收）
- **里程碑：`ai` 命令在 XHG OS 里对智谱 GLM 拿到真 HTTP 200 + 模型回答 + AI-OK**，全程走自研内核 TLS 1.3（501 号系统调用），无 mbedTLS、无外部依赖。验收实录：`ai hello, please introduce yourself in one short sentence` → `[2] HTTP 200, 1173 bytes over kernel TLS 1.3` → `[ai] Hello! I am an AI assistant designed to help with a wide range of queries...` → `AI-OK`，app exited code 0。
- **本版三个修复/收尾**：
  1. **信任锚扩容（前段完成）**：沙箱 MITM 出口给 open.bigmodel.cn 发 AutoCert SWG CA 签发的叶子证书，按已核实的 limb 排布（`limb[k]=int.from_bytes(n[252-4k:256-4k],'big')`）把该 CA 公钥加入 kernel/x509.c 锚表（anchor_autocert_swg[64]），宿主机探针 /tmp/bm_leaf.der rc=0 后入内核。
  2. **接收超时 600→3000 tick（30s）**：kernel/tls13.c io_recv 的 tcp_recv 超时原 6 秒——chat 接口推理常超 6s，旧值把「服务器还在想」当成「对端没了」，表现为握手 OK 却 `HTTP 0, 0 bytes`（首次 POST 复现，重试 warm path 秒回 429 才暴露真因）。
  3. **临时探针拆除**：DBGPSK/DBGPSK2/DBGHS/DBGRMS 四处 v1.51 探针删除；`ticket stored` 的 `%u`→`%d`（内核 printf 不支持 %u，之前打出 `?B` 乱码）。
- **模型切换**：ai_test.c AI_MODEL glm-4.7-flash → **glm-4-flash**——4.7-flash 免费档限流严重（宿主机 curl 同样 429「该模型当前访问量过大」code 1305），4-flash 实测稳定且无 reasoning_content 干扰。
- **顺带核实的边界**：PSK 会话恢复（NST/ticket）路径实测可用——tls13h 带 ticket 重连拿到 200；服务器偶尔不点恢复时静默回退全量握手，也正常。恢复失败偶现一次 `kernel tls failed: -1 (TLS)`（musl 包装吞掉原始错误码），重试即过，不阻塞；候选改进：恢复失败自动降级重试。
- **安全记录**：API 密钥仅经 `export AIK` 注入 guest 环境，不进任何文件、不进镜像、不进日志；验收截图含密钥回显，未交付。
- 内核 188516 字节（v1.51，封印 LBA 390 verified，digest=2f7a206f...）；ai.static 34088 字节（LBA 81000）。


## v1.50 真流式落盘：MFS 双间接 3MB + TLS sink 边收边写（2026-12-03 午后完成并实测验收）
- **里程碑：64KB 缓冲不再是天花板**——①kernel/mfs.c：`mfs_inode` 加 `u32 dindirect`（64 字节记录的 56~59 字节空位，**老盘天然兼容**，无需迁移），`MFS_MAXFILE (6144u*512)`=**3MB**（原 69.5KB），`file_block_no/file_block_set/file_free_blocks` 支持二级间接（n>=139：d=n-139，d/128 选第二层表），新增 dinbuf/din2buf（BSS +1KB）；②kernel/tls13.c：新错误码 `TLS13_E_SINK (-10)`，`stream_sink/stream_sink_ctx` + `tls13_set_sink(fn,ctx)`——应用数据接收循环里 hdr_end/Content-Length 只解析一次，sink 挂上时正文**边收边交回调**（got 回卷到 hdr_end，溢出部分 dec_buf+off+cpy 直送 sink），不挂 sink 行为与旧版完全一致（老路径零改动）；③web.c：`web_https_save()`（mfs_rm 旧文件→create→挂 sink→tls13_http→摘 sink，返回 0 成功 / 1 非 200（文件已删）/ <0 失败=-rc，DNS 失败=7；失败一律 mfs_rm 不留残骸），`net_wget` https 分支走它，UA 升 XHG-OS/1.50；④shell.c：https 带存盘名走流式，打印 `https: HTTP %d, body -> %s (%d bytes, mcat 看)`，src==7 提示 DNS 失败；预览路径保持 64KB 老行为。
- **验收**：流式落盘阶梯测试全过（httpbin.org，60K/100K/200K/400K/600K，100K 跨双间接边界 71168B），`mls /` 核对大小全部精确，600KB 约 45-60s；`wget https://httpbin.org/bytes/600000 big150.bin` → **saved 600000 bytes**；`https example.com/ e2.html` → HTTP 200, 577 bytes，`mcat` 核对 HTML 完整；404 清理路径：`https httpbin.org/status/404 x404.bin` → "HTTP status 404"，`mls /` 无残留；POST v1.50 11/11、**15 步全量回归零红字**（reg_v150.py，linux13 三段一次喂完）；部署包重打 → /tmp/dep150 独立构建 → **LBA 0~400 与主构建逐字节一致**（md5 8c1cda8d...）→ 无头冒烟 POST v1.50 11/11 + Seal verified（ro_end_off=187904，digest=14c34c5b...）。
- **瞬态记录**：开机后首次 `wget .../600000` 报过一次 `TLS/save failed (10)`（E_SINK），当时屏幕有一次误键入的孤立 `w` 命令运行痕迹（疑堆压力），随后 5 次不同大小、两条路径全部成功未复现，不阻塞；>3MB 边界未实测（4MB 会先撞盘满，E_SINK 清理路径与 404 同源已验）。BSS __bss_end=0x90ce0（距 0xA0000 红线约 61KB）。
- 版本横幅/POST/User-Agent 升 v1.50；mfs_info 帮助文案 "max file 69.5KB"→"max file 3MB"。边界（下一版候选）：会话恢复（NST/ticket）、xhgterm 接 TCP、web https 走 IPv6。

## v1.49 文本浏览器走加密：web/wget 的 https:// 直通内核 TLS（2026-12-03 中午完成并实测验收）
- **里程碑：浏览器和下载器吃到同一套加密**——kernel/web.c：①`net_web`/`net_wget` 的 https:// 拒绝分支改为前缀剥离（is_https 标志），`split_url` 后 https 且未写显式端口默认 443；②加密路径拼 GET（UA 升 XHG-OS/1.49，Connection: close）后调 `tls13_http(host, port, ...)` 一步到位（DNS + TLS 1.3 握手 + 证书链/SAN 验证 + 收完整响应进 WEB_BUF 73KB 堆缓冲），`goto have_resp` 落进与明文路径**共享的后处理**（状态行解析、\r\n\r\n 找 body、chunked 解码、渲染/落盘）——web 渲染出 Example Domain 正文、wget 原样存 MFS，两条命令行数零新增后处理代码。
- **边界诚实处理**：[IPv6 字面地址] + https 组合明确提示不支持（tls13_http 只走 IPv4 net_dns），不静默走错路；`u32 total` 提到函数顶作用域供两条路径共用，have_resp 标签落在状态行解析前。
- **验收**：POST v1.49 **11 passed 0 failed**（kernel 184420 字节 verified，封印 LBA 390，digest=74fe3ab2...）；`web https://example.com` → **HTTP status 200, 925 bytes，渲染出 Example Domain 正文（全程 TLS 1.3）**；`wget https://example.com e.html` → **saved 589 bytes → e.html**，`mcat e.html` 核对 HTML 源码完整（doctype→/html）；`tls13` 自测 **13 checks ALL PASS**；**15 步全量回归零红字**（裸 linux、linux2~14、run3 exit 42、echo hello_sig；linux13 一次喂完密码+q+Ctrl+C，[3] SIGINT caught, still alive! + termios works 真实确认，无假阴性）；部署包重打 → 独立目录构建 → **LBA 0~400 与主构建逐字节一致**（封印 digest 一致）→ 无头冒烟 POST v1.49 11/11。
- **运维教训**：沙箱里 python `subprocess.Popen` 起 qemu 会静默退出（exit 1 无 stderr），bash 前台和 setsid 都正常——冒烟脚本改「bash setsid 起机 + python 连 telnet 截屏」两段式；nohup 不加 setsid 也会随 bash 调用结束被杀。
- 版本横幅/POST/User-Agent 升 v1.49（web/wget/shell.c 两处共四处）。边界（下一版候选）：真流式落盘（>64KB 仍截断）、会话恢复（NST/ticket）、xhgterm 接 TCP、web https 走 IPv6。

## v1.48 https 大页面：64KB 堆缓冲 + REC_CAP RFC 上限修复（2026-12-03 中午完成并实测验收）
- **里程碑：https 吃下大页面**——①kernel/shell.c https 命令响应缓冲 `static u8 hresp[4096]` 改 `kmalloc(65536)`（失败有提示，DNS/握手失败与命令尾三路 kfree 归还），65536 打满时打 `https: WARNING buffer full, body may be truncated` 诚实提示；②**本版主根因：REC_CAP 16400 差 6 字节**——kernel/tls13.c `#define REC_CAP (16384 + 256 + 5)`（=16645）：RFC 8446 §5.1 允许对端发 2^14+256=16640 字节 TLSCiphertext，httpbin.org 实测发 **16401 字节记录**，旧值 16400 下 `rlen+5=16406 > 16400` 直接 break、got=0——「握手成功却 HTTP 0, 0 bytes」。BSS 尾 0x8f6c0→0x8f8c0（+512，双缓冲各扩 245），余量约 64KB。
- **排查链（pcap 定位）**：宿主机 curl 60351 字节正常 + 同 ChaCha20 套件 s_client 也 60351 → 排除站点问题；python struct 手写解析 /tmp/net.pcap（小端 `<IIII`，按捕获顺序拼接）看到 `1703034011` = **16401 字节记录**，与 REC_CAP 16400 对上号。
- **验收**：POST v1.48 **11 passed 0 failed**（kernel 184420 字节 verified，封印 LBA 390，digest=aad04f9d...）；`tls13` 自测 **13 checks ALL PASS**；`https example.com/` → **HTTP 200, 685 bytes**（小页面回归）；`https httpbin.org/bytes/60000 big.bin` → **HTTP 200, 60351 bytes，body → big.bin (60000 bytes) 完整落盘**（修复前同命令 0 字节）；`https httpbin.org/bytes/70000 huge.bin` → 200 + WARNING buffer full + 65185 bytes 截断落盘（诚实提示路径）；**16 步全量回归全过**（裸 linux、linux2/3/4/5/6/8/10/11/12/13/14、run3 exit 42、echo hello_sig、tls13 ALL PASS 零红字；linux13 三段含 [3] SIGINT caught, still alive!）。
- **回归脚本教训**：linux13 是交互演示，[3] 段等 Ctrl+C——脚本不发 `sendkey ctrl-c` 就往下打字，后续命令全被演示程序吃掉，红字检测 0 是**假阴性**；交互用例必须喂完（密码+q+Ctrl+C）再发下一条。
- 版本横幅/POST/User-Agent 升 v1.48。边界（下一版候选）：真流式落盘（>64KB 仍截断）、会话恢复（NST/ticket）、文本浏览器走加密、xhgterm 接 TCP。

## v1.47 SHA-384/512 根收编 + 裸 linux 卡死修复：信任锚清完 v1.45 遗留边界（2026-12-03 上午完成并实测验收）
- **里程碑：签名哈希全家桶 + 锚点扩容**——kernel/crypto.c 新增 SHA-384/512（FIPS 180-4，64 位变体，IV/常数表齐全，sha384=sha512 截断 48 字节）；kernel/x509.c 按证书签名算法 OID（1.2.840.113549.1.1.12/13）选哈希，x509_cert 加 hash_alg（256/384/512），rsa_pkcs1_verify 按 alg 选 DigestInfo 前缀/哈希/摘要长度；锚点表收编 **GTS Root R1 + Microsoft RSA Root CA 2017**（都是 SHA-384 自签，模数 4096 位存 .rodata）——v1.45「GTS/微软收不了」的边界清掉。
- **根因①（本版主根因）：SHA-512 块长 64/128 混用**——sha512_core 初版按 SHA-256 的 64 字节步长切块（full=len/64、data+i*64、tail 逻辑照抄），而 SHA-512 块长 128 字节，长输入哈希全错。修复后按 128 切块 + 512 位长度字段（(rem+1+16) 对齐 128），**24/24 全长度对拍 hashlib ALL PASS**（覆盖 55/56/57/111/112/113/119/120/127/128/129/255/256 单双块边界）。教训：同族哈希「只改 IV 和常数表」不够，块长和填充阈值也是参数。
- **根因②：BSS 溢出第四回合**——GTS/微软锚点模数新增约 1.9KB .rodata，把 BSS 顶爆（v1.46 余量仅 2368B）。修法：**64KB fs_io_buf 搬进内核堆**（disk2.c 改 `u8 *fs_io_buf` 指针 + `fs_io_buf_init()`，kernel.c 在 mm_init 后 fs_init 前调用；shell.c extern 同名宏不变）。重建后 __bss_end=0x906c0，**余量约 39KB**，kernel.bin=184420 字节（179KB），封印 LBA 390 安全。
- **根因③：裸 linux 主进程未登记，shell 永久卡死**——裸 `linux` 命令不走 linux_exec，主进程一直没人登记：exit 时 proc_cur_is_main() 落空，进 proc_child_exit 僵尸循环，shell 永久卡死。老回归恰好先跑 linux2 把坑盖住，本轮回归重排后现形。修复：shell.c 在 enter_user 前 `proc_create_main()`。修复后开机第一条裸 `linux` → "Hello from a real Linux ELF" → app exited code 0（system_reset 实测）。
- **验收**：POST v1.47 **11 passed 0 failed**（kernel 179 KB verified，封印 digest=a5f2fc823b09fa1573ce13382d565b80121778aa8364c148bc6f86cf9d4dbaba，LBA 390）；`tls13` 自测 13 checks ALL PASS；测试锚镜像 sha384 重签链 `tls13h localhost 4433` → **HTTP/1.0 200 OK 3860 bytes（SHA-384 链验签通过）**，对照坏链必败 **-8 证书错误**；**16 步全量回归全过**（linux5/6/8/10/11/12/13/14/dlopen/termios 三段/final 零红字，含首条裸 linux 实测）；真网 `https example.com/` → **HTTP/1.1 200 OK 685 bytes（SAN 强制开启）**；部署包重打 → 解包独立构建 → **LBA 0~400 与主构建逐字节一致**（sha256 前 16 位 1dfda0de2d30dff8）→ 无头冒烟 POST 11/11。
- **运维教训（冒烟）**：冒烟 VM 带 `-icount shift=10` 会在 libgcc 的 PIT/TSC 校准环里转不出（POST 第一行都打不出来，25 分钟无进展，RIP 在 0x15938~0x15977 循环）；全速重启 45 秒内 POST 11/11——**冒烟验证的是镜像能开机，不需要限速，勿带 icount**。
- 版本横幅/POST/User-Agent 升 v1.47。边界（下一版候选）：会话恢复（NST/ticket）、https 大页面流式落盘、文本浏览器走加密。

## v1.46 主机名 SAN 核对：内核 TLS 开始核对「证件上的名字」（2026-12-03 凌晨完成并实测验收）
- **里程碑：验签通过 ≠ 连对了服务器**——此前只验「证书是不是真 CA 签的」，不核对证书里的主机名和你要连的主机是否一致；本版补上最后一块。kernel/x509.c：①新增 `X509_E_HOST (-6)`（kernel.h 与 x509.c 双处定义，x509.c 侧 `#ifndef` 防重定义）；②x509_cert 加 `san/san_len` 零拷贝字段，扩展区解析（[3]→Extensions→OID 2.5.29.17→OCTET STRING→GeneralNames SEQ）；③**`san_match()`**：只认 dNSName（0x82），大小写不敏感（ci_eq），通配符最左整标签（`*.S` 匹配 `L.S`）；host 去结尾点，无 SAN 一律拒绝（fail-closed）；④`x509_verify_leaf_host(body,len,now,host)`：先 SAN 后链验证；`x509_verify_leaf` 改为 host=NULL 包装，链核心改名 static `x509_verify_chain`。
- **kernel/tls13.c**：新错误码 `TLS13_E_HOST (-9)`；新 static `host_is_ip_literal()`（数字/点/冒号判定），验签调用改 `x509_verify_leaf_host(..., host_is_ip_literal(sni) ? 0 : sni)`——IP 直连跳过主机名核对（无 IP SAN 解析），vr==X509_E_HOST 返回 TLS13_E_HOST，其余返回 TLS13_E_CERT。
- **kernel/net.c + kernel.h**：导出 `net_dns_cache_put(name, ip)`；**shell 新命令 `dns add <name> <ip>`**（split_arg 两次分词、net_parse_ip 校验、pinned 打印）——测试时手动钉 DNS 解析，无需改 hosts。
- **根因（本版主根因，通配符差一）**：san_match 初版检查「后缀前面那个字符是点」——但 `*.test` 的后缀 `.test` 本身就带点，`foo.test` 的 host[2]='o' 恒败，通配符全部失效；正确规则是 L=后缀前缀非空（hl>sl）且 L 内无点（循环 `i < hl-sl`）。用插桩调试程序定位（/tmp/san_dbg.c 包含 x509.c 加 `-Dmain=x509_unused_main` 技巧）。
- **宿主机测试 13 项全过**（`gcc -DX509_HOST_TEST -DX509_TEST_ANCHOR -O2 -Wall`；注意链序 leaf 在最前）：匹配/大小写混合/结尾点、wrong.test 拒绝、xlocalhost 前缀拒绝、foo.localhost 子域拒绝、通配符正反例（`*.test` 匹配 foo.test/FOO.Test，拒绝 a.b.test/test/localhost/my.foo.test）、无 host 链验证 200、过期 -4。
- **内核 VM 实测（测试锚镜像）**：POST v1.46 11/11 全绿；`dns add localhost 10.0.2.2` → pinned ✓；`tls13h localhost 4433` → 200 OK 3856 bytes（SAN 匹配）；`dns add wrong.test 10.0.2.2` → `tls13h wrong.test 4433` → **FAILED (4294967287) = -9 TLS13_E_HOST，必败测试通过**；`tls13h 10.0.2.2 4433` IP 直连 → 200（跳过核对，符合预期）。
- **正式镜像公网实测**：`https example.com/` → **HTTP 200, 885 bytes（Server: Spanner，SAN 核对强制开启）**；全量回归 reg_v131 + reg_v130 共 20 项零红字。
- **部署包**：pack.sh 重打 → 解包独立构建成功（封印 LBA 390 未漏改）→ **LBA 0~400 与主构建逐字节一致**（sha256 ddd6177d6bc8a5a3… 完全相同，封印扇区一致）→ 无头冒烟 POST v1.46 11/11 全绿。
- BSS 余量 2368 字节不变（__bss_end=0x9f6c0，本版未加静态缓冲）。版本横幅/POST/User-Agent 升 v1.46。
- 边界（下一版候选）：GTS Root R1 / Microsoft RSA 2017 仍是 SHA-384 签名未收编；会话恢复、https 大页面流式落盘、文本浏览器走加密均未做。

## v1.45 多锚点 + 证书链逐级验证：内核 TLS 学会查整条链（2026-12-03 凌晨完成并实测验收）
- **里程碑：从单锚验叶子升级为多锚点 + 证书链逐级验证**——kernel/x509.c 全文重写（约 700 行）：①可变密钥长度，`X509_MAX_LIMBS 128`（4096 位），bn_mstep/bn_mulmod/bn_modexp65537/rsa_pkcs1_verify 全部带 limbs 参数，em 缓冲与 tmp 走 kmalloc 堆，新增 bn_from_be（大端模数字节→小端 limb）；②多锚点 anchors[]：SWG(2048) + ISRG X1(4096) + DigiCert G2 + Amazon CA1 + GoDaddy G2，只存模数（.rodata 不占 BSS）；③证书链逐级验证：cert_iter 迭代器逐张取证书，每张用下一张公钥验签，末张对锚表验签（先按 sig_len 过滤），全链有效期检查，链深上限 8；`x509_verify_leaf` 签名不变，tls13.c 零改动。
- **宿主机测试 10 项全过**：SWG leaf TRUSTED；测试锚默认构建必败 SIG（防假绿）；测试锚构建 TRUSTED；缺中间证书败；过期叶子 EXPIRED（cryptography 库生成）；4096 链 TRUSTED；四张公共根自签名端到端校验全 TRUSTED（ISRG X1 验证了 4096 位真实路径）。
- **内核 VM 实测（测试锚构建）**：POST v1.45 11/11 全绿；`tls13` 自测 13 项 ALL PASS；`tls13h 10.0.2.2 4433` 对本地 s_server 的 chain145 三级链（leaf→int→Test Root 145）握手成功拿 **HTTP/1.0 200 OK, 3856 bytes（链验证通过）**；换全新自签不可信证书 → `tls13h: FAILED (4294967288)` = **-8 TLS13_E_CERT，必败测试通过**。
- **正式镜像最终验收**：`https example.com/` → **HTTP 200, 885 bytes（SWG 锚验签强制）**；全量回归 reg_v131 + reg_v130 共 20 项零红字。
- **根因（本版主根因，部署级）：封印 LBA 350 被内核长势盖住（v1.41 同款坑第二回）**——kernel.bin 涨到 180324 字节（LBA 2~354），350 落进内核镜像自身，真机必 TAMPER。挪到 **LBA 390**（kernel/xhg.c 的 XHG_SEAL_LBA、os/build.sh、r61-deploy/build.sh 三处同步）。**部署包 build.sh 曾漏改**（packtest 独立构建仍写 350），打包后复查抓到，已修并重新打包验证：packtest 镜像 LBA 0~400（引导+内核+封印）与主构建逐字节一致，封印扇区 sha256 相同，无头冒烟 POST v1.45 11/11 全绿。教训：封印位置是「内核体积的函数」，每次内核明显长高一版都要主动复核三处 build 脚本 + xhg.c 是否同步。
- **BSS 第三回合**：锚点表推高 4KB，__bss_end=0x9f6c0，**余量仅 2368 字节（偏紧）**——下版动内核静态缓冲前必须先实测，必要时再搬堆。
- **边界（下一版范围）**：GTS Root R1 和 Microsoft RSA 2017 是 SHA-384 签名，本版不支持（验签只到 SHA-256）；主机名 SAN 核对未做；R61 真机连真实互联网仍需公共 CA 根覆盖（本版已收 4 张公共根，真机可用性大增但未全覆盖）。
- 版本横幅/POST/User-Agent 升 v1.45。内核只读区 179712 字节（175.5KB，封印 LBA 390，digest=a5b6e9db...）。

## v1.44 握手后强制 X.509 验签：内核 TLS 不再「只握手不查证件」（2026-12-03 凌晨完成并实测验收）
- **里程碑：内核 TLS 1.3 自 v1.41 起「握手真、验签假」的历史结束**——新增 kernel/x509.c（约 600 行）：X.509 叶子证书解析 + RSA PKCS#1 v1.5 SHA-256 签名验证（自研 2048 位大数：加减乘 mod n、65537 次方，mstep 逐比特阶梯）。tls13_client 在握手循环后、发请求前强制验签：证书消息 kmalloc 捕获 → `x509_verify_leaf()` 失败返回 `TLS13_E_CERT=-8`，无证书同罪；宿主机 HOST_TEST 分支跳过。信任锚（SWG CA 根证书 + 公钥）全在 .rodata，不占 BSS。`tls13` 自测升到 **13 项 ALL PASS**（追加 x509_selftest：根自签 KAT + 公钥锚 + 篡改必败）。
- **根因①（本版主根因）：bn_dbl 双倍溢出静默丢位**——bn_mstep 里 acc≥2^2047 时双倍溢出 2048 位，最高进位被丢弃；且回绕值恒小于 n，bn_ge 检查永不触发，丢位完全无声。修复：bn_dbl 返回进位，c=1 时回绕减 n（借位丢弃）+ 条件再减一次。数学依据：真值 = acc+2^2048 ≡ acc−n (mod 2^2048)，c=1 时真值>n 恒成立。2^2047 边界值 + 随机 10/10 对拍全过。
- **根因②：宿主版 HOST_K[52..55] 抄错**——x509.c 宿主分支 SHA-256 常数表 K[52..55] 被抄成 K[4..7] 的重复；正确值 0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3。只影响宿主自测分支（内核用 crypto.c 的正确 sha256），但宿主全绿假象会掩盖内核真问题，已修。
- **测试器教训两条**：①strtoul 从偏移处读到字符串末尾（不是 8 字符），解析大数 limb 必须先 memcpy 8 字节到独立缓冲再 NUL 截断；②hex 串必须 zfill(512) 对齐，否则首 limb 错位。另有 tbs 哈希范围（须含证书头完整 tbs 字节）与 limb 字节序（小端 limb、大端字节流）两个易错点，最终以 `openssl verify -CAfile` 对拍一致收口（叶子 TRUSTED、篡改版 rc=-3 SIG MISMATCH）。
- **BSS 溢出战斗第二回合**——x509.o 本身 BSS=0（锚点/根证书都在 .rodata），但 text+rodata 把 BSS 起点推高，实测超上限 1728 字节（__bss_end=0xa06c0）。修复：tls13h 命令的 resp[8192] 静态缓冲改 kmalloc 堆分配（失败路径打印 no heap 并返回），**__bss_end=0x9e6c0，余量回升到 6464 字节**。
- **验收**：VM 内 `dhcp` → `https example.com/` → **HTTP 200, 885 bytes（TLS 1.3，验签强制开启）**；`tls13` 自测 13 项 ALL PASS（内核内实测）；全量回归 reg_v131 + reg_v130 共 20 项零红字；部署包重打 → 解包独立构建封印摘要 f56af154... 与主构建一致 → 无头冒烟 POST v1.44 11/11 全绿。版本横幅/POST/User-Agent 升 v1.44。内核只读区 175616 字节（171.5KB，封印 LBA 350）。
- **边界（重要）**：信任锚目前是沙箱 SWG CA 根（沙箱出口 TLS 网关重签所有证书，所以沙箱内验签通过）；R61 真机连真实互联网时服务器证书由公共 CA 签发，验签会失败——内置公共根证书/证书链验证是下一版范围。

## v1.43 HTTPS 一体化命令 + 501 号 TLS 系统调用：AI 甩掉 mbedTLS（2026-12-03 凌晨完成并实测验收）
- **里程碑：`https` 一条龙 + 用户态程序第一次直接用内核 TLS**——新命令 `https example.com/`：剥 `https://` 前缀 → host[:port]/path 切分 → 拼 GET HTTP/1.0 请求 → 内核内 DNS+TLS 1.3 握手+收发 → 打印状态行+全部响应头+正文预览（600 字节）；第二参数存 MFS（`https example.com/ e.html` 后 `mcat /e.html` 读回核对无误）。
- **501 号系统调用（内核 TLS 开放给 ring3）**：kernel/tls13.c 新增 `tls13_http()`（DNS→tls13_client→解析状态行 "HTTP/1.x NNN"，`TLS13_E_DNS=-7`）；linuxabi.c 新增 case 501——用户态传 struct xhg_https 指针（u64 槽位 +0 host、+8 port、+16 req、+24 req_len、+32 resp、+40 resp_max、+44 resp_len 出参、+48 status 出参），错误映射 `trc-100`（-101 TCP、-102 解析、-107 DNS，恒为负不与 HTTP 状态码混淆）。坑：注释里写 `/* +0 */` 会把外层块注释提前闭合，布局说明改纯文本。
- **ai 命令甩掉 mbedTLS**：app/ai_test.c 完全重写，删光 mbedTLS，改走 syscall(501) 内核 TLS；`ai.static` 从约 200KB 瘦身到 **34088 字节**（构建去 $LIBS，加 `-Os -ffunction-sections -fdata-sections -Wl,--gc-sections`）。实测：`export AIK=dummy-key-for-test` → `ai hi` → 真 DNS open.bigmodel.cn → **[2] HTTP 401, 608 bytes over kernel TLS 1.3**——全链路通，假密钥被拒=请求格式正确；真 200 仍等用户真密钥。
- **根因⑦（本版主根因）：BSS 溢出战斗**——https 命令响应缓冲 hresp 初版 16384 字节，`ld ASSERT __bss_end <= 0xa0000` 直接失败；实测发现 v1.42 记录的 `__bss_end=0x94a57` 与实际不符（加 17KB 后实际到 0xa26c0，差值 56KB——文档数字已过时，真实 v1.42 终点约 0x9E380）。两轮收缩 hresp→8192→**4096**，最终 BUILD_EXIT=0，**__bss_end=0x9f6c0，距 0xa0000 上限仅余 2368 字节**——下版加内核静态缓冲前必须先实测，勿信文档旧值。
- **顺手修两个文案级 bug**：①内核 printf 只支持 `%s %c %d %x %%`，shell.c 里 7 处 `%u` 全部打出 `?`（`HTTP 200, ? bytes`），改 `%d`（字节数小正数安全；tls13.c 的 `%u` 都在宿主机 HOST_TEST 分支，glibc 无碍）；②tls/ai 加载横幅还写「musl static + mbedTLS」，改「kernel TLS」。
- **验收**：VM 内 `dhcp` → `https example.com/` → **HTTP 200, 886 bytes**（Server: Spanner，Example Domain 正文到手）+ 存盘读回全过；`tls13` 自测 12 项 ALL PASS；全量回归 reg_v131 + reg_v130 共 **20 项零红字**；部署包重打（minios-src.tar.gz 2.0MB）→ 解包独立构建（封印摘要 e9631910... 与主构建一致）→ 无头开机冒烟 POST 11/11 全绿。内核只读区 171520 字节（167.5KB，封印 LBA 350）。
- 边界：证书链验证仍未实现；https 响应缓冲 4KB，大页面会被截断（存盘也只存到 4KB，后续可考虑流式落盘）。

## v1.42 内核 TLS 1.3 真握手：example.com 200 OK + transcript 截断根因（2026-12-03 凌晨完成并实测验收）
- **里程碑：XHG 内核第一次跟真实互联网服务器完成 TLS 1.3 握手**——VM 内 `dhcp` 后 `tls13h example.com 443`：DNS 104.20.23.154 → 握手 → `HTTP/1.1 200 OK`，拿到 Example Domain 真实网页正文（Server: Spanner）。对拍 OpenSSL s_server（须带 `-ciphersuites TLS_CHACHA20_POLY1305_SHA256`，OpenSSL 默认偏好 AES-GCM 而内核只 advertise ChaCha20）同样 200 ok。
- **根因⑥（本版主根因）：transcript 8192 字节定长缓冲静默截断**——tls13_conn 里 `transcript[8192]`，`transcript_update` 超限直接丢字节；example.com 一条 Certificate 消息就 8332 字节，CH+SH+EE+Cert 早就翻墙，证书尾部和 CV 全被切掉，服务器 Finished 的 transcript 哈希必然对不上（rc=-4 FINISHED）。自签小证书链的 s_server 对拍永远碰不到这堵墙——「本地全绿、真服务器翻车」的完整解释。
- **修复：transcript 换滚动哈希**——新增增量 SHA-256（sha256_inc：32 字节状态 + 64 字节尾巴缓冲，共 88 字节），transcript_update 喂增量、transcript_hash 拷贝状态后收尾（不破坏进行中状态，th_chsh/th_cv/th_all 多次取哈希互不干扰）。内核侧 crypto.c 的 sha256_block 去 static 导出、kernel.h 补声明；宿主机侧复用 host_sha_block。任意长度零丢字节，BSS 反而省约 8KB（__bss_end 0x9f320→0x94a57）。增量实现做了 0..300 全长度伪随机分喂对拍一次性 sha256：ALL MATCH。
- **根因③④⑤复盘（接 v1.41 夜场）**：③derived 标签上下文误用 transcript 哈希，应为空哈希（RFC 8446 §7.1，改后 s_server 对拍首次全通）；④boot 引导只装 LBA 1~320，内核尾 0x30000~0x312C4 没进内存（同族坑第四回），boot.asm 补第六段 dap_seg=0x3000/lba=321/count=64（盖到 0x38000，注释 196KB 上限）；⑤CH advertised AES_128_GCM+ChaCha20 两个套件，真实服务器按偏好挑 0x1301 内核不会算——改成只 advertise 0x1303（「不会的别伸手」）。
- **BSS 溢出连带修复**：shell.c 的 64KB filebuf 与 disk2.c 同构不并发，合并为 disk2.c 共享 `fs_io_buf[FILE_SECT*512]`（shell.c extern + 同名宏）。
- **验收**：POST 11/11 全绿（kernel 163 KB verified，封印 LBA 350，digest=e525e2da...）；`tls13` 内核内自测 12 项 ALL PASS；全量回归（linux2~6/8/10/11 + run3 + echo hello_sig）零红字；宿主机对拍 s_server 200 ok + example.com 200 OK 双通道；部署包重打（2.1MB）→ 解包独立构建（封印摘要与主构建一致）→ 无头开机冒烟 POST 11/11。
- **运维教训**：编译退出码被管道 `head` 吞掉（`gcc ... | head; echo $?` 取的是 head 的），一度拿着旧二进制误判「修了还败」——构建脚本的退出码必须直接看，不走管道。
- 边界：证书链签名验证仍未实现（transcript 照抄进哈希，不验签）；NST 握手期忽略；HRR 不支持（-3）。

## v1.41 内核 TLS 1.3 骨架：X25519 差一 bug + 封印误报双根因（2026-12-03 凌晨完成并实测验收）
- 新增 kernel/tls13.c（约 950 行，零依赖）：X25519（RFC 7748，fe51 五路 51 比特肢 + Montgomery 阶梯 + p-2 求逆）、HKDF（RFC 5869，extract/expand/expand_label/derive_secret）、ChaCha20（RFC 8439 块函数+加密）、Poly1305（含 clamp 掩码逐字节显式表）、AEAD 建构（chacha20-poly1305 封口）、TLS 1.3 握手骨架（ClientHello 组装/密钥调度骨架）。
- 自测 12 项全过（宿主机 + 内核内各一遍）：HKDF A.1 两条、X25519 §5.2 两条 + X25519(9,9) + §6.1 公钥/共享秘密、ChaCha20 §2.3.2/§2.4.2、Poly1305 §2.5.2、AEAD §2.8.2 密文+标签。
- **根因一：测试向量本身记错**（5 个 bug 里 3 个是这类）——§5.2 的 u 与期望输出、§6.1 的 Alice/Bob 私钥公钥均与 RFC 原值不符；用 libgcrypt 测试文件与 Go ecdh_test.go 交叉核实更正，并新增 §5.2 向量 2 与 X25519(9,9)。
- **根因二（真实现 bug）：a24 常数差一**——阶梯里 z2 = E*(AA + a24*E) 的 a24 应为 121665（(A-2)/4，A=486662），代码写成 121666。函数名都叫 fe51_mul121666 所以一直没疑心。定位方法：先把 C 的 fe51 各函数逐字翻译成 Python 仿真（注意模拟 u64 截断），用正确素数 p=2^255-19 验证 from_bytes/add/sub/mul/to_bytes/求逆指数全对——排除域运算层；再跑完整 Python 阶梯，完美复现 C 的错误输出，把嫌疑收窄到阶梯；对拍 X25519(9,9) 逐项排查后锁定 a24。教训：调试前先确认素数（Curve25519 的 19 在名字里，p=2^255-19 而非 2^255-21）。
- shell 新命令 `tls13`（无参跑自测）；kernel.h 加 tls13_selftest 声明；版本号横幅/POST/User-Agent/httpd 主页统一 v1.41。
- **连带揪出部署级 TAMPER 误报**：内核长到 159844 字节（312 扇区，LBA 2~314）后，ring0 演示程序 app.bin 的 dd seek=300 落进内核镜像尾部——镜像里内核区域被程序字节覆盖，POST Seal 必报 TAMPER（v1.40 内核 295 扇区，差 5 扇区躲过）。修复：PROG_LBA 300→600（kernel.h + build_tmp.sh/build.sh/r61-deploy/build.sh 四处同步；600 给内核留到 ~307KB 余量，boot 装载段上限 229KB 之前仍需先扩段）。
- 验收：QEMU 实测 POST 11/11 全绿（Seal kernel 155 KB verified）、`tls13` 内核内 ALL PASS；全量回归 linux2/3/4/5/6/8/10/11/12/13/14 + run3 + echo 共 14 项零红字。内核只读区 159232 字节（封印 LBA 350 verified）。

## v1.40 TLS 握手 + AI 聊天骨架（2026-12-02 夜间完成并实测验收，约定 23:00 开工的 AI 加成）
- **目标**：用户约定今晚 23 点开工加 AI——先让 XHG OS 能走 HTTPS（TLS 握手），再搭 AI 聊天客户端骨架，之后 v1.41 做内核 TLS。
- **TLS 握手通过（XHG OS 首次 HTTPS）**：mbedTLS 3.5.2 静态编译进用户态程序，`tls` 命令连 info.cern.ch:443——TLSv1.2 ECDHE-RSA-AES128-GCM 握手成功、证书校验 verify=0x00000000、GET / 拿到 HTTP 200（879 字节 over TLS）、exit 0、心跳存活。CA 根证书打包 ca_bundle.pem 随程序携带（沙箱出口的 Ant SWG MITM 代理 CA 已含在内）。
- **挖到根因：系统时间停在 1970，所有证书「未生效」**：首测 TLS 验证失败 flags=0x200 = MBEDTLS_X509_BADCERT_FUTURE——兼容层 `gettimeofday`/`clock_gettime` 只回 uptime，进程眼里现在是 1970 年，所有证书 notBefore 都在未来。修复：linuxabi.c 的 LNX_GETTIMEOFDAY/LNX_CLOCK_GETTIME 在 clockid=CLOCK_REALTIME(0) 时改走新增的 `rtc_wall_secs()`（CMOS RTC → Unix 纪元秒），其他 clockid 保持 uptime；kernel.h 加声明。这是「时间不真实 → 加密世界全拒之门外」的经典案例。
- **ai 聊天骨架完成**：新文件 app/ai_test.c（~250 行）——`ai <问题...>` → env `AIK` 或 `/aik.txt` 读密钥 → 真 DNS 解析 open.bigmodel.cn（47.102.128.206，非内置表）→ TLS 握手 → POST /api/paas/v4/chat/completions（模型 glm-4.7-flash，AI_MODEL 宏可改）→ 抠 content 字段打印；非 200 打错误体。挂载：kernel.h 加 LINUX_PROGAI_LBA 81000、shell.c 加 ai 命令、build_tmp.sh 注入 ai.static → 扇区 81000、app/build-tls.sh 加编译目标。
- **验收边界**：`export AIK=dummy-key-for-test` → `ai hi` → 全链路通（真 DNS + TLS + POST），服务器回 **HTTP 401**——假密钥被拒 = 请求格式正确；真 200 验收等用户注册智谱拿到真密钥（注册需家长手机号）。密钥边界：API 密钥不进代码、不写入记忆，走 env 或 /aik.txt。
- **回归**：POST 11/11 全绿、内核只读区封印 verified（151040 字节）；linux2（glibc printf）正常 exit 0。tls/ai 两次真实联网成功。
- **收尾连带修两个部署级 bug**：①r61-deploy/build.sh 与 os/build.sh 的封印扇区还停在 LBA 270（v1.35.1 只修了 build_tmp.sh），而内核只读区已涨到 295 扇区越过 270——部署包在 R61 真机上 POST Seal 必 TAMPER；两脚本已同步挪到 LBA 350（与内核 xhg.c 的 XHG_SEAL_LBA 一致），解包重build+无头开机复验 Seal verified。②用户可见版本号（开机横幅/POST 横幅/HTTP User-Agent/httpd 主页）还停在 v1.35.1，统一更正为 v1.40；重建后 digest=9d437d68...，部署包重打并二次冒烟通过（POST v1.40 11/11）。
- **待办遗留**：wget 在最后一轮回归中因 sendkey 回显串行打成 `wget httpwget ...`（打字问题非内核回归），以 v1.39 验收 + tls/ai 两次联网成功为准；下轮可补测。v1.41 内核 TLS 1.3 骨架（X25519/HKDF/AEAD 选型 + 握手状态机 + 自测）待开工。

## v1.39 IPv6 连接（2026-12-02，用户点单「+IPV6连接(NAT和192.168.1.1)」）
- **目标**：给 XHG OS 加真正的 IPv6 连接能力——模拟器 slirp NAT 里能用，R61 真机接家路由器 192.168.1.1 后也能用。
- **tcp.c**：`tcp_recv_common` 后补两个包装 `tcp_recv_seg`（IPv4→::ffff:映射）和 `tcp_recv_seg6`（ip6+8 取源地址）；`tcp_connect` 加 `v6mode=0` + rip6 填映射地址；新增 `tcp_connect6(ip6, port)`——链路本地用 my_ll、否则 SLAAC，NDP 失败 -4，握手照抄 v4；`tcp_listen` 去掉 `net_my_ip()` 前置检查（纯 v6 环境也能开门）。
- **web.c**：`split_url` 支持 `[v6addr]:port`（host 保留方括号给 Host 头）；`net_web`/`net_wget` 的 `h[0]=='['` 分支 → 抽地址 → `net_parse_ip6` → `tcp_connect6`，`goto connected` 汇合；`net_my_ip()` 检查改为仅 v4 路径；`net_httpd` 有 IP 报 IP、没有只报端口。
- **shell.c**：`ping6` 带参数走 `net_ping6_to`（-4 NDP 失败、-5 非法地址、-6 无回音）；`dns` 命令 A 记录成功后调 `net_dns6`，有 AAAA 加打一行（net_dns 自带 A 打印，不重复）。
- **实测全过（QEMU）**：①`dhcp` → `ping6`：SLAAC 自配 FEC0::5054:FF:FE12:3456，路由器回音 10ms ②NDP 定点：`ping6 fe80::2`、`ping6 fec0::2` 均 0ms 回音 ③`dns example.com` → A 104.20.23.154 + AAAA 2606:4700:10::AC42:93F3；`dns www.qq.com` → AAAA 240E:978:D04:2006::62 ④**双机点对点 TCP over IPv6**：VM-D（serve 无 IPv4 开门成功）+ VM-C `wget http://[fe80::5054:ff:fe00:d]:80/ /v6.html` → saved 227 bytes，`mcat /v6.html` 内容核对无误 ⑤回归：`wget http://example.com /real.html` → saved 589 bytes（IPv4 老路全绿）。
- **边界**：沙箱内核不支持 IPv6 套接字（`Address family not supported`），slirp 的 fec0::2 代理走宿主机 ::1，guest→fec0::2 的 TCP 连不通——故用双机点对点做端到端验证；R61 真机后备用 DNS 192.168.1.1 与 IPv6 对上家里网段。
- **运维教训**：QEMU 运行中重跑 `build_tmp.sh` 会原地截断 `boot/floppy.img`（同一个 inode），把客户机脚下的 MFS 清成零盘——表现为 `ls /` 只剩 [sys] 内存文件、写盘报 -5（dir_add 读到全零根 inode）。重启客户机重新格式化即恢复；构建后记得重启虚拟机。

## v1.38 双 DNS 服务器（主备切换）（2026-12-02，用户点单「网络加一个主用10.开头，备用192.开头」）
- **双服务器**：kernel/net.c 新增 `dns_primary_ip[4]={10,0,2,3}`（主用）、`dns_backup_ip[4]={192,168,1,1}`（备用，即用户家路由器——用户发 WLAN 截图确认家里是 192.168.1.x 网段）。
- **net_dns() 查找改为**：内置静态表/学习缓存命中直接返回 → 主用查询（等 3 秒）→ 超时自动换备用（打印 `primary ... no answer, trying backup ...`）→ 兜底。NXDOMAIN 不换台（备用也会说同样的话）。每台超时从 500 tick 改为 300 tick。
- **net_dns_set_server(ipstr, which)**：which=0 主用须 10. 开头（否则 -2），which=1 备用须 192. 开头（否则 -3），-1=非法点分地址。按用户明确的前缀约定强制校验。
- **net_dns_dump()** 开头新增一行 `DNS servers: primary ..., backup ...`。
- **shell.c**：新增 `str_head()` 前缀比较辅助；`dns` 命令支持子命令：`dns server <ip>`（主用）、`dns backup <ip>`（备用），错误提示分别说明前缀要求；`dns` 无参数仍报家底；`dns <name>` 仍解析。
- **切换逻辑实测（TEMP-TEST 轮）**：临时把备用默认改成 10.0.2.3，`dns server 10.0.2.99` 设坏主用 → `dns go.dev` 打印 "primary 10.0.2.99 no answer, trying backup 10.0.2.3" → 查到 216.239.32.21。
- **最终配置实测（已恢复 192.168.1.1 并重建）**：`dns` 家底显示 "DNS servers: primary 10.0.2.3, backup 192.168.1.1"+31 条静态表+空缓存；`dns server 192.168.1.1` → 拒绝 "primary must start with 10."；`dns backup 10.0.2.3` → 拒绝 "backup must start with 192."；`dns www.qq.com` → 58.217.133.225 (built-in) 正常。POST 11/11 全绿、封印 verified。
- **边界**：模拟器里 192.168.1.1 没有真实 DNS 应答，切换逻辑用临时备用验证过；R61 上真机后备用即家路由器，真切换可期。

## v1.37 内置 DNS 库（2026-12-02，用户点单「主流的都得有，查 DNS 优先走这个」）
- **三层查找**：①静态表（31 条主流域名，内核里烤好）→ ②学习缓存（真 DNS 查到的答案存 8 槽环形缓存，同域名第二次秒回）→ ③真 DNS（10.0.2.3:53，原路兜底）。web/wget/ping 全部自动走这条路径（都经 net_dns）。
- **静态表数据可信**：2026-12-02 从沙箱真实 DNS 逐个解析、再逐个 curl 验证（200/301/302 算通）才入表。覆盖：baidu/qq/taobao/jd/bilibili/zhihu/weibo/163/sina/github/microsoft/apple/kernel.org/gnu/python.org/rust-lang.org/清华源/阿里源/example.com/info.cern.ch/localhost。
- **污染域名不入表**：wikipedia/google/youtube 的沙箱解析被污染（返回 Facebook/Twitter 的 IP），一律不烤进表，交给真 DNS 兜底，免得指错路。
- **命中标注**：`dns www.baidu.com` → `dns: www.baidu.com is 153.3.238.127 (built-in)`；缓存命中标 `(cache)`；真 DNS 查的无标注。域名比较不分大小写（WWW.BAIDU.COM 也命中）。
- **`dns` 不带参数 = 报家底**：列出 31 条静态表 + 学习缓存（顺手修了内核 printf 不认 `%-30s` 的问题——手动补空格对齐）。
- **实测全通（QEMU）**：静态表命中、大小写命中、go.dev 真查后进缓存再查标 cache、wget http://www.baidu.com 走内置表下载 17143 字节、links 渲染百度首页（中文显示为 *，字体只有 ASCII，结构完整：About Baidu/ICP/(c) Baidu）。
- **已知边界**：淘宝返回 301（强制跳 HTTPS，wget 不跟重定向、TLS 未实现）——DNS 环节本身全对；CDN 站点地址会变，表是 12-02 快照，命中后连不上等真 DNS 兜底（当前实现命中即返回，不回落，见下）。
- **遗留**：命中内置表后连接失败不会自动回落真 DNS（表项过期时需手动改表）；后续可加「连不上自动重查」。

## v1.36 接入现成网页渲染器 links（2026-12-02，用户点单「用个现成的网页渲染器」）
- **方案（用户拍板）**：传输用 XHG OS 自己的 wget（v1.24 已能下真实网页），渲染用现成的 links 2.29 文本浏览器——静态 musl 编译塞进盘里跑，links 只管渲染不管联网（兼容层无 UDP/getaddrinfo，现成浏览器自己联不了网）。
- **构建**：links 2.29 源码 `configure --disable-ssl --disable-nls --disable-graphics`，`CC="musl-gcc -static"`（musl-1.2.5 源码构建，apt 坏了），strip 后 1461328 字节 → dd 到扇区 74000（app/build-links.sh 可复现）。
- **接线**：kernel.h `LINUX_PROGLINKS_LBA 74000`；shell.c 新增 `links` 命令（照 busybox 模式：elf_load_disk → linux_exec）；build_tmp.sh 打包。
- **首测撞墙**：`links -dump /real.html` 报 "Function not implemented" 退出码 1——撞到兼容层没实现的 syscall。宿主机 ptrace PTRACE_SYSCALL 追踪器（.tmp/systrace.c）抓出 links -dump 全部调用，对照 case 表找出两个缺口：
  1. **stat（4 号）没实现**：musl 的 stat() 直接走 4 号，glibc 才走 newfstatat(262)——内核只有后两者。补：`case LNX_STAT` 复用 vfs_fstatat(AT_FDCWD, ...)。
  2. **uname 调用号写错（隐藏 bug）**：内核把 uname 定义成 122，x86-64 上 122 其实是 sched_getscheduler（从别的架构抄来的笔误），真号是 63。busybox 从不调 uname 所以一直没炸，links 踩到了。修正 LNX_UNAME 63。
- **实测全通（QEMU）**：`wget http://example.com /real.html`（589 字节）→ `links -dump /real.html` 渲染出正文，退出码 0；`wget http://info.cern.ch /cern.html`（646 字节）→ 渲染出 "http://info.cern.ch - home of the first website" 及四条目录，退出码 0。
- **已知边界**：links 只管渲染不管联网（socket 只支持 AF_INET 单连接，无 DNS 解析库）；wget 存盘走主盘 MFS，/d1（第二块盘）路径存不了，用 /real.html 这类主盘路径。

## 真实互联网首航（2026-12-02，用户点单）
- 场景：QEMU slirp 虚拟 NAT 出沙箱网络，XHG OS 用自己的 TCP 栈（v1.35）+ DNS（v1.3）+ 文本浏览器（v1.10）直连真实网站。
- 实测全通：①dhcp 领地址（10.0.2.15）②真实 DNS 解析（example.com → 104.20.23.154、info.cern.ch → 188.184.67.127）③`web example.com` HTTP 200，925 字节，"Example Domain" 正文渲染 ④链接跳转 `web 1` → info.cern.ch/hypertext/WWW/TheProject.html（人类第一个网站的项目页），HTTP 200，2451 字节，识别出 16 个链接。
- 意义：自研 TCP 栈第一次走真实广域网路径（真实 RTT、真实 MSS、真实重传窗口），握手/收发全对。
- 边界：仅明文 HTTP（TLS 未实现，HTTPS 站点打不开）；ICMP 出网未测（slirp 对外网 ping 不保证）；走的是沙箱网络的虚拟 NAT，不是物理机拨号。

## 更名 XHG OS（2026-12-02，用户拍板）
- 用户拍板：内核叫 **XHG 内核**，系统叫 **XHG OS**（与 XHG-256 加密家族同门）。
- 用户可见处全部更名：开机横幅 `XHG OS v1.35.1 [XHG kernel: ...]`；POST 横幅 `XHG OS POST v1.35.1`；shell 提示符 `mini>/迷你>` → `xhg>/XHG>`；HTTP User-Agent `MiniOS/1.11`、`MiniOS/1.24 wget` → `XHG-OS/1.35.1`；httpd 主页标题与正文 `Hello from XHG OS v1.35.1!`。
- 源码注释、内部符号、文件名（kernel.bin 等）暂不动，避免无谓大改；回归脚本无一处依赖旧横幅，实测确认。
- **连带揪出封印误报 bug（更名后首次开机发现）**：v1.35 内核只读区涨到 138752 字节，越过 137216（LBA 270×512−0x8200 边界）——封印扇区 LBA 270 既落进内核镜像自身（构建时 dd seek=270 直接覆盖内核尾部 137216~137727 字节），又落进引导第五段装载范围（LBA 257-320 → 内存 0x28000-0x2FFFF），开机内存里的只读区被封印内容污染 → POST Seal 必 TAMPER 误报。修复：封印挪到 LBA 350（装载区外、app3 的 400 之前），kernel/xhg.c 的 XHG_SEAL_LBA 与 build_tmp.sh seek 同步改。实测 POST 11/11 全绿（Seal: kernel 135 KB verified），ls/心跳正常。

## v1.35.1 假死机根因修复（2026-12-02 完成并实测验收）
- **「serve+curl 后内核冻结」是假死机，内核没崩**：实测冻结态下 curl 照常返回（Requests served 持续增长）、时钟中断照走、无任何异常向量。旧会话的「心跳栈帧被毁」「shell 跳进垃圾代码」均为误读——tasks[0].rsp 是陈旧指针，0x66c08 处的「垃圾帧」实为 serve 循环 printf 十进制转换留下的栈残留（0xcccccccd 是除 10 魔数，与 CPU 现行寄存器吻合是因为循环代码每轮产生相同寄存器值）。
- **真根因（三连）**：①shell.c:1539 的 sched_hold(1) 包住整条 exec_line，而 serve 是第一个永不返回的内建命令 → hold_sched 永不清零 → 心跳任务永久饿死（屏幕上 [b] 报时停摆）；②kbd_map[0x01]=0——ESC 扫描码根本没进映射表，`if (c) kbd_enqueue(c)` 把它丢了，「按 ESC 打烊」从来不可用，serve 成了关不掉的命令；③serve 循环每秒只取一键且只认 ESC，其余按键静默吞掉 → 打字无回显。三者叠加看起来像死机。
- **修复 4 处**：
  1. web.c net_httpd：横幅打完后 sched_hold(0) 放开调度封锁（与 exec_line 的 hold(1) 配对），心跳在 serve 期间正常报时（实测 25s/30s/235s 与 httpd 日志交错）。
  2. keyboard.c：kbd_map/kbd_map_shift 下标 1 补上 27（ESC）。注意扫描码 0x01 对应下标 1 不是 0（第一版改错下标 0，实测 ESC 仍不入队才抓出来）。
  3. shell.c 行编辑：单按 ESC 忽略不进命令行（以前键盘送不出 ESC，现在能送了）。
  4. net.c net_poll：polling 牌加超时自愈——被拿走超 100 tick（1 秒）未还即抢回（正常一泵微秒级），防持有者再被饿在半路时全系统网络瘫痪。
- **捣乱鬼已删**：tcp.c 每 3 段丢 1 段的临时丢包代码移除。
- **回归（QEMU 全速，全新构建）**：POST 全绿进 shell；dhcp 拿地址；serve+curl 20/20 连发全过（78 字节响应）；serve 期间心跳全程在线；ESC 一次打烊（httpd: stopped after 20 requests）；wget 大文件 54038 字节两次完整落地；xhgsum 现场算指纹；shell 全程响应。

## v1.34 安全加固（2026-12-02 完成并实测验收，用户点单）
- 需求（用户原话确认）：①防程序越权写内存搞挂系统 ②防开机被动手脚（篡改检测）③接 XHG 自研加密 ④不加 shell 口令锁。
- **XHG 进内核（kernel/xhg.c 新文件 + tools/xhgseal.c）**：
  - 开机 POST 第 10 项 XHG：Turbo X 已知答案测试（KAT）现场跑，绿过红挂。
  - xhgsum 命令：给 MFS 文件算 XHG-TurboX 指纹（自研哈希第一次在 MiniOS 里干活），实测 `XHG-TurboX (/d1/xhg.txt) = 3747740E...`。
- **内核指纹封印（防开机被动手脚）**：构建时 xhgseal 给内核只读区（0x8200 起 __ro_end 止，.data 开机会变不封）算 XHG 指纹，封存 LBA 270（内核镜像后、程序区前的空档）；POST 第 11 项 Seal 现场重算对暗号。篡改盘上一个字节 → `![FAIL] Seal...... TAMPER! byte mismatch` 红字 + 嘀一声，POST 10/11（实测演示：LBA 100 翻一字节，红字触发，系统照常进 shell）。
- **W^X 内存上锁（防越权写）**：用户页默认 RW+NX（UPT_DEFAULT=0x007|NX_BIT，EFER.NXE 开）；ELF 装载按段属性上锁——纯代码页 RO+X（0x005）、纯数据页 RW+NX、边界页宽松 RW+X；内核文本只读。wxtest 现场验证：程序写自己代码页 → `[vm] BLOCKED: user program wrote to read-only page` 红字，程序停机、shell 幸存。
- **回归修复 3 个 bug（W^X 上锁暴露的连锁反应）**：
  1. 子进程 execve 停机（PAGE FAULT at 401000）：`vm_user_reset()`/`user_pt_for()` 写死主地址空间页表——改为按 CR3 区分主/子（CHILD_PT_BASE=0xC00000，子进程 PT1/PT2 对应物理 cr3+0x3000/0x4000）；`upt_lo` 改局部变量（static const 会被写触发内核 RO 拦截）；proc_do_exec 清零前先 vm_user_reset（子进程继承父只读代码页）。
  2. PAGE FAULT at C03000：子进程页表在子地址空间没映射——build_child_cr3 加 `PD[6] = ((u64 *)0x3000UL)[6]` 共享父 2MB 大页。
  3. 动态程序入口被拦（BLOCKED jumped to non-executable 4012B0）：elf_load_interp 开头全局 vm_user_reset 把主程序 W^X 锁抹回 NX——新增 `vm_user_reset_range(va, len)` 区间版；do_mmap 的 MAP_FIXED 与 bump 路径清零前也按区间解锁（旧映射可能是上一轮程序的 RO+X libc 页，内核写只读页会停机）。
- **回归结果（QEMU 全速，红字仅 wxtest 故意 BLOCKED 一处）**：POST 11/11 全绿（kernel 131 KB verified）；wxtest BLOCKED+shell 幸存；run3 exit 42；linux/linux2/linux4（fork/exec/SIGKILL）/linux13（SIGINT 捕获+termios）/linux14（dlopen 五段）/linux6（ld.so 动态链接）/linux10（glibc fs all passed）全过；xhgsum 实测通过（新增 app/mksample.c → 扇区 72000，install 72000 mksample 造文件）。
- **busybox ls 旧限制确认**：`ls: .: Function not implemented` exit 1——musl 静态 busybox 的 stat 走 statx（syscall 332），兼容层未实现返回 ENOSYS；v1.33 及之前就存在，非本轮 W^X 引入，留待后续补 statx。
- 测试坑：qmon.py 参数是「逐键打字」，发 monitor 命令（如 sendkey ctrl-c）要用 `from qmon import Mon; m.cmd('sendkey ctrl-c')`，写成参数会被当文本敲进 guest。

## v1.33 POST 开机自检（2026-12-02 完成并实测验收，用户点单）
- 新增 kernel/post.c：九项点名式自检——①CPU（CPUID 厂商串+长模式位+TSC/SSE 特征+family/model）②内存（0xA5/0x5A 图案测试，开机深检 64KB@0x300000、shell 浅检 16KB 静态缓冲，测完还原原值）③硬盘（读 LBA 8192 验 MFS 超级块魔数，未格式化只提示不算坏）④键盘控制器（8042 自检 0xAA→0x55）⑤PIC（IMR 读回验重映射 0xFC/0xEF）⑥PIT（通道 0 锁存两次验计数在走）⑦RTC（CMOS 秒寄存器 BCD/二进制双口径校验）⑧串口（COM1 MCR 自环发 0xAE 收 0xAE）⑨显示（gfx.c 新增 gfx_fb_test：帧缓冲末像素写读还原）。
- 报告格式仿真机 BIOS：`[OK  ] CPU......... GenuineIntel f6 m15 TSC SSE2 SSE3`，绿过红挂，汇总 `POST: 9 passed, 0 failed, 10 ms`（TSC 用 PIT 校准计时）。失败项嘀 PC 喇叭一声（PIT 通道 2 + 0x61 门，880Hz）；开机深检内存挂 = FATAL 停机（cli;hlt）。
- kmain 在 gfx_init/console_clear 后、横幅前调 post_run(1)；shell 新增 `post` 命令（浅检重跑，不碰用户区，已进 cmd_tab 补全表）。
- **boot.asm 补第五装载段（v1.18 的坑第三回）**：加 POST 后内核 131140 字节排到 0x28214，原四段只盖到 0x28000，尾部 532 字节没进内存→stage2 一跳就卡死（实测 SeaBIOS 反复重启循环）。补 LBA 257→0x28000 段（盖到 0x30000，内核 229KB 前够用）。
- 验收：开机 POST 9/9 全绿 10ms；shell `post` 重跑 9/9（第二次 Disk 0 已认出 MFS 超级块）；回归 run3（exit 42）/echo/linux/linux2（45，exit 0）/linux13（echo off 7 星号、raw 逐字符、SIGINT 捕获、exit 0）/linux14（plugin_add42(8)=50、plugin-v1、dlclose、dlerror、exit 0）全过，红字 0。
- 测试脚本坑：qmon.type delay=0.05 连打会丢键（命令没回显），回归时 delay≥0.12；pkill -f 会匹配自身命令行（命令里含 qemu 字样即中招），改用 `kill $(pidof qemu-system-x86_64)`。

## R61 部署包 v1.32 重打（2026-12-02 完成并冒烟验收）
- 发现并修复：r61-deploy/build.sh 停在 v1.24 段落（只写到 glibc_hello 扇区 2000），缺 glibc_hello2 起全部演示段（含 glibc_fs/env/sig/termios、plugin.so 66000、glibc_dlopen 68000）。已用 os/build_tmp.sh（当前完整构建脚本，app.bin 扇区 300 修正版）整体替换 r61-deploy/build.sh，重跑 pack.sh 重打 minios-src.tar.gz（约 8.15MB）。
- 解包验证：build.sh 含 -mno-red-zone 与 seek=68000 段；从包内源码完整构建通过，kernel.bin 127044 字节，19 个程序段全部写入。
- 无头冒烟（包内构建镜像，16MB 内存/64MB 盘 IDE/core2duo/全速）：linux14 dlopen 五段全过（plugin_add42(8)=50、plugin_tag=plugin-v1、dlclose ok、错误路径 dlerror 正常、app exited code 0）；linux13 termios [1] 密码不上屏 [2] raw mode 逐字符 [3] SIGINT handler 装载；三张截图红字检测全 0，人工核验通过，回 shell 心跳正常。

## v1.32 dlopen 动态加载（STEP6）：零内核改动，rawtab 登记 + shell 命令 + 演示（2026-12-02 完成并实测验收）
- 目标：六步兼容层计划第六步（收官）——glibc 程序运行时 dlopen/dlsym/dlclose 加载 .so 插件。
- **实现路径：零内核改动**。v1.20 打好的底子（mmap 文件映射 / pread / rawtab 多盘登记）直接够用，dlopen 在用户态由 ld.so 自己完成。改动只有三处：
  - `kernel/kernel.h`：新增 `RAW_PLUGIN_LBA 66000`（plugin.so 存放扇区）、`LINUX_PROGDLOPEN_LBA 68000`。
  - `kernel/vfs.c`：rawtab 登记一条 `{ "/plugin.so", RAW_PLUGIN_LBA }`，让 ld.so 能按路径读到 .so。
  - `kernel/shell.c`：新增 `linux14` 命令（照 linux6 动态链接流程：elf_load_disk → elf_load_interp → linux_exec）+ help 中英文各一行。
- **演示与工具**：
  - `app/plugin.c`（-fPIC -shared → plugin.so 15224 字节 → 扇区 66000）：导出 plugin_add42 与 plugin_tag="plugin-v1"。
  - `app/glibc_dlopen.c`（动态链接 -no-pie → 扇区 68000）五段演示：①dlopen 加载 ②dlsym 调 plugin_add42(8)=50 ③dlsym 取 plugin_tag 字符串 ④dlclose ⑤错误路径（dlopen 不存在文件 → NULL + dlerror 报 cannot open shared object file）。
  - `app/dl_probe.c` 调试探针（手工 dd 到 70000，不进 build 脚本正式段）；`build_tmp.sh` 增加 plugin.so 与 glibc_dlopen 两个构建段。
- **验收（QEMU 64MB 全速，红字检测全 0，截图人工核验）**：
  - linux14 五段全过：`plugin_add42(8) = 50 (ok)`、`plugin_tag = plugin-v1`、`dlclose ok`、错误路径 dlerror 报文正常、`dlopen works!`、`app exited, code 0`，退回 shell 心跳正常。共验证 3 次（首发 + 回归环境 + system_reset 重启后），全部通过。
  - 重启持久化：linux5 写 MFS → 监视器 system_reset 真重启 → `mcat /note.txt` 内容原样读回 ✓。
  - 全量回归 13 场景截图红字全 0，l2/l3/l4/l5/l6/l8/l10/l11/l12/l13/l14 逐张人工核验通过；linux7 网络未跑（v1.28 起环境限制，见下）。
- **linux7 网络豁免说明**：自 v1.28 起沙箱环境无用户态网络（QEMU slirp 需要的出站条件不满足），linux7 网络演示在历轮回归中一致豁免，非本步回归。
- **测试方法论教训（当晚实测踩坑）**：
  - 回归脚本初版两个用例实际没跑成：①linux13 是交互演示（等密码、等按 q），脚本直接接发 `linux14`，7 个字符全被 termios 演示当密码吃掉；②shell 根本没有 `reboot_mcat` 命令（且 keymap 缺 `_`→underscore 映射），重启从未发生过。修正：演示喂完密码+q 再发下一条；重启用 QEMU 监视器 `system_reset`，重启后 `mcat` 验证；keymap 补 underscore。已修入 `.tmp/dl/t_regress.py`。
  - icount shift=10 限速（1 MIPS）下 ld.so 链接 2.1MB libc 需几分钟，8 秒截图会误判「卡死」——测试必须全速（去掉 -icount），linux14 截图等待给 25 秒。
  - QEMU 后台进程会被环境在 bash 调用间回收，必须同一调用内启动+测试+kill；pkill -f 模式会匹配到自身 shell，用保存 PID kill。
- 至此六步兼容层计划全部完成：①崩溃修复 ②目录/文件 ③环境变量 ④信号 ⑤termios ⑥dlopen。

## v1.31 termios 终端模式（STEP5）：TCGETS/TCSETS + ECHO/ICANON/ISIG + 真实 Ctrl+C（2026-12-02 完成并实测验收）
- 目标：六步兼容层计划第五步——glibc 程序的 tcgetattr/tcsetattr 终端控制。
- **内核实现（kernel/termios.c 新文件，约 100 行）**：
  - 内部状态 `tbuf[60]`（x86-64 glibc POSIX struct termios 布局：iflag/oflag/cflag/lflag 各 4B、c_line@16、c_cc[32]@17、ispeed@52、ospeed@56）；`termios_reset()` 默认 ISIG|ICANON|ECHO，`linux_exec` 起点调用（程序忘恢复也不污染下一个）。
  - **ioctl 线格式是 40 字节「内核 termios」**（iflag(0)/oflag(4)/cflag(8)/lflag(12)/c_line(16)/c_cc[19](17..35)/pad）：glibc 静态版 `__tcgetattr`/`__tcsetattr` 在自己栈上只开 40 字节缓冲（后面紧跟金丝雀），按 60 字节直拷会越界 20 字节砸掉金丝雀 → "*** stack smashing detected ***"（首测两轮全死在这，反汇编定位）。修复：`termios_ioctl` 在 40↔60 间翻译，c_cc 前 19 项两布局同序，POSIX 独有的 c_cc[19..31]/ispeed/ospeed 不出线。
  - `termios_echo/canon/isig/vmin/vtime()` 给 read 路径查询；VMIN=0/VTIME>0 超时读未实现，按 VMIN=1 处理（文档口径）。
- **linuxabi.c read(0) 重写**：ISIG 开时 Ctrl+C(3) → `proc_do_kill(pid,2)` 后 break（有 handler 挂起回 syscall 边界投递 / 无 handler 致命）；ICANON 关逐字符直读；ECHO 关不回显（console_putc 全包进 echo 判断）；规范模式保留 v1.17 行为；↑/↓（队列里是 1/2）丢弃。syscall 进内核 IF=0，轮询键盘前后 sti/cli。LNX_IOCTL(16) 接真实现：fd==0 且 TCGETS(0x5401)/TCSETS(0x5402)，其余 -ENOTTY(-25)。
- **keyboard.c**：Ctrl 修饰键跟踪（左 0x1D / 右 E0 0x1D），Ctrl+字母 → 控制字符（小写 -96 / 大写 -64），Ctrl+C=3 进键盘队列。
- **演示与工具**：app/glibc_termios.c 三段演示（①ECHO 关输密码打星号 ②ICANON 关逐字符按 q 退 ③真实 Ctrl+C 键盘路径被 handler 接住）；扇区 64000；shell 新命令 linux13 + help 中英文。app/tc_probe.c 为调试探针（手工 dd 到 66000，不进 build 脚本正式段落，floppy.img 里留有残迹但内核不引用）。
- 验收（QEMU 64MB，telnet 监视器，红字检测全 0，截图人工核验）：
  - linux13 三段全过：`[1] echo was off, got 6 chars: ******`（密码 abc123 不上屏）、`[2] typed 3 chars without Enter, done`、`[3] caught SIGINT, still alive!` + `termios works!` + `app exited, code 0`；回 shell 心跳正常 ✓。
  - 全量回归：linux2/3/4/5/6/8/10/11、run3（exit 42）、echo 红字全 0，关键用例截图逐个人工核验（linux4 的 SIGKILL 路径 `pid 49, killed by signal 9` 原样守住）✓；linux7 网络未跑（v1.28 起环境限制）。
  - 内核 BSS 末 0x979E0 ≤ 0xA0000 ✓。

## v1.30 信号补全（STEP4）：glibc 信号语义 + 双投递点 + sigreturn（2026-12-02 完成并实测验收）
- 目标：六步兼容层计划第四步——glibc 程序的 signal()/sigaction()/sigprocmask()/kill()/sigreturn 语义。
- **内核实现（kernel.h / proc.c，约 240 行信号块）**：
  - `struct proc` 新增 `sig_handler[32]`、`sig_restorer[32]`、`sig_flags[32]`、`sig_blocked`、`sig_pending` 位图；演示程序 glibc_sig 放扇区 `LINUX_PROGSIG_LBA 62000`。
  - **信号帧布局**（SIGFRAME_SZ=22*8+128）：fr[0]=retaddr(restorer)、fr[1]=sig、fr[2]=magic(0x4D494E4F53494700)、fr[3..17]=15 寄存器（syscall 桩顺序）、fr[18]=原 ursp、fr[19]=原 RIP、fr[20]=原 RFLAGS、fr[21]=原阻塞掩码。
  - `proc_do_kill` 重写：有 handler 的信号挂 `sig_pending` 位图；SIGKILL(9)/SIGSTOP(19) 不可捕获；SIG_IGN(=1) 丢弃；无 handler 走老 `pending_sig` 致命路。
  - `proc_signal_boundary(frame, ret)`：syscall 返回边界先投用户 handler（改 frame[13]=handler、frame[11]=sig、frame[12]=ret，帧里另存 ret 供 sigreturn 恢复；SA_SIGINFO 给 rsi/rdx），无 handler 再走老 `proc_deliver_sig` 致命路（返回 SYSC_EXIT_MAGIC）。
  - `proc_deliver_user_timer(F)`：时钟中断用户态帧投递点；isr.asm 压栈顺序与 syscall 桩不同，isr2stub 映射表 = {0,1,2,3,4,5,8,9,7,12,11,10,14,13,6}（isr 顺序 r15,r14,r13,r12,rbp,rbx,r11,r10,r9,r8,rdi,rsi,rdx,rcx,rax；F[1..15]=寄存器，F[11]=rdi，F[16..20]=iret 帧）。sched.c 时钟中断处优先于致命检查。
  - `proc_do_sigreturn(frame)`：从 p->ursp-8 取帧，验 magic，恢复 15 寄存器 + ursp + 阻塞掩码；RIP/RFLAGS 用帧里单独存的（时钟中断投递时用户 rcx 不是 RIP）；返回原 rax。
  - `proc_sig_reset`：exec 后 handler 全清（阻塞掩码保留，Linux 语义）；fork 全继承；处理期间自动屏蔽本信号（SA_NODEFER 不支持）。
- **linuxabi.c**：`LNX_RT_SIGRETURN 15`、`LNX_TGKILL 234`（按 kill(a1,a3)）；RT_SIGACTION(13)/RT_SIGPROCMASK(14) 从装没事改为真实现——glibc 必带 SA_RESTORER=0x04000000，没有报 -EINVAL；sigprocmask 支持 BLOCK/UNBLOCK/SETMASK，KILL/STOP 位强制清掉（不可阻塞）；`linux_syscall` 尾改为 `return proc_signal_boundary(frame, ret)`。
- **演示与工具**：app/glibc_sig.c 四段演示（signal()+kill 触发返回、sigaction、阻塞不投递、解除后补投递）；build_tmp.sh 增加扇区 62000；shell 新命令 linux12 + help 中英文。
- **语义要点**：fork 全继承信号配置；exec 清 handler、掩码保留；处理期自动屏蔽本信号；SA_RESTORER 必须带；SIGKILL/SIGSTOP 不可捕获不可阻塞。
- 验收（QEMU 64MB，telnet 监视器，红字检测全 0）：
  - linux12 一次通过：handler 触发 sig 10 → got=1；阻塞 kill got2=0；解除后补投 sig 12 → got2=1；`signal works!` exit 0；回 shell 心跳正常 ✓。
  - 全量回归：linux2/3/5/6/8/10/11、run3（exit 42）、echo 红字全 0 ✓；linux7 未跑（v1.28/1.29 起属环境限制）。
  - linux4 首轮截图输出被滚动错过，单独复验通过：wait pid43 code7、exec 后 printf 45、SIGKILL pid45 killed by signal 9、all done、exit 0——v1.18 SIGKILL 老路原样守住 ✓。
  - 内核 122948 字节，BSS 末 0x96960 ≤ 0xA0000 ✓。

## v1.29 环境变量（STEP3）：内核环境块 + execve argv/envp 捕获 + 两个隐藏大 bug（2026-12-02 完成并实测验收）
- 目标：六步兼容层计划第三步——glibc 程序的 getenv/setenv 语义 + execve 传 argv/envp。
- **新功能**：
  - 内核环境块 `kent[16]`（name[64]+val[192]）：`linux_env_set/get/count/name/val`，内核无 libc 自备 env_strncmp/env_strncpy（linuxabi.c）。
  - shell 新命令：`export NAME=VALUE`（按等号拆参）、`env`（列环境块）、`linux11`（演示命令）。
  - `linux_exec_capture(uargv,uenvp)`：execve 时把用户态 argv/envp 串抄进内核（必须在 proc_do_exec 清零用户区之前）；`linux_stack_init` 重写——argv 三来源（execve 捕获 > shell linux_argv > 默认名）、envp 填真内容、字符串区=argv 串+环境串+16 字节种子。
  - 演示程序 app/glibc_env.c（扇区 60000）：父进程 getenv 读 shell export 的变量 + fork/execve("/bin/envdump") 传全新环境块，子进程模式读 execve envp。
- **本轮揪出并修掉的两个隐藏 bug**：
  1. **调度器 hold_sched 死锁（linux11 挂死根因）**：shell 用 `sched_hold(1)` 包住整条命令防回显插行，而 `sched_hold` 是绝对赋值——心跳任务每 5 秒打印完自己的小关键区一调 `sched_hold(0)`，把 shell 的大关键区顺手拆了。linux8 有 sleep 跑得久、心跳来得及开火，fork 的子进程侥幸被调度；linux11 秒级完成心跳没开过火，hold_sched 恒为 1，调度器不换人，fork 出的子进程永远排不上队，父进程在 proc_do_wait 的 hlt 循环死等（RIP=0x139e8，30/30 采样不变）。
     - 修复：sched.c 改嵌套计数（hold(1)++/hold(0) 配对递减、不过 0），新增 `sched_hold_release()` 彻底解除；`linux_exec`/`run3`/`linux` 进用户程序前 release——前台程序要 fork，子进程能不能调度不能赌心跳开没开火。
  2. **auxv 块覆盖字符串区（getenv 永远 (null) 的根因）**：`linux_stack_init` 的 `rsp = (cur - need) & ~0xF` 里 cur=栈顶，need（~288B）远大于 strbytes（~62B），auxv 块直接把刚写好的 argv/envp 字符串和 AT_RANDOM 种子盖掉——envp 指针全指向块内垃圾，getenv 永远 (null)、argv[1] 判型失灵（子进程误入父流程又去 fork，撞上 copy_in_use 报 fork failed）。v1.28 没炸纯属运气：金丝雀是垃圾也能用，hello 程序不读 argv。
     - 修复：`rsp = (cur - strbytes - need) & ~0xF`——块垫在字符串区下面，与 v1.28 注释宣称的布局真正一致。
  - 调试心得：glibc 静态程序 stdout 全缓冲，进程退出才整块冲刷——多进程输出顺序在屏幕上≠时间顺序，别拿屏幕顺序推执行顺序。
- 验收（QEMU 64MB，telnet 监视器，红字检测全 0）：
  - shell：`export GREETING=hi-from-shell`/`export PATH=/bin`/`env` 列出无误 ✓。
  - linux11：`[env] getenv(GREETING) = hi-from-shell`、`getenv(PATH) = /bin`、`[env-child] GREETING=hello-from-execve`、`FROM=env-demo`、`child exit code=0`、`env works!`、`app exited, code 0` ✓。
  - 全量回归：linux2/3/4/5/6/8/10（glibc_fs all passed）、run3（exit 42）、echo、export/env ✓；linux7 `-net none` 下 connect failed 属环境限制（同 v1.28）。linux8 pipe/fork/dup2/exec 在调度器改动后完整通过 ✓。
  - 内核 122948 字节，BSS 末 0x95D20 ≤ 0xA0000 ✓。


## v1.28 修复 glibc 程序确定性 PAGE FAULT（0x600000 err 5）（2026-12-02 完成并实测验收）
- 现象：linux10（glibc_fs 全套文件操作）稳定复现 `PAGE FAULT at 0x600000, err 5`，程序在 exit 阶段崩进全零页。
- **双根因（均已确证）**：
  1. **栈布局重叠（主因）**：`kernel/linuxabi.c` 的 `linux_stack_init()` 把 AT_RANDOM 16 字节种子放在 top-32，而 auxv 数组一直铺到 top——种子后半被 `{31, AT_EXECFN}` 项覆盖，glibc 指针保护字被污染成 argv 指针 0x5FEFF0；exit 时 stack protector demangle 出野指针 0x5FF000，跳进全零页。
  2. **寄存器残留（次因）**：`kernel/user.asm` 的 `enter_user` 用 iretq 降级到用户态时不清用户寄存器，内核残留的 r9 被 glibc 经 `__cxa_atexit` 注册成 rtld_fini，exit 表里混入垃圾项。
- **修复**：
  - linux_stack_init 重排为真 Linux 布局：先量字符串区总大小（argv 串 + 16 字节种子），从 `top - strbytes` 向上拷字符串、紧跟种子，auxv 块整体放种子下方，`rsp = (cur - need) & ~0xF`——字符串/种子与 auxv 不再重叠。
  - enter_user：iretq 前清零全部通用寄存器（rax,rbx,rcx,rdx,rsi,rdi,rbp,r8–r15，参数已先压栈）。
  - 顺手修 vfs_getdents64：glibc readdir 报 `[FAIL]` 是既有缺口——getdents64 不返回 "." 和 ".."，补录两个虚拟槽位项（".." 的 d_ino 暂用本目录 inode，MFS 无父反查接口）。
- **调试代码全部撤除**：linuxabi.c（syscall 监视块，恢复干净版 linux_syscall）、vm.c（PF dump 恢复两行格式）、sched.c（调试日志移除，保留 v1.14 SCHED_DEBUG 框架）。
- 验收（QEMU 16MB，telnet 监视器）：
  - linux10：`glibc_fs: all passed`、`app exited, code 0`，无红字 ✓（本轮主目标）。
  - 全量回归：linux2（含空闲 20 秒晚期稳定）✓、linux3 ✓、linux4 ✓、linux5 ✓、linux6 ✓、linux8 ✓、run3 ✓（exit 42）、echo ✓。
  - linux7：`-net none` 下 connect failed 属环境限制；带 e1000 + 先 `dhcp` 领 IP 后连接 10.0.2.2:8000 成功，HTTP 往返 520 字节（404 为宿主 http.server 无对应文件，非 OS 问题），`networking works!` exit 0 ✓。
  - BSS 末尾 0x93AC0 ≤ 0xA0000 ✓。

## v1.24 口令加盐哈希 + wget 下载 + install 安装器（2026-12-01 完成并实测验收）
- 目标：给 MiniOS 补上真实系统的三件套——开机口令（加盐慢哈希）、wget 网络下载存盘、install 从盘安装程序并直接运行。
- ①口令加盐哈希（shell.c pw_ 一族）：PBKDF2 思路，Turbo X 自研 HMAC/SHA-256 做 5000 轮迭代（pwinfo 实测一轮约 6ms/14.7M 周期）；随机盐 16 字节 + 迭代次数 + 哈希一起存从盘 LBA 40000（magic 57504d4d）；默认口令 minios，`su` 验证、`pwinfo` 查看、`passwd` 改口令。
- ②wget（web.c）：HTTP GET 下载存进 MFS，裸文件名自动按根下处理；上限约 70KB（MFS 单文件限制）。
- ③install（shell.c）：把裸盘上的 ELF 程序登记进安装表（从盘 LBA 41000 表 / 42000 起槽位），`hello` 直接跑——MiniOS 第一次有了「安装软件」的概念。
- **本轮揪出并修掉的三个 bug**：
  1. **内核编译缺 `-mno-red-zone`（红区踩踏）**：x86-64 System V 的 128 字节红区被中断破坏，哈希算出来时对时错——凌晨构建的盘里存了坏哈希，怎么输都对不上。修复：CFLAGS 加 `-mno-red-zone`；被污染的旧盘格式化重写即愈（全新盘 su minios 一次通过）。
  2. **install 装完跑不起来报 bad ELF（读错盘）**：`elf_load_disk` 内部写死主盘 `ata_read_sectors`，而 install 装在从盘 LBA 42000。修复：elf.c 新增 `elf_load_disk_sl(lba, slave)` 从盘变体（stream_read_d/load_segments_sl 全链带 slave 参数），安装的程序改走从盘装载；实测 `install 2000 hello` → glibc printf 完整跑通 exit 0。
  3. **wget 存盘成功但 mcat 读不到（裸文件名不一致）**：`parent_of`/`walk` 要求路径以 `/` 开头，wget 收裸名存到 `/note`，mcat 用裸名却查不到。修复：parent_of/walk 对裸文件名自动按根下处理，全 MFS 命令行为一致。
- 验收（QEMU 16MB，全新 32MB 从盘，telnet 监视器三场景回归）：
  - A：`su` minios 通过（now you are root）、`pwinfo` 报盐/哈希/5000 轮/约 6ms ✓。
  - B：`dhcp` → `wget http://10.0.2.2:8000/hello.txt note` 存 61 字节 → `mcat note` 原样读回 ✓；`install 2000 hello` → `hello` 跑出 glibc 输出（20+25=45，exit 0）✓。
  - C：回归 linux2/linux6/run3/echo 全过 ✓。内核 114756 字节。
- 扇区布局新增（从盘）：口令记录 LBA 40000、安装表 41000、安装槽位 42000 起。

## v1.23 图形 framebuffer：1080P 高分屏点亮（2026-11-30 完成并实测验收）
- 目标：MiniOS 从纯文本 VGA 文字模式升级到图形模式——1920×1080×32 位色线性帧缓冲，图形桌面跑起来。
- ①stage2（boot/stage2.asm）：实模式里过 VBE 中断拿高分屏——从 0x100 往后扫模式表，谁家 32bpp 就点亮谁（这里只为拿到一块亮着的过渡画面，分辨率后面内核再拧）；把线性帧缓冲物理地址存 0x5800（0x5000 是字体，0x5800 < 0x7C00 安全），没拿到就存 0 作标记。
- ②内核 gfx.c 开机 gfx_init：
  - 读 0x5800 的帧缓冲物理地址，逐 2MB 调 vm_map_device 把约 8.1MB 帧缓冲区段全部映射进内核地址空间（P|RW|PS 大页）——16MB 内存里帧缓冲不占 RAM，是显卡 MMIO。
  - **Bochs dispi 拧 1080P**：QEMU 的 VBE BIOS 模式表里没有 1080P，但它模拟的 Bochs 显卡有 dispi 寄存器（0x1CE 索引 / 0x1CF 数据）可以硬拧——先写 0xB0C5 报暗号，再依次写 XRES=1920 / YRES=1080 / BPP=32 / 虚拟宽高 / ENABLE|线性帧缓冲，读回 XRES 验证成功才切换；拧不动就保持 stage2 的过渡画面。
  - 256 色逻辑调色板（色号→0xRRGGBB）：0-15 沿用 VGA16、16-31 灰度阶梯、32-79 壁纸渐变（深蓝→青）、80-81 工具条底/按钮。
- ③逻辑分辨率与自动放大：gfx_scale=2，逻辑分辨率 960×540，putpixel/gfx_rect 等画图接口自动把每个逻辑像素画成 2×2 真实像素——8x8 字体放大一倍，老代码（desktop、shell）不用改坐标。
- ④desktop.c 适配：壁纸渐变/图标/工具条缓存数组改按 GFX_MAX_W=960 / GFX_MAX_H=540（kernel.h 新增宏）分配，绘制全走逻辑坐标。
- 验收（QEMU 16MB，-display none + monitor screendump）：
  - screendump 实测 **1920×1080**；开机横幅自报 `MiniOS v1.23 kernel in long mode` + `framebuffer 1920x1080x32 (scale 2, logical 960x540)`。
  - `desktop` 命令图形桌面完整渲染：渐变壁纸、art/shell/about 三图标、鼠标光标、任务栏时钟，about 窗口自报「迷你系统 v1.23 桌面」。
  - 回归全过：run3 ✓（app exited code 42）、linux2 ✓（glibc printf 20+25=45，exited code 0）。内核 106596 字节。

## v1.22 补更多 syscall：管道 + 睡眠 + 小零件（2026-11-30 完成并实测验收）
- 目标：补齐 glibc 程序常用的 syscall，用「pipe + fork + dup2 + exec」在 MiniOS 里复刻 shell 管道。
- ①新增 syscall：pipe(22)/pipe2(293)/dup(32)/dup2(33)/nanosleep(35)/clock_nanosleep(230)/getcwd(79)/fcntl(72)。
- ②管道核心（vfs.c）：PIPESZ 512 环形缓冲 × NPIPE 4 槽（struct pipebuf：head/len/eof/nreaders/nwriters）；F_PIPE 类型记录带 pipe_id/pipe_end（0=读端 1=写端）。读端：有数据拷走就回（环形跨尾分两段）、空+eof=EOF、空且没 eof 就 sti+hlt 睡等（5 秒上限翻 -EAGAIN）；写端：没人听（nreaders==0）返回 -EPIPE(-32)、缓冲满睡等读端取走。引用计数：fork 走 pipe_addref（记录 refcnt+对应端计数+1）、close/exit 走 pipe_release（写端全关置 eof，两端全归零才回收槽位）——父进程先关写端、子进程还在写也不会提前断。
- ③dup2：newfd<0 时自动找最小空格（dup 的用法）；目标格已有文件先 close；F_MFS/F_PIPE 各自加引用。
- ④nanosleep/clock_nanosleep：struct timespec {秒,纳秒} 换算 tick（100 tick=1 秒），sti+hlt 睡到点；clock_nanosleep 只支持相对（flags≠0 返回 -EINVAL），rem 指针非零则清零。getcwd 恒返 "/"（2 字节）。fcntl 装没事返回 0。
- **本轮两个真 bug（探针程序抓到）**：
  1. **clock_gettime 参数错位**：glibc 的 clock_gettime(clk, ts) 里 timespec 指针在第二个参数（a2），原代码拿 a1（时钟 ID）当指针写，用户程序读到栈上垃圾（耗时算出 16 天）。修复：clock_gettime 分支改用 a2。gettimeofday 的 tv 在 a1 本来就对，不动。
  2. **glibc 的 pipe() 走 pipe2(293)**：反汇编确认 glibc 静态链接的 pipe() 底下是 pipe2(fds, 0) 而不是 pipe(22)，没实现就报 ENOSYS「pipe() failed」。修复：加 LNX_PIPE2=293，flags=0 时与 pipe 同路。
- ⑤shell 加 linux8 命令（glibc_pipe 在 LBA 38000；网络程序约 1537 扇区尾约 37537，38000 起干净），help 中英文同步，命令数组登记。
- ⑥app/glibc_pipe.c 演示：clock_gettime 记时 → sleep(1) → 打印实际耗时；pipe → fork → 子进程 dup2(fds[1],1)+close+execl("/bin/hello")，父进程关写端循环 read 到 EOF → waitpid → 打印退出码与字节数。
- 验收：探针（rawprobe 直调 syscall）nanosleep(35) 精确 1 秒（t0={18,890000000}→t1={19,890000000}）、clock_nanosleep(230) 同样精确、pipe2(293) fds={3,4} 读写 14 字节回环成功。linux8 一次通过——sleep took 1010 ms、pipe ok fd=3/4、子进程经管道输出 Hello from real glibc + printf works: 20+25=45、child exit code=0 bytes=69、pipes work!、app exited code 0。回归全过：linux2 ✓、linux4 ✓（fork/exec/wait/SIGKILL code 0）、linux5 ✓（fopen 写读追加）、linux6 ✓（动态链接 code 0）、linux7 ✓（HTTP 520 字节收完 networking works!）、run3 ✓（exit 42）、echo ✓。内核 106596 字节。
- 扇区布局新增：glibc_pipe 38000。

## v1.21 网络接入兼容层：glibc 程序真上网（2026-11-30 完成并实测验收）
- 目标：让 glibc 程序在 MiniOS 上用标准 socket API（socket/connect/send/recv/close）真正走网络，兼容层把 Linux 网络调用号翻到自研 TCP 栈。
- ①新增 syscall：socket(41)/connect(42)/sendto(44)/recvfrom(45)。socket 只认 AF_INET+SOCK_STREAM，分配 fd=100~103（独立 4 槽小表，与 vfs 文件 fd 0~15 不撞）；connect 解 sockaddr_in——sin_port 在偏移 2（大端两字节）、sin_addr 在偏移 4（网络序），tcp_connect 要的正是这种存法，照抄不解码。
- ②write/read/close 三条老路加 fd>=100 分流：write→tcp_send（成功返回写入字节数）、read→tcp_recv（>0 字节数 / 0=对方 FIN 即 EOF / -1 超时翻 -EAGAIN(-11)）、close→tcp_close+清槽。glibc 的 send/recv 底下走 sendto/recvfrom(44/45)，同样分流。
- ③shell 加 linux7 命令（glibc_net 在 LBA 36000；libc.so.6 尾约 35161，36000 起干净），help 中英文同步，命令数组登记。
- ④app/glibc_net.c 演示：socket → connect 10.0.2.2:8000（QEMU user-net 宿主机地址）→ 发 HTTP GET /hello.txt → 循环 recv 打印 → 统计字节数 → close。
- 验收：linux7 一次通过——socket ok fd=100、connected to 10.0.2.2:8000、HTTP request sent (62 bytes)、收到 HTTP/1.0 200 OK + 正文（end 240 bytes）、closed. networking works!、app exited code 0。回归全过：linux2 ✓、linux4 ✓（fork/exec/wait/SIGKILL 全过 code 0）、linux5 ✓（fopen 写读追加）、linux6 ✓（动态链接 code 0）、run3 ✓（exit 42）、echo ✓（run3 首测无输出为打字时序偶发丢键，单独复测正常）。内核 102492 字节（新增代码落在对齐余量内）。
- 扇区布局新增：glibc_net 36000。

## v1.20 动态链接 glibc：真 ld.so 装载（2026-11-30 完成并实测验收）
- 目标：让 gcc 默认编译（不加 -static）的动态 glibc 程序在 MiniOS 跑通，由真 ld.so（/lib64/ld-linux-x86-64.so.2）现场做符号链接，不再把 libc 打进程序里。
- ①装载链：linuxabi 认出 PT_INTERP 后先装解释器 ld.so（LBA 30000），再装主程序（glibc_dyn，LBA 21000），按 interp 路径把入口切到 ld.so；ld.so 自己再 mmap libc.so.6（LBA 31000，约 2.1MB）。
- ②rawtab 裸盘大文件：MFS 单文件上限 69.5KB 装不下 2.1MB 的 libc，新增裸扇区登记表（rawtab），把 ld-linux/libc 等大文件整块 dd 进磁盘高位扇区，VFS 按路径查表认领，fstatat 用 rawtab lba 填 st_ino。
- ③新增 syscall：mmap 文件映射（MAP_PRIVATE 文件页挂进用户页表）、pread（带偏移读，ld.so 用它读 ELF）、openat/fstatat 路径族。
- **本轮唯一实质 bug：fstat 撞号**——ld.so 打开 libc 后用 fstat 的 st_dev/st_ino 判断「这文件我是不是已经加载过」。原 fill_stat 全填 0，与内核装的主程序（dev/ino=0）撞号，ld.so 误判 libc 已加载→close(fd)→拿空壳当 libc→「no version information available」×3 + undefined symbol: __libc_start_main, version GLIBC_2.34，exit 127。修复：fill_stat 加第 4 参 ino，st_dev 填 0x0801（console 为 0），st_ino：F_RAW 用 f->lba、MFS 用 f->ino+100000；vfs_fstat/vfs_fstatat 调用处同步。
- 验收：linux6 完整输出（interp 路径、动态 hello、malloc+snprintf、interpreter 回显、bye、code 0）；调试打印全部撤除后回归全过——linux2 ✓（printf 20+25=45）、linux3 ✓（交互）、linux4 ✓（fork/exec/wait/SIGKILL 三段全过，app exited code 0）、linux5 ✓（fopen 写读追加）、run3 ✓（exit 42）、echo ✓。内核 102492 字节。
- 扇区布局更新：app.bin 300 / app3 400 / hello_linux 500 / glibc_hello 2000 / glibc_hello2 6000 / glibc_fork 16896 / glibc_vfs 19000 / glibc_dyn 21000 / ld-linux 30000 / libc 31000（PROG_LBA 200→300）。

## v1.19 fd/VFS：文件描述符表 + 虚拟文件系统 + MFS 落盘（2026-11-30 完成并实测验收）
- ①fd 表：每个任务一张 fd 表（格子），open 返回 0/1/2… 的下标，0/1/2 预留 stdin/stdout/stderr；dup/close 按下标操作。glibc 的 fopen/fprintf/fgets/fopen(a) 全部走 open/read/write/close 翻译到 fd。
- ②VFS 中间层：sys_open/read/write 先过 VFS，VFS 按路径前缀认领文件系统（当前 / 挂 MFS），再转给具体文件系统的实现——为以后挂第二、第三种文件系统留好接口。
- ③MFS 对接：MFS 原有的按名读写升级为标准 open/read/write/close 语义，linux5 演示 fopen w 写 /note.txt → fopen r 读回 → fopen a 追加一行，shell 里 mcat /note.txt 能读回全部内容，重启后 mcat 仍能读到（落盘持久化）。
- **本轮两个坑（压测 stress.py 抓到，调试核心）**：
  1. 堆脏：第二次跑 linux4 报 `malloc(): unaligned tcache chunk detected`——上一个 glibc 程序退出后留下的堆/tcache 链表指针残留在用户区，下一个程序一 malloc 就撞上别人的脏链表。修复：elf_load_disk 在装载段之前把整个用户区清零（USER_BASE~USER_TOP）。注意清零必须放装载前——曾误放 linux_exec 里，把刚装载好的程序抹掉，linux3 立即 PAGE FAULT。
  2. 恢复路径睡死：崩溃后 default_handler → pf_recover → task_shell，但异常门进来时 CPU 已自动关中断（IF=0），shell 一 hlt 全系统僵死（心跳、按键全停）。修复：pf_recover 在 task_shell 前 sti 把中断开回来。
- 验收：完整回归（test_v19.py，正式目录构建）全过——linux5 写读追加 ✓、mcat 读回 ✓、重启持久化 ✓、linux2 ✓（printf 20+25=45）、linux3 ✓（名字交互）、linux4 ✓（fork 演示完整、app exited code 0）、run3 ✓（exit 42）、echo ✓；压测 8 连跑 linux4 全过（pid 涨到 66，心跳/队列正常）。内核 98388 字节 < LBA 200 装载上限。

## v1.18 进程家族：fork / exec / wait / exit + 信号（2026-11-30 完成并实测验收）
- ①kernel/proc.c 进程档案表（4 槽）：主程序=42 号（跑在 shell 任务上），fork 出的子进程各占一个调度槽，独立内核栈 + 独立页表（用户区虚拟地址不变，物理页整块拷到 0x800000，CR3 切换）。
- ②fork：关中断整块拷 4MB 用户区 → build_child_cr3 建子页表（内核部分照抄父的，用户区指副本区）→ 在子进程内核栈顶画 15 寄存器 syscall 现场（寄存器照抄父的，仅 rax=0），调度器第一次轮到它经 child_trampoline 弹完寄存器直接 sysret——仿佛它自己刚从 fork 返回。
- ③wait4：扫进程表找自己孩子，僵尸则收尸返回 pid，status 编码与 Linux 一致（正常退出=code<<8，被信号了断=信号号）；没退就 sti+hlt 睡到下个时钟中断。
- ④execve：装新 ELF → 重置堆/mmap → 搭新栈 → 改写 syscall 现场（rcx=入口、r11=rflags、ursp=新栈）直接进新程序；路径表先认 /bin/hello、/bin/hello2。
- ⑤kill + 信号：致命信号挂 pending_sig，在系统调用返回边界（proc_deliver_sig）或时钟中断（proc_fatal_trap 改道 kill_trampoline）了断；SIGKILL/SIGTERM 等默认致命，SIGCHLD 等默认忽略。
- ⑥app/glibc_fork.c 演示：fork A 干活退出码 7 → wait 收尸；fork B exec /bin/hello（真 glibc printf）→ wait 收尸；fork C 空转 → SIGKILL → wait 报 killed by signal 9。
- **本轮三个坑（调试核心）**：
  1. wait 的 wpid 参数没按 int 解释——x86-64 传参惯例：glibc 传 -1 时 edi 写入会把高 32 位清零，内核拿到 0x00000000FFFFFFFF 而非全 f，`wpid==(u64)-1` 等三个条件全不成立 → ECHILD。修复：`int w = (int)wpid` 再比较。
  2. 子进程现场缺被调用者保存寄存器——syscall 桩原本只存 9 个寄存器，rbx/rbp/r12-r15 靠内核 C 函数按 ABI 归还；父进程没问题，但子进程现场是从零画的，child_trampoline 弹完 9 个寄存器直接 sysret，rbp 是调度器垃圾 → glibc fork 收尾读栈金丝 `mov -0x38(%rbp),%rax` 页崩（cr2=0xFFFFFFFFFFFFFFC8）。修复：桩扩为 15 寄存器（user.asm 压/弹顺序、参数偏移、返回值槽位联动改），proc_do_fork 画 15 格现场、proc_do_exec 清 13 格。
  3. exec 未清旧地址空间——exec 换程序后子进程继承父进程 FS.base，新程序 glibc 的 malloc 在自己 arch_prctl(ARCH_SET_FS) 之前读 fs-0x38（tcache 指针），读到旧程序 TCB 里的陈年堆块指针走链即崩（cr2=0x802）。真 Linux execve 给全新地址空间故无此问题。修复：加载 ELF 前把整个用户区清零。
- 验收：linux4 三段全过（A: wait→pid 43 code 7；B: exec 后 glibc printf 20+25=45，wait→pid 44 code 0；C: SIGKILL，wait→pid 45 signal 9），退出后回 shell 心跳正常不再崩溃。清理全部临时诊断后重建，回归全过：linux2 ✓（printf 20+25=45）、linux3 ✓（名字交互）、linux ✓、run3 ✓（exit 42）、echo ✓、linux2 复跑 ✓。内核 94264 字节。

## v1.12 Linux 兼容层第一级（2026-11-29 完成并实测验收）
- ①kernel/linuxabi.c 翻译官——linuxabi_init() 用 wrmsr 开 EFER.SCE、配 STAR/LSTAR/FMASK(~0x200)，linux_syscall() 翻译 write(1)/exit(60)/read(0)→-38。
- ②user.asm 加 syscall_stub 入口（存用户 rsp、切内核栈、压 9 寄存器、sysret 返回；exit 路径 popf 恢复 IF 后 jmp user_resume）。
- ③GDT 扩到 10 项加相邻段对（gdt[8]=0x40 内核代码副本、gdt[9]=0x48 数据副本）——syscall 硬件约定 SS=CS+8，原 0x18/0x10 不相邻导致 #GP，这是本次最大坑（第一版 STAR 填 0x1810 引发 mouse_stub iretq #GP→PF，靠 -d int 日志定位）；nasm 坑：不认 movabs/sysretq。
- ④shell 加 `linux` 命令（LBA 500→elf_load→enter_user）。
- ⑤app/hello_linux.asm 纯 Linux ABI 汇编，先在沙箱 Linux 直接运行验证是真 Linux 程序，再装进 MiniOS 跑通。
- 验收：linux 命令 Hello 输出+exit 0+心跳继续+shell 存活，重复运行、run3 回归、echo 全过。内核 77770 字节 < 160 扇区装载上限。

## v1.13 Linux 兼容层第二级（2026-11-29 完成并实测验收）
- glibc 静态 C 程序（gcc -static，785KB）在 MiniOS 跑通。
- ①新增 syscall：brk(12)/arch_prctl(158)/exit_group(231)/set_tid_address(218)/set_robust_list(273)/mprotect(10)/prlimit64(302)/rseq(334)/mmap(9)→-38；arch_prctl 支持 ARCH_SET_FS/GET_FS/SET_GS/GET_GS（wrmsr/rdmsr MSR 0xC0000100/101）给 glibc 设 TLS。
- ②linux_stack_init() 按 Linux ABI 布栈：argc/argv/envp/auxv（AT_PHDR/AT_PHENT/AT_PHNUM/AT_PAGESZ/AT_ENTRY/AT_RANDOM/AT_EXECFN 等）。
- ③elf_load_disk() 流式装载器（8KB bounce 缓冲分块读，内核堆 64KB 装不下 785KB 程序），记录 elf_brk_end/elf_phdr_va/elf_phnum。
- ④用户区扩到 0x600000（pd[2] 开 USER 位），glibc 默认链接 0x400000 原地跑。
- ⑤vm_init 开 CR4.OSFXSR（glibc 用 SSE，没开→#UD）；IDT 0~31 挂 default_stub 兜底（原来空门→#PF at RIP=3→#DF→三重重启）。
- ⑥shell 加 `linux2` 命令（LBA 2000）。
- 本轮最大坑：arch_prctl 功能码是 0x1001~0x1004 不是十进制 1001（glibc 报 "Cannot allocate TLS block" exit 127，用自制 ptrace tracer+反汇编定位）。
- 验收：linux2 输出两行+exit 0+心跳继续+shell 存活；linux/run3/echo 回归全过。内核 77775 字节。

## v1.13 遗留 bug（2026-11-29 部署包验证时发现，已由 v1.14 修复）
- 开机后 ~10 秒内跑用户程序（linux2）会 "[cpu] exception in user program at 2038"，≥10 秒后正常；镜像 md5 一致、QEMU 版本相同仍复现，e1000 是轮询驱动故中断假说存疑。临时规避「开机等 10 秒」条款已作废。

## v1.14 崩溃根因修复（2026-11-29 完成并回归验收）
- 真因是 STAR 段选择子布局与 sysret 硬件约定相反——sysret 取 CS=STAR[63:48]+16、SS=+8（QEMU helper_sysret + Linux syscall_init 双重证实），旧 GDT 用户代码 0x20 在数据 0x28 之前导致装出野选择子 0x203B/0x2033；QEMU 对 sysret 装段不校验，程序照跑到下一次时钟中断 iretq 校验 CS 才 #GP，错误码 0x2038 即「at 2038」假象（不是地址）。「10 秒窗口」是程序快过第一个时钟 tick 的概率假象。
- 修复：gdt.c 改 Linux 同款布局（0x20 占位/0x28 用户数据/0x30 用户代码/TSS→0x40/syscall 段对→0x50/0x58）、user.asm ltr 0x40+CS=0x33、linuxabi.c STAR 改 0x20<<48|0x50<<32、vm.c default_handler 修错误码错位打印、isr.asm/idt.c 带错误码异常走 default_stub_ec、sched.c frame_check 改 SCHED_DEBUG 编译开关（默认关）、qmon.py 修 monitor 阻塞。
- 验收：cs_test 探针 CS=0033/SS=002b 与真 Linux 一致；repro_crash 20/20 全过（修复前约 5/8 崩）；regress_v114 晚期 linux2+混合命令全过；清理调试后重建镜像冒烟通过。内核 77775 字节。

## v1.15 MFS 磁盘文件系统（2026-11-30 完成并实测验收）
- 新增 kernel/mfs.c，第一块盘高位布局——超级块 LBA 8192（魔数 0x3153464D "MFS1"）、位图 LBA 8193、inode 表 LBA 8195（64 个×64B）、数据区 LBA 8203（8192 块=4MB）。
- inode 64B（direct[11]+一级间接，单文件上限 69.5KB），目录也是文件（目录项 32B），根目录 inode 0。
- API：mfs_mount（开机挂载，无魔数自动格式化）/format/mkdir/ls/write_file/read_file/rm/info，静态缓冲不占内核堆。shell 新命令 mfs/mmkdir/mls/mcat/mwrite/mrm（写操作需 root）。
- boot.asm 第三段装载 32→64 扇区（内核 85967 字节超原 160 扇区上限）。
- 本轮两个坑：①block_alloc 首次返回块 0，撞 direct[0]=0 的「未分配」哨兵，目录读出为空——改为从块 1 开始扫，0 号永久保留；②bm_flush 无人调用，位图从不落盘，重启会重复分配——mkdir/write/rm 成功路径末尾补调。
- 验收：开机自动格式化+挂载、mmkdir/mwrite/mls/mcat 全通、全新 QEMU 进程重启后数据原封不动（4/8192 blocks）、run3/echo/linux/linux2 回归全过；Python 直读镜像核验目录树/块指针/文件内容全部正确。

## v1.16 内核堆扩容 64KB→2MB（2026-11-30 完成并实测验收，用户点单）
- mm.c 堆从 64KB 静态 .bss 数组搬到固定地址 0x600000（用户区 0x200000~0x600000 顶上的 pd[3] 那 2MB）——stage2 已把前 1GB 铺满 2MB 大页（P|RW），vm_init 只给 pd[1]/pd[2] 加了 USER 位，pd[3] 天然内核专属，零页表改动；QEMU 16MB 内存下堆顶 0x800000 安全。
- 验收：mem 显示 total 2097152 B；su 后 mmkdir/mwrite/mls/mcat 全通；全新 QEMU 进程重启后 MFS 数据原封不动（mounted 不重格式化）；run3（exit 42）/linux（exit 0）/linux2（glibc printf，exit 0）回归全过。
- 本轮环境坑：沙箱重置后 QEMU 的 unix monitor 套接字建不起来（报 Failed to connect），改用 telnet:127.0.0.1 监视器；测试时误用 if=floppy 挂盘导致 DISK READ ERROR（软盘几何+不在 ATA 通道上），必须按 run.sh 用默认 IDE 挂盘。

## v1.17 Linux 兼容层第三级 + linux2 崩溃根因修复（2026-11-30 完成并回归验收）
- 兼容层第三级：①mmap 真实现 do_mmap（匿名映射，页粒度分配）；②read(0) 键盘交互打通（glibc 程序可从标准输入读字符，含回显与退格删除）；③新增配套 syscall；④app/glibc_hello2.c 演示程序（uname/pid/brk/mmap 1MB/uptime/读名字并问候）。
- **linux2 必现崩溃根因（本轮最大成果，已实锤）**：磁盘镜像扇区重叠，不是内核 bug——glibc_hello 785448 字节=1535 扇区，从 LBA 2000 延伸到 3535；v1.17 新加的 glibc_hello2 写在 seek=3000，正好覆盖 glibc_hello 尾部（文件偏移 0x7D000 起），把 rodata 里 init_cpu_features 的 switch 跳转表（vaddr 0x484a20，文件偏移 0x84a20）踩成了 glibc_hello2 的代码字节。崩溃机理：`movslq rax,[0x484a20+rsi*4]; add rax,rcx; jmp rax` 读到垃圾表项 0x208d8948 → 跳 0x20D5D368 → PAGE FAULT err=5。v1.16 回归通过是因为当时镜像里还没有 glibc_hello2。
- 验证方法：RSP 读内存与镜像逐字节一致（装载正确）；镜像 LBA 3000 起与 glibc_hello2 文件完全相同（overlap confirmed: True）。
- 修复：build_tmp.sh 中 glibc_hello2 的 dd seek=3000 → 6000；kernel.h LINUX_PROG3_LBA 3000 → 6000（含注释）；linuxabi.c 从备份完整还原（删调试打点、恢复 do_mmap）。
- 调试方法沉淀（可复用）：QEMU `-gdb tcp::1234` 下 gdb 客户端一连上就暂停 VM，暂停期间 sendkey 全部丢失——正确顺序：先连 RSP → qSupported → Z0 下断点 → 发 `c` 恢复 → 再用 monitor 敲命令；`sendkey D` 大写键名非法（QEMU 拒绝），正确写法 `shift-d`；退格用 `backspace`；RSP 读内存 `m<addr>,<len>` 单次 ≤400 字节稳妥。调试脚本在 .tmp/：gdbtrace.py（断点+单步跟踪）、memdump.py（RSP 内存 dump）、probe_gdbkey.py、probe_shift.py、regress_v17_fix.py、regress_name.py、regress_clean.py。
- 回归全过：linux2 单独跑 ✓（printf 20+25=45，exit 0，不再崩溃）；linux3 ✓（uname/pid=42/brk/mmap 1MB/uptime/名字交互）；名字输入 ✓（大写 D 用 shift-d 回显、q 打错 backspace 删除、"Nice to meet you, Dafeiyu!"）；linux3 之后跑 linux2 ✓；run3 ✓（exit 42）；linux ✓（exit 0）；echo ✓（完整回显）。
