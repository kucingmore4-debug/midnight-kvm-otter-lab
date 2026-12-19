    .text
    .balign 16
    .globl closure_bridge_asm
    .hidden closure_bridge_asm
    .type closure_bridge_asm, %function
closure_bridge_asm:
    bti c
    sub sp, sp, #832
    stp x0, x1, [sp, #24]
    stp x2, x3, [sp, #40]
    stp x4, x5, [sp, #56]
    stp x6, x7, [sp, #72]
    stp x8, x9, [sp, #88]
    stp x10, x11, [sp, #104]
    stp x12, x13, [sp, #120]
    stp x14, x15, [sp, #136]
    stp x16, x17, [sp, #152]
    stp x18, x19, [sp, #168]
    stp x20, x21, [sp, #184]
    stp x22, x23, [sp, #200]
    stp x24, x25, [sp, #216]
    stp x26, x27, [sp, #232]
    stp x28, x29, [sp, #248]
    str x30, [sp, #264]
    stp q0, q1, [sp, #272]
    stp q2, q3, [sp, #304]
    stp q4, q5, [sp, #336]
    stp q6, q7, [sp, #368]
    stp q8, q9, [sp, #400]
    stp q10, q11, [sp, #432]
    stp q12, q13, [sp, #464]
    stp q14, q15, [sp, #496]
    stp q16, q17, [sp, #528]
    stp q18, q19, [sp, #560]
    stp q20, q21, [sp, #592]
    stp q22, q23, [sp, #624]
    stp q24, q25, [sp, #656]
    stp q26, q27, [sp, #688]
    stp q28, q29, [sp, #720]
    stp q30, q31, [sp, #752]
    mrs x17, nzcv
    str x17, [sp, #784]
    mrs x17, fpcr
    str x17, [sp, #792]
    mrs x17, fpsr
    str x17, [sp, #800]
    add x17, sp, #832
    str x17, [sp, #8]
    mov x0, sp
    ldr x1, [sp, #832]
    adrp x17, :got:common_closure_bridge_handler
    ldr x17, [x17, :got_lo12:common_closure_bridge_handler]
    blr x17
    ldr x17, [sp, #784]
    msr nzcv, x17
    ldr x17, [sp, #792]
    msr fpcr, x17
    ldr x17, [sp, #800]
    msr fpsr, x17
    ldp q0, q1, [sp, #272]
    ldp q2, q3, [sp, #304]
    ldp q4, q5, [sp, #336]
    ldp q6, q7, [sp, #368]
    ldp q8, q9, [sp, #400]
    ldp q10, q11, [sp, #432]
    ldp q12, q13, [sp, #464]
    ldp q14, q15, [sp, #496]
    ldp q16, q17, [sp, #528]
    ldp q18, q19, [sp, #560]
    ldp q20, q21, [sp, #592]
    ldp q22, q23, [sp, #624]
    ldp q24, q25, [sp, #656]
    ldp q26, q27, [sp, #688]
    ldp q28, q29, [sp, #720]
    ldp q30, q31, [sp, #752]
    ldp x0, x1, [sp, #24]
    ldp x2, x3, [sp, #40]
    ldp x4, x5, [sp, #56]
    ldp x6, x7, [sp, #72]
    ldp x8, x9, [sp, #88]
    ldp x10, x11, [sp, #104]
    ldp x12, x13, [sp, #120]
    ldp x14, x15, [sp, #136]
    ldp x16, x17, [sp, #152]
    ldp x18, x19, [sp, #168]
    ldp x20, x21, [sp, #184]
    ldp x22, x23, [sp, #200]
    ldp x24, x25, [sp, #216]
    ldp x26, x27, [sp, #232]
    ldp x28, x29, [sp, #248]
    ldr x30, [sp, #264]
    ldr x17, [sp, #160]
    str x17, [sp, #832]
    ldr x17, [sp, #8]
    add sp, x17, #16
    ldr x17, [sp, #-16]
    br x17
    .globl closure_bridge_asm_end
    .hidden closure_bridge_asm_end
closure_bridge_asm_end:
    .size closure_bridge_asm, .-closure_bridge_asm
    .section .note.GNU-stack,"",@progbits
    .section .note.gnu.property,"a"
    .balign 8
    .long 4
    .long 16
    .long 5
    .asciz "GNU"
    .long 0xc0000000
    .long 4
    .long 1
    .long 0
