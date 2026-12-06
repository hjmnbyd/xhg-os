; ============================================================
; Linux x86-64 hello world — 一个「真正的 Linux 程序」：
; 不用任何 MiniOS 的东西，只走 Linux 系统调用约定
; （syscall 指令，rax=1 write / rax=60 exit）。
; 它在真 Linux 上能直接跑，在 MiniOS 上靠兼容层跑——
; 两边跑的是同一个文件，这就是兼容层的证明。
; 链接：ld -m elf_x86_64 -static -e _start -Ttext=0x201000
; （MiniOS 用户区 0x200000-0x400000，Linux 默认 0x400000 会越界）
; ============================================================
[bits 64]
section .rodata
msg:    db "Hello from a real Linux ELF, running on MiniOS!", 10
msg_len equ $ - msg

section .text
global _start
_start:
    mov rax, 1              ; Linux write
    mov rdi, 1              ; fd = stdout
    lea rsi, [rel msg]
    mov rdx, msg_len
    syscall

    mov rax, 42             ; 顺手测返回值：write 的返回值存 r13
    mov r13, rax            ; （MiniOS 翻译官应返回 msg_len）

    mov rax, 60             ; Linux exit
    mov rdi, 0              ; code 0
    syscall
