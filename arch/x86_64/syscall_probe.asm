; SPDX-License-Identifier: GPL-2.0-only
; SysV callable test probe. Save caller GPRs before installing sentinels.
; Arguments: nr=rdi, outputs for rbx/rbp/r12/r13/r14=rsi/rdx/rcx/r8/r9,
; output for r15=[entry rsp+8]. All output pointers are trusted test memory.
BITS 64
section .text
global kernel_syscall_probe
kernel_syscall_probe:
        push rbx
        push rbp
        push r12
        push r13
        push r14
        push r15
        sub rsp, 56
        mov [rsp], rsi
        mov [rsp+8], rdx
        mov [rsp+16], rcx
        mov [rsp+24], r8
        mov [rsp+32], r9
        mov r10, [rsp+112]       ; 56 locals + 48 saves + 8 return
        mov [rsp+40], r10
        mov rax, rdi
        xor edi, edi
        xor esi, esi
        xor edx, edx
        xor ecx, ecx
        xor r8d, r8d
        xor r9d, r9d
        mov rbx, 0x1111111111111111
        mov rbp, 0x2222222222222222
        mov r12, 0x3333333333333333
        mov r13, 0x4444444444444444
        mov r14, 0x5555555555555555
        mov r15, 0x6666666666666666
        int 0x80
        mov r10, [rsp]
        mov [r10], rbx
        mov r10, [rsp+8]
        mov [r10], rbp
        mov r10, [rsp+16]
        mov [r10], r12
        mov r10, [rsp+24]
        mov [r10], r13
        mov r10, [rsp+32]
        mov [r10], r14
        mov r10, [rsp+40]
        mov [r10], r15
        add rsp, 56
        pop r15
        pop r14
        pop r13
        pop r12
        pop rbp
        pop rbx
        ret
section .note.GNU-stack noalloc noexec nowrite progbits
