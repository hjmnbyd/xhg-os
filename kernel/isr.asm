; ============================================================
; MiniOS v0.5 — 中断包装器 + 任务启动
; timer_stub：保现场 → 调调度器换栈 → 恢复现场 → iretq
; start_task：切到伪造好的任务栈帧，iretq 直接进任务
; ============================================================

[bits 64]

extern kb_handler
extern mouse_irq
extern sched_tick
extern pf_handler
; v1.60 KPTI：切换锚点（kpti.c 维护）
extern kpti_kcr3
extern kpti_ucr3
extern kpti_scratch

; ---- KPTI 进内核：中断可能来自 ring3（影子 CR3）也可能来自
; ---- ring0（内核 CR3）。看 iret 帧的 CS RPL：=3 才换表。
; ---- rax 是现场寄存器不能砸，借 scratch 过一手。
%macro KPTI_ENTER 0
    test dword [rsp + 8], 3
    jz %%kern
    mov [rel kpti_scratch], rax
    mov rax, [rel kpti_kcr3]
    mov cr3, rax
    mov rax, [rel kpti_scratch]
%%kern:
%endmacro

; ---- v1.60 补课（12-05）：带错误码的异常（#PF/#GP 等）CPU 多压一个
; ---- 错误码，[rsp+8] 是 RIP 不是 CS——照 KPTI_ENTER 检查会把 RIP
; ---- 低位当 RPL（实测用户态故障 RIP=4017D0 低位 00 被判成内核态，
; ---- 不换表，pf_handler 在影子 CR3 上跑内核代码二次 #PF 停机）。
; ---- 这类桩的 CS 在 [rsp+16]。
%macro KPTI_ENTER_EC 0
    test dword [rsp + 16], 3
    jz %%kern
    mov [rel kpti_scratch], rax
    mov rax, [rel kpti_kcr3]
    mov cr3, rax
    mov rax, [rel kpti_scratch]
%%kern:
%endmacro

; ---- KPTI 回用户：15 个寄存器弹完、rsp 指回 iret 帧（[rsp]=RIP、
; ---- [rsp+8]=CS）。帧 RPL=3 才换影子；换表砸 rax 无妨——iretq 不看它。
; ---- cli 关中断：换表窗口里再来的中断会在影子 CR3 上跑内核代码
; ---- （内核正文不在白名单，取指必 #PF）。iretq 按帧 RFLAGS 恢复 IF。
%macro KPTI_EXIT 0
    test dword [rsp + 8], 3
    jz %%nosw
    cli
    push rax
    mov rax, [rel kpti_ucr3]
    mov cr3, rax
    pop rax
%%nosw:
%endmacro

global kb_stub
global mouse_stub
global timer_stub
global start_task
global pf_stub
global default_stub
global default_stub_ec
global db_stub            ; v1.89.99：向量 1 #DB（单步重布防）
extern default_handler
; v1.89.45 [nest] 异常嵌套抓捕：r0061 判读⑤——三轮异常风暴终点 IP 恒=
; default_stub_ec 入口（桩内再异常→DF→Triple，第一现场被风暴抹掉）。
; 计数器在两个兜底桩入口各 +1：≥2 即「桩内再异常」现行，调 C 侧
; exc_nest_dump 倾倒首帧（[nest] ec/rip/cs/rfl/rsp/ss）后蓄意三重
; 故障重启——现场留在串口日志，REBOOT 语义不变，批驱动照常收轮。
; 计数器在 default_handler 回 shell 前清零（正常兜底不累积）。
extern g_exc_nest
extern exc_nest_dump
extern proc_autopsy       ; v1.89.56：崩场体检直挂兜底桩（[fx] 盲区补）
extern db_handler         ; v1.89.99：#DB 单步重布防（[wpd] 写者序列）
section .data
align 8
exc_zero_idt:   dw 0            ; limit=0
                dq 0            ; base=0 —— lidt 它再 int3 = 蓄意三重故障
section .text                   ; 切回代码段（本文件此前全在默认 .text）

kb_stub:
    KPTI_ENTER
    push rax
    push rcx
    push rdx
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    call kb_handler
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rax
    KPTI_EXIT
    iretq

; v1.89.99 — #DB 桩（向量 1，无错误码，帧同 kb_stub）：
; [wpd] 单步重布防用。#PF 返回时置 TF，写退役后指令边界进这里，
; db_handler 重新上 RO 并清 TF。非布防期 #DB 走 default_handler 兜底。
db_stub:
    KPTI_ENTER
    push rax
    push rcx
    push rdx
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    mov rdi, rsp
    call db_handler
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rax
    KPTI_EXIT
    iretq

mouse_stub:
    KPTI_ENTER
    push rax
    push rcx
    push rdx
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    call mouse_irq
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rax
    KPTI_EXIT
    iretq

timer_stub:
    KPTI_ENTER
    push rax
    push rcx
    push rdx
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    mov rdi, rsp            ; 当前任务的现场指针
    call sched_tick         ; 返回下一个任务的现场指针
    mov rsp, rax
    add rsp, 8              ; 跳过旧的 call 返回地址
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rax
    KPTI_EXIT
    iretq

