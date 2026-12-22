# XHG Turbo X

**版本：V1.16 — 磁盘 MFS 删除后碎片整理与跨文件空闲段合并**

XHG Turbo X 是延续 XHG OS 主线的自研 64 位 x86-64 操作系统。V1.16 补上磁盘 MFS 碎片整理：新增 `dmfs_defrag()`，把已用文件按 start 升序整文件读入 RAM、释放旧段后搬到从 sector 5 起的连续前缀，重建位图并把空闲空间合并为尾部一整段；`XHG_AUTO_DISK_DEFRAG` 测试删 m2/m5 留洞后整理，校验幸存者连续前缀、读回正确，新文件 m8 落在压缩尾。V1.15 做了多文件共存、位图记账一致性与删除复用压测。V1.14 补上信号量销毁：新增 SEM_DESTROY(18)，销毁时唤醒该通道全部等待者并以 XHG_EDESTROY(-10) 恢复，随后重置槽位；uproc_wake_code 支持按自定义 rax 码唤醒。u_ac 无限阻塞 sem0，u_ad tick30 销毁后 u_ac 得 -10 退出；u_ae 三轮 10-tick 超时重等后无限等待，u_af tick40 POST 唤醒得 0；u_ag 初始化 5 令牌后销毁，SEM_COUNT 归零。V1.13 在 V1.12 计数信号量基础上补齐多令牌并发、超时后重新等待、存储令牌累积与 POST 计数上限：新增 SEM_COUNT(17) 查询当前令牌数，SEM_POST 在令牌满 1024 时返回 XHG_ERANGE；u_v 初始化 3 个令牌，u_w/u_x/u_y 各消费一个，u_z 超时 -9 后重试并被 u_aa 的 POST 唤醒，u_aa 存两个令牌到 sem1 并把 sem2 填到 1024 上限，u_ab 轮询计数到 2 后消费。V1.12 新增计数信号量：SEM_INIT 设定令牌数，SEM_WAIT 有令牌立即消费、无令牌阻塞在信号量通道，SEM_POST 优先唤醒 FIFO 队首等待者、无等待者时存令牌；阻塞/超时复用 V1.11 的 uproc_wait/uproc_wake，超时以 XHG_ETIMEDOUT(-9) 恢复可重试；新增 u_o（初始化）/u_p/u_q（消费令牌）/u_r（被 POST 唤醒）/u_s（POST 伴跑）/u_t（超时）回归。V1.11 在 V1.10 通道阻塞基础上补上多等待者队列与超时：WAIT 第二参数为超时 tick 数（0 = 无限），超时以 XHG_ETIMEDOUT(-9) 恢复；WAKE 第二参数为唤醒数量（0 = 全部，>0 只唤醒 FIFO 队首），被唤醒者帧 rax 置 0；新增 u_i（超时）/u_j/u_k（FIFO 等待）/u_l（wake-one）/u_m（wake-all）/u_n（tick 伴跑）回归。V1.10 让 ring-3 用户进程能在通道上阻塞等待：WAIT 保存 syscall 帧、置 BLOCKED 并切到下一个 READY 进程，WAKE 唤醒同通道所有 BLOCKED 进程，被唤醒者从 WAIT 返回点恢复。V1.9 把 trap 入口切到真正的内核 PML4，C 处理函数运行在真实内核地址空间，syscall 入口把当前进程用户 PML4 高半条目拷进内核 PML4 以解引用用户缓冲，出口按目标进程 PML4 恢复 CR3。V1.8 做用户态/内核态页表隔离：用户 PML4 把 0..128 MB 低内存（内核镜像、IDT/GDT/TSS、VGA、内核栈、进程表）映射为 supervisor-only（U/S=0），ring-3 读写这些地址直接触发 #PF；trap 全程留在用户 PML4，出口由 stub 按目标进程 PML4 条件式恢复 CR3。此前 V1.7 把磁盘 MFS 接入 VFS，用户程序经 OPEN/FWRITE/READ 写盘重启后仍在；V1.6 给磁盘 MFS 补上 unlink 与扇区复用；V1.5 新增 ATA PIO 驱动和磁盘版 MFS；V1.4 把 ring-3 异常与内核故障分开处理（用户越界访问被杀死、内核继续调度），V1.3 补齐 spin tick 抢占回归并精简用户 ELF 单段链接脚本，V1.2 实现用户程序文件读写，V1.1 实现 ring-3 多任务与抢占式调度，V1.0 第一次让程序进入 ring 3。

## 设计边界

- 目标运行模式：x86-64 Long Mode。
- ABI：只使用自研原生 XHG64 调用约定。
- 不提供 Linux 系统调用兼容层，不复制 Linux 调用号、参数翻译或错误码映射。
- 内核不链接 glibc；GCC、binutils 和后续 QEMU 只作为开发/测试工具。

