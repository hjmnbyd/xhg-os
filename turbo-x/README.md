# XHG Turbo X

**版本：V0.6 — 真实上下文切换、轮询调度与等待唤醒**

XHG Turbo X 是延续 XHG OS 主线的自研 64 位 x86-64 操作系统。V0.6 在 V0.5 分页与异常门之上落地真实上下文切换：`xhg_switch` 保存/恢复 callee-saved 寄存器并换栈，`task_create` 分配内核栈构造初始帧，轮询调度在 READY 任务间切换，`task_wait/task_wake` 支持按通道阻塞与唤醒。

## 设计边界

- 目标运行模式：x86-64 Long Mode。
- ABI：只使用自研原生 XHG64 调用约定。
- 不提供 Linux 系统调用兼容层，不复制 Linux 调用号、参数翻译或错误码映射。
- 内核不链接 glibc；GCC、binutils 和后续 QEMU 只作为开发/测试工具。

## 目录

```text
turbo-x/
├── kernel/
│   ├── entry.S       # 64 位入口：设置栈并跳转 kmain
│   ├── main.c        # 内核初始化顺序与空闲循环
│   ├── console.c     # 早期 VGA 文本控制台
│   ├── string.c      # freestanding 字符串/内存辅助
│   ├── gdt.c         # GDT 与 TSS 骨架
│   ├── idt.c         # IDT 表与异常报告路径
│   ├── isr.S         # 完整 64 位寄存器异常帧汇编
│   ├── switch.S     # 上下文切换（保存/恢复 callee-saved 寄存器并换栈）
│   ├── mm.c          # 静态 bump 内核堆
│   ├── vm.c          # 真实页表激活与 W^X 拆分
│   ├── proc.c        # 进程表、轮询调度、上下文切换与等待唤醒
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

产物位于 `build/kernel.elf` 和 `build/kernel.bin`。构建使用 `-m64 -ffreestanding -nostdlib`，不链接用户态 C 库。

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
| 5 | `XHG_SYS_TICKS` | 读取内核 tick 计数（当前为 0） |
| 6 | `XHG_SYS_OPEN` | 打开或创建 MFS 文件 |
| 7 | `XHG_SYS_READ` | 从文件描述符读取字节 |
| 8 | `XHG_SYS_CLOSE` | 关闭文件描述符 |
| 9 | `XHG_SYS_GETPID` | 返回当前进程号 |
| 10 | `XHG_SYS_WAIT` | 按通道阻塞当前任务 |
| 11 | `XHG_SYS_WAKE` | 唤醒匹配通道的阻塞任务 |

## 当前状态

V0.6 已实现真实上下文切换：`xhg_switch` 保存/恢复 callee-saved 寄存器并换栈，`task_create` 分配内核栈构造初始帧，轮询调度在 READY 任务间切换，`task_wait/task_wake` 支持按通道阻塞与唤醒。`tasks` 命令查看任务状态，`spawn` 命令创建演示 worker 验证切换路径。

尚未落地的能力包括：定时器中断与抢占式调度、ELF 段装载、ring-3 用户栈、独立磁盘镜像组装和 QEMU TCG 启动回归。链接脚本沿用基线 VMA `0x4000000`、LMA `0x9000` 和 5 MiB BSS 红线。
