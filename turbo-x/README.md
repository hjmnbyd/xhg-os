# XHG Turbo X

**版本：V0.9 — BIOS 引导扇区 + QEMU TCG 启动回归**

XHG Turbo X 是延续 XHG OS 主线的自研 64 位 x86-64 操作系统。V0.9 补上 BIOS 第一阶段引导扇区，把内核组装成可启动镜像，并在 QEMU TCG 下完成真实启动回归：引导扇区 INT 13h 读盘、建恒等页表进长模式、拷贝内核到 0x4000000，内核打印横幅、激活分页与 W^X、进入 shell，IRQ0 约 100 Hz 持续投递且零异常。V0.8 的 tick 驱动抢占式调度保持不变。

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
│   ├── vfs.c         # 文件描述符与 VFS 包装
│   ├── elf.c         # ELF64 头校验与入口读取
│   ├── shell.c       # 最小命令解析器
│   ├── syscall.c     # 原生 XHG64 系统调用分发
│   ├── xhg.h         # 类型、版本、错误码、调用号和模块接口
│   └── link.ld       # 64 位内核链接脚本
├── build.sh          # freestanding 内核构建脚本
├── CHANGELOG.md      # 版本更新记录
└── README.md
```

## 构建

```sh
cd turbo-x
./build.sh
```

产物位于 `build/kernel.elf`、`build/kernel.bin`、`build/boot.bin` 和 `build/floppy.img`（1.44 MB 可启动镜像）。构建使用 `-m64 -ffreestanding -nostdlib`，不链接用户态 C 库。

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

## 当前状态

V0.9 补齐 BIOS 引导扇区与可启动镜像，QEMU TCG 下真实启动回归通过：引导扇区 INT 13h AH=42h 读 kernel.bin 到 0x8000，建恒等 2MB 大页页表，开 PAE/LME/PG 进长模式，拷内核到 0x4000000 并跳转；内核打印横幅、激活分页与 W^X、进入 shell，IRQ0 约 100 Hz 持续投递且零异常。

V0.8 的 tick 驱动抢占式调度保持不变：PIT 约 100 Hz 触发 IRQ0，`irq_tick_handler` 递减当前任务时间片（10 拍，约 100 ms），到期在中断帧内切换到下一个 READY 任务；协作式 yield/block/exit 与抢占式切换共用全帧上下文。`tasks` 查看任务状态与剩余时间片，`spawn` 创建协作 worker，`spin` 创建不让出 CPU 的演示任务验证抢占。

尚未落地的能力包括：ELF 段装载、ring-3 用户栈、独立磁盘镜像的文件系统布局（当前镜像仅含引导扇区+内核）。链接脚本沿用基线 VMA `0x4000000`、LMA `0x9000` 和 5 MiB BSS 红线。