## 目录

```text
turbo-x/
├── boot/
│   └── boot.S        # BIOS 第一阶段引导扇区：读盘、建页表、进长模式、拷内核
├── kernel/
│   ├── entry.S       # 64 位入口：设置栈并跳转 kmain
│   ├── main.c        # 内核初始化顺序与空闲循环
│   ├── console.c     # 早期 VGA 文本控制台
│   ├── string.c      # freestanding 字符串/内存辅助
│   ├── gdt.c         # GDT 与 TSS 骨架
│   ├── idt.c         # IDT 表与异常报告路径
│   ├── isr.S         # 完整 64 位寄存器异常帧汇编
│   ├── switch.S     # 全帧上下文切换（保存完整中断帧并 iretq 恢复）
│   ├── mm.c          # 静态 bump 内核堆
│   ├── vm.c          # 真实页表激活与 W^X 拆分
│   ├── proc.c        # 进程表、轮询调度、抢占式切换与等待唤醒
│   ├── timer.c       # PIT 通道 0 与 IRQ0 滴答
│   ├── mfs.c         # 内存文件系统
│   ├── dmfs.c        # V1.6 磁盘 MFS（超级块/目录/空闲位图/数据扇区，unlink 回收）
│   ├── ata.c         # V1.5 ATA PIO 驱动（LBA28）
│   ├── vfs.c         # 文件描述符与 VFS 包装
│   ├── elf.c         # ELF64 头校验与 PT_LOAD 段装载
│   ├── user.c        # ring-3 用户程序加载、用户栈与 iretq 进入
│   ├── shell.c       # 最小命令解析器（含 run）
│   ├── syscall.c     # 原生 XHG64 系统调用分发与 int 0x80 入口
│   ├── xhg.h         # 类型、版本、错误码、调用号和模块接口
│   └── link.ld       # 64 位内核链接脚本
├── user/
│   ├── user.ld       # V1.3 单 PT_LOAD 用户链接脚本
│   ├── u_a.S/u_b.S   # ring-3 协作 yield / tick 抢占演示
│   ├── u_c.S/u_d.S   # 文件写 / 读回演示（共享 MFS）
│   └── u_e.S         # V1.4 故障探针：读内核只读页触发 #PF
├── build.sh          # freestanding 内核构建脚本（支持 XHG_AUTO_TEST/USER/FAULT/DISK/WAIT）
├── CHANGELOG.md      # 版本更新记录
└── README.md
```

## 构建

```sh
cd turbo-x
./build.sh
```

产物位于 `build/kernel.elf`、`build/kernel.bin`、`build/boot.bin` 和 `build/floppy.img`（1.44 MB 可启动镜像）。构建使用 `-m64 -ffreestanding -nostdlib`，不链接用户态 C 库。

测试镜像：

```sh
XHG_AUTO_TEST=1 ./build.sh   # 内核 spin tick 抢占回归，出 floppy_test.img
XHG_AUTO_USER=1 ./build.sh   # ring-3 用户程序回归，出 floppy_user.img
XHG_AUTO_FAULT=1 ./build.sh # V1.4 ring-3 故障隔离回归，出 floppy_fault.img
XHG_AUTO_DISK=1 ./build.sh  # V1.5 磁盘 MFS 写/读回，出 floppy_disk.img
XHG_AUTO_DISK_VERIFY=1 ./build.sh # V1.5 磁盘持久化校验，出 floppy_disk_verify.img
XHG_AUTO_DISK_UNLINK=1 ./build.sh # V1.6 删除+扇区回收回归，出 floppy_unlink.img
XHG_AUTO_DISK_UNLINK_VERIFY=1 ./build.sh # V1.6 删除持久化校验，出 floppy_unlink_verify.img
XHG_AUTO_WAIT=1 ./build.sh  # V1.10 ring-3 通道等待/唤醒回归，出 floppy_wait.img
XHG_AUTO_WAIT2=1 ./build.sh # V1.11 FIFO wake-one + 超时回归，出 floppy_wait2.img
XHG_AUTO_SEM=1 ./build.sh  # V1.12 计数信号量回归，出 floppy_sem.img
XHG_AUTO_SEM2=1 ./build.sh # V1.13 多令牌并发/超时重等/令牌上限回归，出 floppy_sem2.img
```

