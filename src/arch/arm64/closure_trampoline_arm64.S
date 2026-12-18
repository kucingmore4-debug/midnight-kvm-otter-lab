    .text
    .balign 16
    .globl closure_trampoline_asm
    .hidden closure_trampoline_asm
    .type closure_trampoline_asm, %function
closure_trampoline_asm:
    bti c
    sub sp, sp, #(2 * 8)
    str x30, [sp, #8]
    ldr x17, .Lclosure_tramp_entry_addr
    str x17, [sp, #0]
    ldr x17, .Lclosure_bridge_addr
    blr x17
    nop
    add sp, sp, #(2 * 8)
    br x17
.Lclosure_tramp_entry_addr:
    .quad 0
.Lclosure_bridge_addr:
    .quad 0
    .globl closure_trampoline_asm_end
    .hidden closure_trampoline_asm_end
closure_trampoline_asm_end:
    .size closure_trampoline_asm, .-closure_trampoline_asm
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
