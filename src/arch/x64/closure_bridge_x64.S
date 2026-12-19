    .text
    .intel_syntax noprefix
    .align 4

    .globl closure_bridge_asm
    .hidden closure_bridge_asm
    .type closure_bridge_asm, @function
closure_bridge_asm:
    pushfq
    sub rsp, 440
    mov [rsp + 0], rax
    mov [rsp + 8], rbx
    mov [rsp + 16], rcx
    mov [rsp + 24], rdx
    mov [rsp + 32], rbp
    mov [rsp + 48], rdi
    mov [rsp + 56], rsi
    mov [rsp + 64], r8
    mov [rsp + 72], r9
    mov [rsp + 80], r10
    mov [rsp + 88], r11
    mov [rsp + 96], r12
    mov [rsp + 104], r13
    mov [rsp + 112], r14
    mov [rsp + 120], r15
    movups [rsp + 160], xmm0
    movups [rsp + 176], xmm1
    movups [rsp + 192], xmm2
    movups [rsp + 208], xmm3
    movups [rsp + 224], xmm4
    movups [rsp + 240], xmm5
    movups [rsp + 256], xmm6
    movups [rsp + 272], xmm7
    movups [rsp + 288], xmm8
    movups [rsp + 304], xmm9
    movups [rsp + 320], xmm10
    movups [rsp + 336], xmm11
    movups [rsp + 352], xmm12
    movups [rsp + 368], xmm13
    movups [rsp + 384], xmm14
    movups [rsp + 400], xmm15
    stmxcsr [rsp + 416]
    lea rax, [rsp + 456]
    mov [rsp + 40], rax
    mov rax, [rsp + 456]
    mov [rsp + 144], rax
    mov rax, [rsp + 440]
    mov [rsp + 136], rax
    mov rax, [rsp]
    mov rdi, rsp
    mov rsi, [rsp + 448]
    mov rax, rsp
    and rax, 0xf
    jz .Laligned
    push rax
    call common_closure_bridge_handler@PLT
    pop rax
    jmp .Ldone
.Laligned:
    call common_closure_bridge_handler@PLT
.Ldone:
    mov rax, [rsp + 144]
    mov [rsp + 456], rax
    mov rax, [rsp + 128]
    mov [rsp + 448], rax
    cmp dword ptr [rsp + 420], 0
    je .Lenter_slots
    mov [rsp + 456], rax
.Lenter_slots:
    mov eax, [rsp + 416]
    and eax, 0xffff
    mov [rsp + 428], eax
    ldmxcsr [rsp + 428]
    movups xmm0, [rsp + 160]
    movups xmm1, [rsp + 176]
    movups xmm2, [rsp + 192]
    movups xmm3, [rsp + 208]
    movups xmm4, [rsp + 224]
    movups xmm5, [rsp + 240]
    movups xmm6, [rsp + 256]
    movups xmm7, [rsp + 272]
    movups xmm8, [rsp + 288]
    movups xmm9, [rsp + 304]
    movups xmm10, [rsp + 320]
    movups xmm11, [rsp + 336]
    movups xmm12, [rsp + 352]
    movups xmm13, [rsp + 368]
    movups xmm14, [rsp + 384]
    movups xmm15, [rsp + 400]
    mov rbx, [rsp + 8]
    mov rcx, [rsp + 16]
    mov rdx, [rsp + 24]
    mov rbp, [rsp + 32]
    mov rdi, [rsp + 48]
    mov rsi, [rsp + 56]
    mov r8, [rsp + 64]
    mov r9, [rsp + 72]
    mov r10, [rsp + 80]
    mov r11, [rsp + 88]
    mov r12, [rsp + 96]
    mov r13, [rsp + 104]
    mov r14, [rsp + 112]
    mov r15, [rsp + 120]
    mov rax, [rsp + 136]
    push rax
    popfq
    mov rax, [rsp]
    cmp dword ptr [rsp + 420], 0
    je .Lenter_exit
    lea rsp, [rsp + 456]
    ret
.Lenter_exit:
    lea rsp, [rsp + 448]
    ret
    .size closure_bridge_asm, . - closure_bridge_asm

    .globl closure_bridge_asm_end
    .hidden closure_bridge_asm_end
closure_bridge_asm_end:

    .section .note.GNU-stack,"",@progbits