`XHG_AUTO_TEST` 启动后自动创建 spin 任务、跨多个 PIT 量子抢占，打印 `preempt_switches` 与退出码后停机；`XHG_AUTO_USER` 自动跑 u_a/u_b/u_c/u_d；`XHG_AUTO_FAULT` 跑 u_e（读内核页触发 #PF，被杀 exit=270）与 u_a（正常 exit=0），验证故障被 containment、系统继续调度；`XHG_AUTO_WAIT` 跑 u_g（WAIT 通道 7 阻塞）与 u_h（WAKE 通道 7），u_g 被唤醒后从 WAIT 返回点恢复，两者 exit=0。`XHG_AUTO_WAIT2` 跑 u_i（通道 8 等 40 tick 超时，期望 -9）、u_j/u_k（通道 9 等待）、u_l（WAKE 计数 1 只唤醒队首 u_j）、u_m（WAKE 计数 0 唤醒全部 u_k）、u_n（tick 伴跑），六个进程全部 exit=0。`XHG_AUTO_SEM` 跑 u_o（SEM_INIT(0,2)）、u_p/u_q（各消费一个令牌）、u_r（被 POST 唤醒）、u_s（tick 30 POST 并伴跑到 60）、u_t（sem1 等 40 tick 超时 -9），六进程全部 exit=0。`XHG_AUTO_SEM2` 跑 u_v（SEM_INIT(0,3)）、u_w/u_x/u_y（各消费一个令牌）、u_z（超时 -9 后重试被唤醒）、u_aa（tick 40 POST 唤醒 u_z、存两个令牌到 sem1、sem2 填到 1024 上限）、u_ab（轮询 sem1 计数到 2 后消费），七进程全部 exit=0。

V1.5 磁盘 MFS 测试需要第二块 IDE 磁盘（如 `dd if=/dev/zero of=disk.img bs=1M count=4`），写盘轮用 `XHG_AUTO_DISK` 挂载并写 `disk.txt`，持久化轮用 `XHG_AUTO_DISK_VERIFY` 挂载同一磁盘读回：

```sh
qemu-system-x86_64 -accel tcg -machine pc -cpu core2duo -m 128M -net none \
  -drive file=build/floppy_disk.img,format=raw,if=ide,snapshot=on -boot c \
  -drive file=disk.img,format=raw,if=ide,index=2 \
  -display none -serial file:disk.log -no-reboot
```

V1.6 删除回收测试用同一数据盘：写盘轮 `XHG_AUTO_DISK_UNLINK`（`floppy_unlink.img`）验证删除与扇区复用，持久化轮 `XHG_AUTO_DISK_UNLINK_VERIFY`（`floppy_unlink_verify.img`）二次启动确认删除不复活。

QEMU TCG 启动回归（无 KVM，软件模拟）：

```sh
qemu-system-x86_64 -cpu core2duo -m 128M -no-reboot -boot order=c \
  -drive format=raw,file=build/floppy.img -serial file:boot.log
```

镜像按 IDE 硬盘启动（SeaBIOS 软盘 AH=42h 会返回 0x0E），串口输出内核横幅与 shell，`-d int` 可核对零异常。

## XHG64 原生调用约定

| 用途 | 寄存器 |
| --- | --- |
| 系统调用号 | `rax` |
| 参数 1 | `rdi` |
| 参数 2 | `rsi` |
| 参数 3 | `rdx` |
| 参数 4 | `r10` |
| 参数 5 | `r8` |
| 参数 6 | `r9` |
| 返回值 | `rax` |

成功返回非负结果；失败返回负数 XHG 错误码。

### V0.4 已定义调用

| 调用号 | 名称 | 说明 |
| --- | --- | --- |
| 1 | `XHG_SYS_EXIT` | 记录退出码 |
| 2 | `XHG_SYS_WRITE` | 向早期控制台输出字节 |
| 3 | `XHG_SYS_VERSION` | 读取内核版本字符串 |
| 4 | `XHG_SYS_YIELD` | 让出 CPU，触发轮询调度 |
| 5 | `XHG_SYS_TICKS` | 读取内核 tick 计数（PIT 约 100 Hz 递增） |
| 6 | `XHG_SYS_OPEN` | 打开或创建 MFS 文件 |
| 7 | `XHG_SYS_READ` | 从文件描述符读取字节 |
| 8 | `XHG_SYS_CLOSE` | 关闭文件描述符 |
| 9 | `XHG_SYS_GETPID` | 返回当前进程号 |
| 10 | `XHG_SYS_WAIT` | 按通道阻塞当前任务 |
| 11 | `XHG_SYS_WAKE` | 唤醒匹配通道的阻塞任务 |
| 12 | `XHG_SYS_FWRITE` | 向已打开文件写入字节 |
| 13 | `XHG_SYS_UNLINK` | 删除文件（磁盘 MFS 回收扇区） |
| 14 | `XHG_SYS_SEM_INIT` | 初始化计数信号量（id, 初始令牌数） |
| 15 | `XHG_SYS_SEM_WAIT` | 消费令牌或阻塞等待（id, 超时 tick） |
| 16 | `XHG_SYS_SEM_POST` | 唤醒最老等待者或存一个令牌（id） |

## 当前状态

