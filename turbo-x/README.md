# XHG Turbo X

**版本：V0.3 — 原生 64 位内核骨架**

XHG Turbo X 是延续 XHG OS 主线的自研 64 位 x86-64 操作系统。V0.3 先交付独立的内核源码骨架：64 位入口、早期控制台、原生 XHG64 系统调用分发和基础构建链接脚本。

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
│   ├── main.c        # 内核初始化与空闲循环
│   ├── console.c     # 早期 VGA 文本控制台
│   ├── syscall.c     # 原生 XHG64 系统调用分发
│   ├── xhg.h         # 类型、版本、错误码和调用号定义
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

### V0.3 已定义调用

| 调用号 | 名称 | 说明 |
| --- | --- | --- |
| 1 | `XHG_SYS_EXIT` | 记录退出码 |
| 2 | `XHG_SYS_WRITE` | 向早期控制台输出字节 |
| 3 | `XHG_SYS_VERSION` | 读取内核版本字符串 |
| 4 | `XHG_SYS_YIELD` | 让出 CPU，执行 `hlt` |
| 5 | `XHG_SYS_TICKS` | 读取内核 tick 计数（V0.3 暂为 0） |

## 当前状态

V0.3 是源码骨架版本，已完成静态编译/链接结构；ring-3 ELF64 装载、进程调度、内存页表、文件系统和完整磁盘镜像启动回归属于后续里程碑。链接脚本沿用现有基线的 VMA `0x4000000`、LMA `0x9000` 和 5 MiB BSS 红线。