; start_task(rdi = 任务现场指针)：伪造现场走同一套恢复路径
start_task:
    mov rsp, rdi
    add rsp, 8
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rax
    iretq

; 页错误（14 号异常）：CPU 多压了一个错误码。
; 压栈顺序：SS RSP RFLAGS CS RIP ERR，再压我们的 15 个寄存器。
; pf_handler 可能改帧里的 RIP（跳过闯祸指令），返回后跳过错误码 iretq。
pf_stub:
    push rdx                    ; v1.89.61 送达拍：P=pf_stub 在岗（保 rdx，
    mov dx, 0x3f8               ; 风暴中若 P 缺席=14 号门送达未到桩，
    mov al, 'P'                 ; IDT 门被打坏实锤）
    out dx, al
    pop rdx
    KPTI_ENTER_EC
    push rax
    push rcx
    push rdx
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    mov rdi, rsp
    call pf_handler
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rax
    add rsp, 8              ; 丢掉错误码，对齐 iretq 帧
    KPTI_EXIT
    iretq

; v1.13 — 兜底异常桩（0~31 号异常通用，#PF 除外）。
; 以前这些门全指向 0，用户程序一踩非法指令（比如没开 OSFXSR
; 时的 SSE）就 #UD → 无门 → #PF → #DF 三重重启，屏幕直接回到
; 开机画面，查都查不了。现在统一接住：报个 RIP 就回 shell。
; 注意：有的异常带错误码有的不带。v1.14 起分两个桩：
; default_stub 按「不带」读帧（RIP 在 15*8）；
; default_stub_ec 按「带」读帧（错误码在 15*8，RIP 在 16*8），
; idt.c 把 #DF/#TS/#NP/#SS/#GP/#AC/#CP 指到它。
default_stub:
    KPTI_ENTER
    inc byte [rel g_exc_nest]       ; v1.89.45 [nest]
    cmp byte [rel g_exc_nest], 1
    jbe .go
    mov rdi, rsp
    xor esi, esi
    call proc_autopsy               ; v1.89.56：先落崩场体检（r142233_2 实证
                                    ; exc_nest_dump 未及末尾已 #DF，[fx] 必须
                                    ; 排在最前才活得下来）
    call exc_nest_dump              ; 嵌套现行：倾倒首帧（无 ec 帧 rip 在 [0]）
    lidt [rel exc_zero_idt]
    int3                            ; 蓄意三重故障重启，现场已留串口
.go:
    push rax
    push rcx
    push rdx
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    mov rdi, rsp
    xor esi, esi            ; has_ec = 0
    call default_handler    ; noreturn：回 shell

default_stub_ec:
    KPTI_ENTER_EC
    inc byte [rel g_exc_nest]       ; v1.89.45 [nest]
    cmp byte [rel g_exc_nest], 1
    jbe .go
    mov rdi, rsp
    mov esi, 1
    call proc_autopsy               ; v1.89.56：先落崩场体检（#DF 走本桩，
                                    ; r142233_2 崩轮 [fx] 零输出即此盲区）
    call exc_nest_dump              ; 嵌套现行：倾倒首帧（带 ec 帧 ec=[0] rip=[1]）
    lidt [rel exc_zero_idt]
    int3                            ; 蓄意三重故障重启，现场已留串口
.go:
    push rax
    push rcx
    push rdx
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    mov rdi, rsp
    mov esi, 1              ; has_ec = 1
    call default_handler    ; noreturn：回 shell

; ---- v1.89.57：#DF 专桩（向量 8，IDT 挂 IST1）----
; r18956a 两崩轮 [fx] 零输出的两个机制，这里一起堵：
; ①PF→DF 链里 pf 路径不进 g_exc_nest 计数，#DF 到达时 nest=1 被
;   jbe 跳过验尸——本桩无条件先跑 proc_autopsy；
; ②CPL=0 异常不切栈，内核栈坏时 #DF 压栈即二次 #PF——IDT 门挂
;   IST1 后硬件强制换到 gdt.c 的 ist1_stack，桩必能拿到控制权。
; #DF 自带错误码（恒 0），按 ec 帧处理。
extern storm_sentinel            ; v1.89.61 风暴内哨兵（gdt.c）
global df_stub
df_stub:
    ; v1.89.59 [df*] 逐拍探针：r18958a 三崩轮 v=08 已送达（TR=0060
    ; 合法、IST1 换栈 SP=0x4062d98 在案）而 [fx] 仍零现形——第二死点
    ; 在 KPTI_ENTER_EC 与 proc_autopsy 之间。直写串口 0x3f8 三拍：
    ; A=桩入口、B=KPTI 判型后、C=proc_autopsy 返回。风暴期 LSR 不等，
    ; 丢拍也是定位信息（A 有 B 无=死在 CR3 切换；B 有 [fx] 无=死在
    ; 验尸内部；A 无=硬件送达后未取指，IST1 页映射疑点回炉）。
    mov dx, 0x3f8
    mov al, 'A'
    out dx, al
    KPTI_ENTER_EC
    mov al, 'B'
    out dx, al
    call storm_sentinel             ; v1.89.61 风暴内哨兵（s/I/J/K/L 直写，
                                    ; tick 哨兵在风暴中被盲，改送达路径内比对）
    mov rdi, rsp
    mov esi, 1
    call proc_autopsy               ; 无条件崩场体检（[fx] 首现即抓）
    mov dx, 0x3f8                   ; v1.89.61：C 调用会踩 dx，重装再打 C
    mov al, 'C'
    out dx, al
    call exc_nest_dump              ; 倾倒首帧（带 ec 帧 ec=[0] rip=[1]）
    lidt [rel exc_zero_idt]
    int3                            ; 蓄意三重故障重启，现场已留串口

