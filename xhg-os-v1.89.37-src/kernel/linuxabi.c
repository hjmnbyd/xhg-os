/* ============================================================
 * MiniOS v1.12/1.13 — Linux 兼容层（翻译官）
 * 目标：让「真正的 Linux 程序」（静态 ELF，用 syscall 指令）
 *   直接在 MiniOS 上跑。原理与 WSL 同源：程序以为自己在跟
 *   Linux 内核说话，中间这个翻译官把 Linux 的调用号和参数
 *   翻成 MiniOS 自己的服务。
 * v1.12 第一级：write/exit/read，跑通纯汇编 hello。
 * v1.13 第二级：brk + arch_prctl(TLS) + auxv 栈布置，
 *   跑通 gcc 编译的 glibc 静态 C 程序。
 *
 * syscall 指令与 int 0x80 的区别：
 *   - 进内核不换栈、不压 SS/RSP（用户 rsp 要自己保存）；
 *   - 返回地址存 RCX，rflags 存 R11，sysretq 原路送回；
 *   - 需要 MSR：EFER.SCE 开指令、STAR 放段选择子、
 *     LSTAR 放入口地址、FMASK 掩 rflags。
 * ============================================================ */
#include "kernel.h"
