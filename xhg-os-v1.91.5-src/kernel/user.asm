; ============================================================
; MiniOS v1.1 — 用户态进出（ring 3）
; enter_user：iretq 降级进用户程序（特权级只能降不能升，
;   所以「进」用 iretq 伪造返回现场，「出」靠 exit 系统调用）。
; int80_stub：用户程序 int 0x80 进内核。CPU 发现来自 ring 3，
;   自动切到 TSS.rsp0 的内核栈，栈顶压着 SS RSP RFLAGS CS RIP。
; gdt_reload：lgdt 换新 GDT 后重装段寄存器（CS 要远返回重装）。
; ============================================================

[bits 64]

global gdt_reload
global gdt_ap_reload
global gdt_ap_reload_tr
global enter_user
global int80_stub
global syscall_stub
global child_trampoline
global kill_trampoline
global exit_to_shell
global saved_rsp
extern int80_handler
extern linux_syscall
extern user_resume
extern proc_sig_exit
extern probe_xs_hit             ; v1.89.87 [xs]：退出路径劫持抓拍（proc.c）
extern sysc_krsp
extern sysc_ursp
extern cur_ursp_slot
extern cur_kstack_top
; v1.60 KPTI：切换锚点（kpti.c 维护，调度器同步）
extern kpti_kcr3
extern kpti_ucr3
extern kpti_scratch

; gdt_reload(rdi = &gdtr)
gdt_reload:
    lgdt [rdi]
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    ; 重装 CS：远返回到下一条指令（64 位下 CS 只能这样换）
    lea rax, [rel .cont]
    push 0x18
    push rax
    retfq
.cont:
    mov ax, 0x40        ; TSS 选择子（v1.14：TSS 挪到 0x40）
    ltr ax
    ret

; gdt_ap_reload(rdi = &gdtr)——v1.89.37 AP 专用：只换 GDT+段寄存器，
; 不 ltr。TSS 全局单份，BSP gdt_user_init 已 ltr 过、描述符已 busy；
; AP 再 ltr 同一 TSS = #GP(e=0040)（v1.89.36 秒崩循环根因：AP 崩→
; 三重故障→全机 reset→引导循环）。AP 不进 ring3，rsp0 用不到，
; TR 保持 0 即可。
gdt_ap_reload:
    lgdt [rdi]
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    lea rax, [rel .acont]
    push 0x18
    push rax
    retfq
.acont:
    ret

; gdt_ap_reload_tr(rdi = &gdtr)——v1.89.58 AP 专用：lgdt + 重装段寄存器
; + ltr 0x60（AP 自己的 TSS 描述符，available）。r18957a r5 崩轮实锤：
; #DF 门挂 IST1 后送达要读 TR→TSS.ist[0]，TR=0 即 #GP→三重故障；
; 0x40 已被 BSP ltr 成 busy 不能再 ltr（v1.89.36 教训），AP 用 0x60。
gdt_ap_reload_tr:
    lgdt [rdi]
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    lea rax, [rel .atrcont]
    push 0x18
    push rax
    retfq
.atrcont:
    mov ax, 0x60        ; AP 专用 TSS 选择子（gdt[12]，available）
    ltr ax
    ret

; enter_user(rdi = 程序入口, rsi = 用户栈顶)
enter_user:
    mov rax, rsp
    mov [rel saved_rsp], rax     ; 记下 ring 0 的栈，exit 时原路回来
    push 0x2B                    ; SS = 用户数据段 | RPL3
    push rsi                     ; 用户栈顶
    push 0x202                   ; RFLAGS（开中断）
    push 0x33                    ; CS = 用户代码段 | RPL3（v1.14：0x30|3，Linux 同款）
    push rdi                     ; RIP = 程序入口
    ; v1.28：iretq 前把全部通用寄存器清零（真 Linux 内核进新程序
    ; 也保证寄存器清零）。不清的话，内核残留的 r9 之类会被 glibc
    ; 当成 rtld_fini 注册进 exit 处理器表，exit 时 demangle 成野
    ; 指针一调就崩（实测 PAGE FAULT 0x600000）。
    xor eax, eax
    mov rbx, rax
    mov rcx, rax
    mov rdx, rax
    mov rsi, rax
    mov rdi, rax
    mov rbp, rax
    mov r8,  rax
    mov r9,  rax
    mov r10, rax
    mov r11, rax
    mov r12, rax
    mov r13, rax
    mov r14, rax
    mov r15, rax
    ; v1.60 KPTI：进 ring3 前换用户影子（此刻在 ring0 栈上，内核 CR3 可写）。
    ; cli 关中断：换表窗口里来时钟中断，就会在影子 CR3 上跑内核代码
    ; （实测 sched_hold 取指 #PF——内核正文不在白名单）。iretq 按帧里
    ; 的 RFLAGS（0x202）恢复 IF，ring3 照常开中断。
    cli
    push rax
    mov rax, [rel kpti_ucr3]
    ; v1.91.5：锚点判零——kpti_init 未跑（kpti_ucr3=0）时写 CR3=0
    ; = 取指走物理 0 垃圾 PML4 = #PF RSVD→#DF→Triple（r18272_1 定谳
    ; 签名）。锚点未就绪就留在内核 CR3（用户区映射齐全，iretq 照常）。
    test rax, rax
    jz .noswap
    mov cr3, rax
