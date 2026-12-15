; SPDX-License-Identifier: GPL-2.0-only
; context.asm — x86_64 执行上下文保存/恢复原语
;
; kernel_ctx_switch_regs(save, restore)
;   rdi = save    (kernel_ctx_regs_t*)       保存当前 callee-saved + rsp + 返回 rip
;   rsi = restore (const kernel_ctx_regs_t*) 恢复并跳转到 restore->rip
;
; kernel_ctx_regs_t 布局（8 字节步长）：
;   slot[0..5] = rbx,rbp,r12,r13,r14,r15  → +0..+40（slot[6..12] 未用）
;   sp  → +104    rip → +112
;
; 首次切换：arch_init 把 rip 填 kernel_ctx_entry_trampoline，
; r12 = entry，r13 = arg。switch_regs 做 jmp（不是 call），
; 栈顶已对齐 16，trampoline 直接 call entry。

BITS 64
DEFAULT ABS

section .text

global kernel_ctx_switch_regs
kernel_ctx_switch_regs:
        ; ---- 保存当前 ----
        mov     [rdi + 0],  rbx
        mov     [rdi + 8],  rbp
        mov     [rdi + 16], r12
        mov     [rdi + 24], r13
        mov     [rdi + 32], r14
        mov     [rdi + 40], r15
        lea     rax, [rsp + 8]       ; 弹掉本函数返回地址后的 rsp
        mov     [rdi + 104], rax
        mov     rax, [rsp]           ; 本函数的返回地址 = 恢复点
        mov     [rdi + 112], rax

        ; ---- 恢复目标 ----
        mov     rbx,  [rsi + 0]
        mov     rbp,  [rsi + 8]
        mov     r12,  [rsi + 16]
        mov     r13,  [rsi + 24]
        mov     r14,  [rsi + 32]
        mov     r15,  [rsi + 40]
        mov     rsp,  [rsi + 104]
        mov     rax,  [rsi + 112]
        jmp     rax

; 首次切入新上下文时 rip 指向这里。r12 = entry，r13 = arg。
global kernel_ctx_entry_trampoline
kernel_ctx_entry_trampoline:
        mov     rdi, r13
        call    r12
        ; entry 返回 = 隐式 exit(0)
        xor     edi, edi
        extern   kernel_ctx_exit
        call    kernel_ctx_exit
        ; kernel_ctx_exit 不返回

; 用户上下文首次切入：以 CPL3 进入用户代码。
; r12 = user_rip，r13 = user_rsp（均为用户低半规范地址）。
; 在当前内核栈上构造 iretq 帧后降特权级；iretq 之后不再返回这里。
;
; R1（K-04）：iretq 之前清零全部通用寄存器。
; 不这样做的话，用户程序一开机就能读到内核调用链留在 rax/rcx/rdx/...
; 里的地址与数据 —— 那是信息泄露，且无法用页权限挡住。
; 32 位清零写法（xor r32,r32）会隐式清零高 32 位，正好覆盖全寄存器。
global user_enter_trampoline
user_enter_trampoline:
        push    qword 0x23              ; SS = 用户数据 | RPL3
        push    r13                     ; RSP
        push    qword 0x202             ; RFLAGS = IF=1, bit1=1
        push    qword 0x1B              ; CS = 用户代码 | RPL3
        push    r12                     ; RIP
        xor     eax, eax
        xor     ecx, ecx
        xor     edx, edx
        xor     esi, esi
        xor     edi, edi
        xor     ebx, ebx
        xor     ebp, ebp
        xor     r8d, r8d
        xor     r9d, r9d
        xor     r10d, r10d
        xor     r11d, r11d
        xor     r12d, r12d
        xor     r13d, r13d
        xor     r14d, r14d
        xor     r15d, r15d
        iretq

; ---------------------------------------------------------------------
; R2：arch_user_resume(save, preempt)
; 保存当前内核上下文的返回点，再恢复完整用户中断帧。
; preempt 布局见 arch/x86_64/user.c::arch_user_save_preempt。
global arch_user_resume
arch_user_resume:
        mov     [rdi + 0],  rbx
        mov     [rdi + 8],  rbp
        mov     [rdi + 16], r12
        mov     [rdi + 24], r13
        mov     [rdi + 32], r14
        mov     [rdi + 40], r15
        lea     rax, [rsp + 8]
        mov     [rdi + 104], rax
        mov     rax, [rsp]
        mov     [rdi + 112], rax

        mov     rdi, rsi
        push    qword [rdi + 152]       ; SS
        push    qword [rdi + 56]        ; 用户 RSP
        push    qword [rdi + 136]       ; RFLAGS
        push    qword [rdi + 144]       ; CS
        push    qword [rdi + 128]       ; RIP

        mov     rax, [rdi + 0]
        mov     rbx, [rdi + 8]
        mov     rcx, [rdi + 16]
        mov     rdx, [rdi + 24]
        mov     rbp, [rdi + 48]
        mov     r8,  [rdi + 64]
        mov     r9,  [rdi + 72]
        mov     r10, [rdi + 80]
        mov     r11, [rdi + 88]
        mov     r12, [rdi + 96]
        mov     r13, [rdi + 104]
        mov     r14, [rdi + 112]
        mov     r15, [rdi + 120]
        mov     rsi, [rdi + 32]
        mov     rdi, [rdi + 40]
        iretq

section .note.GNU-stack noalloc noexec nowrite progbits
