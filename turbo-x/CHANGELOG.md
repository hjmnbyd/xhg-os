# XHG Turbo X 更新记录

## V0.3 — 2026-12-12

### 新增内核骨架

- 新增 64 位入口 `kernel/entry.S`：进入长模式后设置内核栈，跳转 `kmain`，空闲路径执行 `cli; hlt`。
- 新增 `kernel/main.c`：初始化早期控制台，打印 XHG Turbo X V0.3 启动信息，进入内核空闲循环。
- 新增 `kernel/console.c`：实现 80×25 VGA 文本控制台的清屏、字符输出、换行、退格和滚动。
- 新增 `kernel/syscall.c`：实现原生 XHG64 系统调用分发器。
- 新增 `kernel/xhg.h`：定义 64 位基础类型、版本字符串、XHG 错误码和原生调用号。
- 新增 `kernel/link.ld`：沿用基线 64 位链接布局，VMA `0x4000000`、LMA `0x9000`，保留 5 MiB BSS 红线检查。
- 新增 `build.sh`：使用 freestanding 64 位编译选项汇编入口、编译 C 源码、链接内核并检查 BSS 边界。

### 原生 ABI

- 定义 XHG64 寄存器约定：`rax` 为调用号，`rdi/rsi/rdx/r10/r8/r9` 为参数，`rax` 为返回值。
- V0.3 提供 `exit`、`write`、`version`、`yield`、`ticks` 五个原生服务。
- 未识别调用返回 `XHG_ENOSYS`。

### 明确排除

- 不加入 Linux 系统调用号表。
- 不实现 Linux 参数、错误码或信号语义翻译层。
- 不链接 glibc，不把用户态 Linux ABI 作为兼容目标。

### 构建与校验范围

- 构建目标为 freestanding 内核 ELF 与二进制镜像。
- V0.3 尚未集成独立磁盘镜像组装、ring-3 ELF64 装载和 QEMU 启动回归；这些列入后续版本。

### 后续里程碑

- GDT/TSS、IDT 与异常帧的完整 64 位上下文保存。
- 内核堆、页表映射和用户/内核地址空间隔离。
- 进程表、上下文切换、等待与唤醒。
- VFS/MFS、原生 ELF64 应用装载和 Shell。
- 完整 QEMU TCG 启动日志、心跳与崩溃关键词回归。
