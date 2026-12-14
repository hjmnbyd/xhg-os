; v1.14 判别实验 v2：syscall 前后各读一次 CS/SS。
; 若第二次打印 CS=0033 → QEMU 的 sysret 装段偏移 +0x10（实锤）；
; 若两次都是 0023 → sysret 无辜，另有改写者。
[bits 64]
section .data
buf: times 64 db 0

section .text
global _start
_start:
    lea rsi, [rel buf]

    ; 第 1 次：进内核后、第一次 syscall 前
    xor eax, eax
    mov ax, cs
    mov r12d, eax
    xor eax, eax
    mov ax, ss
    mov r13d, eax
    mov byte [rsi+0], '1'
    call dump                 ; "1: CS=xxxx SS=xxxx\n"，rsi 前进 16

    ; 3 次 write syscall（每次都经历 syscall→sysret 往返）
    mov r15d, 3
.loop:
    mov eax, 1                ; SYS_write
    mov edi, 1
    mov edx, 0                ; 长度 0，不打印东西
    syscall
    dec r15d
    jnz .loop

    ; 第 2 次：几个 sysret 往返之后
    xor eax, eax
    mov ax, cs
    mov r12d, eax
    xor eax, eax
    mov ax, ss
    mov r13d, eax
    mov byte [rsi+0], '2'
    call dump

    mov eax, 1                ; SYS_write：把两行一起打出来
    mov edi, 1
    lea rdx, [rel buf]
    mov rdx, rsi
    lea rsi, [rel buf]
    sub rdx, rsi              ; 长度 = 已写字节数
    syscall

    mov eax, 60               ; SYS_exit
    xor edi, edi
    syscall

; 打印 "N: CS=xxxx SS=xxxx\n" 到 [rsi]，rsi 前进 16。
; N 取 [rsi]，CS/SS 取 r12/r13。用 rax/rcx/rdx/r8/r14/r15。
dump:
    mov byte [rsi+1], ':'
    mov byte [rsi+2], ' '
    mov byte [rsi+3], 'C'
    mov byte [rsi+4], 'S'
    mov byte [rsi+5], '='
    lea rdi, [rsi+6]
    mov eax, r12d
    call hex4
    mov byte [rsi+10], ' '
    mov byte [rsi+11], 'S'
    mov byte [rsi+12], 'S'
    mov byte [rsi+13], '='
    lea rdi, [rsi+14]
    mov eax, r13d
    call hex4
    mov byte [rsi+18], 10
    add rsi, 19
    ret

; eax 低 16 位按 4 位十六进制写到 [rdi..rdi+3]，rdi 前进
hex4:
    mov r14d, eax
    mov r15d, 4
.dig:
    dec r15d
    mov eax, r14d
    mov ecx, r15d
    shl ecx, 2
    shr rax, cl
    and eax, 0xF
    cmp al, 10
    jb .num
    add al, 'a'-10
    jmp .st
.num:
    add al, '0'
.st:
    mov [rdi], al
    inc rdi
    test r15d, r15d
    jnz .dig
    ret