.noswap:
    pop rax
    iretq                        ; 特权级 0 → 3，一去不回头（除非 exit）

; 注意：这个变量必须放可写段。裸放在代码后面会被链接进
; .text（只读），enter_user 一写它就触发页保护（实测踩过）。
section .data
saved_rsp: dq 0

; int 0x80（来自 ring 3）：已在 TSS.rsp0 内核栈上
; 栈顶（15 个寄存器之后）：RIP CS RFLAGS RSP SS
int80_stub:
    ; v1.60 KPTI：int 0x80 必来自 ring3（影子 CR3），第一步换回内核页表。
    ; rax 是系统调用号不能砸，借 scratch 过一手（本页在影子里有映射）。
    mov [rel kpti_scratch], rax
    mov rax, [rel kpti_kcr3]
    mov cr3, rax
    mov rax, [rel kpti_scratch]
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
    ; 15 个寄存器是倒序压栈的：rsp[0]=r15 ... rsp[14*8]=rax。
    ; 用户参数槽：rdi=regs[4]→rsp+10*8，rsi=regs[3]→rsp+11*8，rdx=regs[2]→rsp+12*8
    mov rdi, rax                 ; 参数1：系统调用号（用户 rax）
    mov rsi, [rsp + 10*8]        ; 参数2：用户 rdi
    mov rdx, [rsp + 11*8]        ; 参数3：用户 rsi
    mov rcx, [rsp + 12*8]        ; 参数4：用户 rdx
    lea r8, [rsp + 15*8]         ; 参数5：iret 帧（exit 要改写它）
    call int80_handler
    mov [rsp + 14*8], rax        ; 用户 rax = 返回值（regs[0]）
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
    ; v1.60 KPTI：回 ring3 前换回用户影子 CR3（帧在 sys_stack 上，
    ; 影子白名单里有这页，iretq 照常弹）。cli 防换表窗口吃中断
    ; （iretq 按帧 RFLAGS 恢复 IF）。
    ; v1.63 修复：exit 会把帧改写回 ring 0（user_resume，CS=0x18），
    ; 无条件换影子 = ring0 跑在影子地址空间上——run3 一跑 exit 就
    ; 三重故障（user_resume 取指 #PF → pf_handler halt 路调
    ; sched_hold 又 #PF → 递归烧栈 → double fault。v1.60 起潜伏，
    ; 历届回归 run3 后机器都悄悄重启过）。照 isr.asm 的 KPTI_EXIT
    ; 按帧 CS 判断：只有真回 ring3 才换影子。
    test dword [rsp + 8], 3
    jz .iret_kernel
    cli
    push rax
    mov rax, [rel kpti_ucr3]
    test rax, rax                ; v1.91.5：锚点判零（同 enter_user）
    jz .noswap80
    mov cr3, rax
.noswap80:
    pop rax
.iret_kernel:
    iretq