; ---- v1.89.61 风暴内直写单字符出口（C 侧探针用，不经 serial 链）----
global probe_putc
probe_putc:
    mov eax, edi
    mov dx, 0x3f8
    out dx, al
    ret

; ---- v1.89.62 风暴内直写字符串出口（验尸首组打印直写化）----
; r18961a r3 判读：劫持点在 proc_autopsy 首组打印链（serial_puts/
; serial_putint）内 D 后 E 前——该链每次 call 压栈 + putint 的
; buf[12] 栈写都是风暴上下文的栈接触点。本出口不碰栈不查 LSR，
; 验尸首组改走这里：下批风暴轮 D→E 若打通=serial 链涉案实锤；
; 仍断=劫持在验尸 prologue/call 本身，再往深挖。
; ---- v1.89.71 截断闸 ----
; r18970a 判读实锤：洪流=验尸首句 probe_puts("[fx] t=") 吃进被污染
; 字面量（D 后 E 永缺，洪流=纯 7 字节周期 "=[T%sru" 千万级重复，
; 内核/盘镜像均无源区）。字面量被污染后无 NUL，本出口原样会灌到
; 外部击杀，验尸 D 后全部拍次（E/curp/kn/pml4/F）被淹没。加 96 字符
; 截断闸：超限打 '#' 返回，验尸得以走完全链；字面量干净时全部串
; （最长 xbuf 17 字节）远短于闸，行为不变。
global probe_puts
probe_puts:
    mov rax, rdi
    mov dx, 0x3f8
    xor r8, r8
.loop:
    mov al, [rax]
    test al, al
    jz .done
    out dx, al
    inc rax
    inc r8
    cmp r8, 96
    jb .loop
    mov al, '#'                 ; v1.89.71 截断标记
    out dx, al
.done:
    ret

; ---- v1.63 SMP：AP 本地定时器桩（向量 0x50）----
; AP 只跑内核任务（heartbeat），永远 ring0，不换 KPTI 影子表。
; 完整保现场 → 调每核调度器（ap_sched_tick，账本在 sched.c）→
; 恢复现场 → iretq。EOI 在调度器里统一写 LAPIC。
extern ap_sched_tick
extern ap_frame_check_fail  ; v1.89.43 [frchk] 帧自检倾倒（sched.c）
global ap_timer_stub
ap_timer_stub:
    push rax
    push rcx
    push rdx
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    mov rdi, rsp            ; 当前任务的现场指针
    call ap_sched_tick      ; 返回（可能换成的）任务现场指针
    mov rsp, rax
    add rsp, 8              ; 跳过旧的 call 返回地址
    ; v1.89.43 [frchk]：iret 帧自检——「帧移位一槽」假说现场实锤。
    ; 此刻 rsp 指向 r15 槽：+120=RIP、+128=CS、+136=RFLAGS。
    ; CS 槽非 0x18/0x33（内核/用户码段）即调 C 侧倾倒全帧再照常
    ; iretq；若移位真发生，这里会抓到 CS 槽=RFLAGS(0x202) 的现行。
    mov rax, [rsp+128]      ; CS 槽
    cmp rax, 0x18
    je .ap_frchk_ok
    cmp rax, 0x33
    je .ap_frchk_ok
    mov rdi, rsp            ; 帧基址（r15 槽）
    call ap_frame_check_fail
.ap_frchk_ok:
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rax
    iretq

; v1.89.64 X 拍一票复位：X 闸终局。63 系三轮风暴 X 闸全部单发触发但
; 「X rip=」串口取证串全部丢失（风暴期串口 FIFO 不可靠），改走 int
; 日志定案：RAX=RIP、RBX=CR2 装好寄存器后 lidt 零表 + int3 蓄意三重
; 故障复位——reset_ctx 记录的复位前帧寄存器即定案帧，与串口无关；
; 复位同时终结另一核风暴、int 日志不再膨胀，hb_resets() 可见 REBOOT
; 提前收轮。noreturn，调用方不得再续跑。
global xgate_blow
xgate_blow:
    mov rax, rdi                    ; RIP → RAX（reset_ctx 定案帧）
    mov rbx, rsi                    ; CR2 → RBX
    lidt [rel exc_zero_idt]
    int3                            ; 蓄意三重故障复位
.hang:
    cli
    hlt
    jmp .hang
