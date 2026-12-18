    .text
    .intel_syntax noprefix
    .align 4

    .globl closure_trampoline_asm
    .hidden closure_trampoline_asm
    .type closure_trampoline_asm, @function
closure_trampoline_asm:
    push [rip + 6]
    jmp [rip + 8]

closure_tramp_entry_addr:
    .quad 0

closure_bridge_addr:
    .quad 0
    .size closure_trampoline_asm, . - closure_trampoline_asm

    .globl closure_trampoline_asm_end
    .hidden closure_trampoline_asm_end
closure_trampoline_asm_end:

    .section .note.GNU-stack,"",@progbits