V1.13 在计数信号量上补齐多令牌并发、超时后重等、存储令牌累积与 POST 上限：新增 SEM_COUNT(17) 查询令牌数，`sem_post` 满 1024 返回 XHG_ERANGE；QEMU TCG 实测 `XHG_AUTO_SEM2`：V: INIT3、W/X/Y GOT1/2/3、AA: POST2、AB: STORED2、Z: RETRY_OK，七进程 exit=0；SEM/WAIT2/WAIT/USER/FAULT/TEST/DISK/DISK_USER/DISK_UNLINK 回归全部通过，默认镜像进 shell 正常。

V1.12 实现计数信号量：`sem.c` 提供 SEM_INIT/SEM_WAIT/SEM_POST，通道 100..107 与 WAIT/WAKE 隔离；有令牌立即消费，无令牌阻塞，POST 优先唤醒 FIFO 队首等待者、无等待者存令牌，超时以 -9 恢复可重试。QEMU TCG 实测 `XHG_AUTO_SEM`：O: INIT2、P: GOT1、Q: GOT2、S: POST、R: WOKEN、T: TIMEOUT_OK，六进程 exit=0；WAIT2/WAIT/USER/FAULT/TEST/DISK/DISK_USER/DISK_UNLINK 回归全部通过，默认镜像进 shell 正常。

V1.6 实现磁盘 MFS 删除与空间回收：`dmfs.c` 新增扇区 3–4 空闲位图，`dmfs_unlink` 清目录项并把扇区还回位图，`dmfs_write` 重写时先分配新 run 再释放旧 run；原生 `UNLINK(13)` 经 VFS 接入。QEMU TCG 实测删除轮 `A_UNLINK_OK`、`REUSE_OK start=5`（b.txt 复用 a.txt 释放的扇区），二次启动 `DISK_UNLINK_PERSIST_OK`；原有用户/故障/spin/磁盘回归全部通过。

V1.5 实现 ATA PIO 驱动与磁盘 MFS：`ata.c` 用 LBA28 PIO 读写第二块 IDE 磁盘，`dmfs.c` 在扇区 0 超级块、扇区 1–2 目录、扇区 3 起数据区的布局上落盘文件。QEMU TCG 实测写盘轮 `DISK_READ_OK`，第二次启动挂载同一磁盘 `DISK_PERSIST_OK`；原有用户/故障/spin 回归全部通过。

V1.4 实现 ring-3 故障隔离：`xhg_exception_handler` 区分 CPL3 故障，用户程序越界访问内核内存触发 #PF 时以 `0x100+vector` 退出码杀死肇事进程并切换到下一 READY 进程，内核态故障仍停机；`isr.S` 异常公共入口支持按返回帧切换栈。QEMU TCG 实测 u_e 读 `0x4000000` 触发 vector=14 error=5、exit=270，伴生 u_a 正常 exit=0，三轮稳定，系统无三重故障。

V1.3 完成内核态 spin 任务真实 tick 抢占回归：`shell_auto_test` 用 `test_spin_worker` 按 `xhg_ticks` 忙等跨多个量子，`task_preempt` 计数 `preempt_switches`，QEMU TCG 实测 `preempt_switches=7`、exit code=0、零异常；同时把用户程序链接改为单 PT_LOAD（`user/user.ld`），消除默认 ld 额外生成的 0x6ffffffff000 ELF 头只读段。回归中修复了内核任务合成帧顺序错误（`rip, rflags, cs, ss` → `rip, cs, rflags, rsp, ss`）导致的 #GP 0x200。

V1.2 实现用户程序文件读写：`FWRITE(12)` 系统调用、`OPEN` 校验用户路径、`O_CREAT`、u_c 写 `test.txt` / u_d 读回 `XHG file write OK`；EFER 使能 NXE 修复栈页 XD 位 RSVD #PF，引导读盘改 LBA AH=42h。

V1.1 实现 ring-3 多任务与抢占式调度：每个用户进程独立 PML4，PIT tick 量子到期抢占，u_a 协作 yield、u_b 忙等被 tick 抢占，全部 exit code=0。

V1.0 落地 ELF64 段装载与 ring-3 用户态：`elf_load_user` 解析 PT_LOAD 并映射到用户地址空间，int 0x80 门（DPL=3）把用户调用送入 `xhg_syscall_entry`。

尚未落地：用户态内存隔离的进一步加固（当前内核映射在用户 PML4 中为 supervisor-only，ring-3 访问已会 #PF；后续可做用户页表与内核页表完全分离、内核栈不映射进用户地址空间）、真实硬件/多 CPU 下的内核态抢占回归、磁盘 MFS 的多文件并发分配与删除后的碎片整理。链接脚本沿用基线 VMA `0x4000000`、LMA `0x9000` 和 5 MiB BSS 红线。