; ============================================================
; v1.12 — syscall 指令入口（Linux 兼容层）
; 与 int 0x80 的三点不同：
;   1. 不自动换栈：用户 rsp 存进当前进程的 rsp 槽，切到该进程
;      的专用内核栈（v1.18 起每进程一份，fork 的父子不互踩）；
;   2. 返回地址存 RCX，rflags 存 R11（CPU 自动存）；
;   3. 返回用 sysretq（从 RCX/R11 恢复），不走 iretq。
; 栈布局（压栈后）：rsp+0=r15 +1=r14 +2=r13 +3=r12 +4=rbp +5=rbx
;                   +6=r9 +7=r8 +8=r10 +9=rdx +10=rsi +11=rdi
;                   +12=rax +13=rcx +14=r11
; v1.18：被调用者保存寄存器（rbx rbp r12-r15）也进现场——
;   父进程靠内核 C 函数按 ABI 原样归还它们，但 fork 的子进程
;   现场是从零画的，少了这 6 个，子进程回来 rbp 就是垃圾，
;   glibc 的 __libc_fork 收尾一碰栈金丝雀（-0x38(%rbp)）就崩。
; ============================================================
syscall_stub:
    ; v1.60 KPTI：syscall 必来自 ring3（影子 CR3），第一步换回内核页表。
    ; rax 是系统调用号不能砸，借 scratch 过一手（本页在影子里有映射）。
    ; 对照 int80_stub：v1.60 首版漏了这里——往 sysc_ursp/进程 kstack
    ; 压栈时还在影子 CR3 上（内核全局与堆不可见），用户程序必崩。
    mov [rel kpti_scratch], rax
    mov rax, [rel kpti_kcr3]
    mov cr3, rax
    mov rax, [rel kpti_scratch]
    ; 进内核不换栈不压 SS/RSP，用户 rsp 只能先借全局暂存一格
    ; （此刻 IF=0，FMASK 清的，没有中断会来抢这一格）
    mov [rel sysc_ursp], rsp
    mov rsp, [rel cur_kstack_top]
    push r11
    push rcx
    push rax
    push rdi
    push rsi
    push rdx
    push r10
    push r8
    push r9
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    ; 用户 rsp 从暂存格搬进当前进程自己的槽
    mov rax, [rel cur_ursp_slot]
    mov rcx, [rel sysc_ursp]
    mov [rax], rcx
    mov rdi, [rsp + 12*8]        ; 参数1：调用号（用户 rax）
    mov rsi, [rsp + 11*8]        ; 参数2：用户 rdi
    mov rdx, [rsp + 10*8]        ; 参数3：用户 rsi
    mov rcx, [rsp + 9*8]         ; 参数4：用户 rdx
    mov r8,  [rsp + 8*8]         ; 参数5：用户 r10（v1.13：prlimit64 要第 4 参）
    mov r9, rsp                  ; 参数6：15 寄存器现场（v1.18：fork 抄它、exec 改它）
    call linux_syscall
    mov r11, 0x4C494E5558455854     ; EXIT_MAGIC（nasm 自动编码 64 位立即数；
    cmp rax, r11                    ; r11 本就是破坏性寄存器，随便踩）
    je .exit_path
    mov [rsp + 12*8], rax        ; 用户 rax = 返回值
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    pop r9
    pop r8
    pop r10
    pop rdx
    pop rsi
    pop rdi
    pop rax
    pop rcx                      ; RCX = 返回地址
    pop r11                      ; R11 = 用户 rflags
    mov rsp, [rel cur_ursp_slot] ; 回当前进程的用户栈
    mov rsp, [rsp]
    ; v1.60 KPTI：此刻还在内核 CR3，用户栈内核也摸得到——
    ; 借用户栈存 rax，换影子后 sysret 直接回 ring3。cli 防换表窗口
    ; 吃中断（sysret 按 R11 恢复 IF）。
    cli
    push rax
    mov rax, [rel kpti_ucr3]
    test rax, rax                ; v1.91.5：锚点判零（同 enter_user）
    jz .noswapsc
    mov cr3, rax
.noswapsc:
    pop rax
    o64 sysret                   ; nasm 写法：REX.W 前缀的 sysret
.exit_path:
    ; exit：栈换回 shell 的，跳 user_resume（它 ret 回 run_cmd，
    ; 与 int 0x80 的 exit 同一条闭环路）。v1.18：只有主进程走这；
    ; 子进程的 exit 在内核里变僵尸，根本回不到这行。
    ; 坑：int 0x80 的 exit 靠 iretq 恢复 rflags（帧里 0x202 开中断）；
    ; syscall 的 exit 没走 sysret，FMASK 清掉的 IF 得自己补回来，
    ; 不然 shell 回来后时钟/键盘中断全哑。
    ; v1.89.87 [xs]：抓现行——谁走到这（pid/main 即 curp 身份）。
    ; w=1=.exit_path；此路任务即将终结，寄存器无需保护。
    mov rdi, 1
    call probe_xs_hit
    mov rsp, [rel saved_rsp]
    push 0x202
    popf
    jmp user_resume

; ============================================================
; v1.18 — 子进程第一次上场的落脚点
; fork 时内核在子进程内核栈顶画好 15 寄存器现场（rax=0），
; 调度器经 iret 帧落到这里：弹完寄存器直接 sysret 回用户态，
; 仿佛它自己刚从 fork 系统调用返回（rax=0 = 我是子进程）。
; ============================================================
child_trampoline:
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    pop r9
    pop r8
    pop r10
    pop rdx
    pop rsi
    pop rdi
    pop rax
    pop rcx                      ; RCX = 返回地址（继承父的）
    pop r11                      ; R11 = 用户 rflags
    mov rsp, [rel cur_ursp_slot]
    mov rsp, [rsp]
    ; v1.60 KPTI：同 syscall 出口——先落用户栈再换影子（cli 防窗口吃中断）
    cli
    push rax
    mov rax, [rel kpti_ucr3]
    test rax, rax                ; v1.91.5：锚点判零（同 enter_user）
    jz .noswapct
    mov cr3, rax
.noswapct:
    pop rax
    o64 sysret

; ============================================================
; v1.18 — 致命信号改道的落脚点（时钟中断发现用户态进程头上
; 挂着致命信号时，把中断帧的 RIP 改到这、CS/SS 换内核段）。
; proc_sig_exit 是 noreturn：主进程回 shell，子进程变僵尸。
; ============================================================
kill_trampoline:
    sti
    call proc_sig_exit

; ============================================================
; v1.18 — 主进程了断后回 shell（与 syscall_stub 的 exit 路同款：
; 换回 shell 的栈、补回 IF、跳 user_resume 打印退出码）。
; ============================================================
exit_to_shell:
    ; v1.89.87 [xs]：抓现行——w=2=exit_to_shell；同上无需保寄存器。
    mov rdi, 2
    call probe_xs_hit
    mov rsp, [rel saved_rsp]
    push 0x202
    popf
    jmp user_resume
