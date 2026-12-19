  .text

#if defined(__x86_64__)
  .macro PATCH_STUB n
  .globl patch_stub_\n
  .type patch_stub_\n, @function
  .balign 64
patch_stub_\n:
  mov $(1000 + \n), %eax
  ret
  .balign 64
  .endm
  .macro VOID_STUB n
  .globl void_stub_\n
  .type void_stub_\n, @function
  .balign 64
void_stub_\n:
  incl fixture_void_counter(%rip)
  ret
  .balign 64
  .endm

  .globl fixture_helper
  .type fixture_helper, @function
fixture_helper:
  mov $41, %eax
  ret

  .globl fixture_rip_relative
  .type fixture_rip_relative, @function
fixture_rip_relative:
  mov fixture_global(%rip), %eax
  add $7, %eax
  ret

  .globl fixture_branch
  .type fixture_branch, @function
fixture_branch:
  test %edi, %edi
  jz 1f
  mov $11, %eax
  ret
1:
  mov $22, %eax
  ret

  .globl fixture_call_rel
  .type fixture_call_rel, @function
fixture_call_rel:
  call fixture_helper
  add $1, %eax
  ret

  .globl fixture_endbr
  .type fixture_endbr, @function
fixture_endbr:
  endbr64
  mov $55, %eax
  ret

  .globl fixture_short
  .type fixture_short, @function
  .balign 16
fixture_short:
  xor %eax, %eax
  ret
  .fill 13, 1, 0xcc
#elif defined(__aarch64__)
  .macro PATCH_STUB n
  .globl patch_stub_\n
  .type patch_stub_\n, @function
  .balign 64
patch_stub_\n:
  mov w0, #(1000 + \n)
  ret
  .balign 64
  .endm
  .macro VOID_STUB n
  .globl void_stub_\n
  .type void_stub_\n, @function
  .balign 64
void_stub_\n:
  adrp x0, fixture_void_counter
  ldr w1, [x0, :lo12:fixture_void_counter]
  add w1, w1, #1
  str w1, [x0, :lo12:fixture_void_counter]
  ret
  .balign 64
  .endm

  .globl fixture_helper
  .type fixture_helper, @function
fixture_helper:
  mov w0, #41
  ret

  .globl fixture_rip_relative
  .type fixture_rip_relative, @function
fixture_rip_relative:
  adrp x0, fixture_global
  ldr w0, [x0, :lo12:fixture_global]
  add w0, w0, #7
  ret

  .globl fixture_branch
  .type fixture_branch, @function
fixture_branch:
  cbz w0, 1f
  mov w0, #11
  ret
1:
  mov w0, #22
  ret

  .globl fixture_call_rel
  .type fixture_call_rel, @function
fixture_call_rel:
  str x30, [sp, #-16]!
  bl fixture_helper
  add w0, w0, #1
  ldr x30, [sp], #16
  ret

  .globl fixture_endbr
  .type fixture_endbr, @function
fixture_endbr:
  bti c
  mov w0, #55
  ret

  .globl fixture_short
  .type fixture_short, @function
  .balign 16
fixture_short:
  mov w0, #0
  ret
  .fill 8, 4, 0xd503201f
#elif defined(__arm__)
  .syntax unified
  .thumb
  .macro PATCH_STUB n
  .globl patch_stub_\n
  .type patch_stub_\n, %function
  .thumb_func
  .balign 64
patch_stub_\n:
  movw r0, #(1000 + \n)
  bx lr
  .balign 64
  .endm
  .macro VOID_STUB n
  .globl void_stub_\n
  .type void_stub_\n, %function
  .thumb_func
  .balign 64
void_stub_\n:
  ldr r0, .Lvoid_got_\n
.Lvoid_pic_\n:
  add r0, pc
  ldr r0, [r0]
  ldr r1, [r0]
  add r1, r1, #1
  str r1, [r0]
  bx lr
  .balign 4
.Lvoid_got_\n:
  .word fixture_void_counter(GOT_PREL) + (.Lvoid_got_\n - (.Lvoid_pic_\n + 4))
  .balign 64
  .endm

  .globl fixture_helper
  .type fixture_helper, %function
  .thumb_func
fixture_helper:
  mov r0, #41
  bx lr

  .globl fixture_rip_relative
  .type fixture_rip_relative, %function
  .thumb_func
fixture_rip_relative:
  ldr r0, .Lglobal_got
.Lglobal_pic:
  add r0, pc
  ldr r0, [r0]
  ldr r0, [r0]
  add r0, r0, #7
  bx lr
  .balign 4
.Lglobal_got:
  .word fixture_global(GOT_PREL) + (.Lglobal_got - (.Lglobal_pic + 4))

  .globl fixture_branch
  .type fixture_branch, %function
  .thumb_func
fixture_branch:
  cmp r0, #0
  beq 1f
  mov r0, #11
  bx lr
1:
  mov r0, #22
  bx lr

  .globl fixture_call_rel
  .type fixture_call_rel, %function
  .thumb_func
fixture_call_rel:
  push {lr}
  bl fixture_helper
  add r0, r0, #1
  pop {pc}

  .globl fixture_endbr
  .type fixture_endbr, %function
  .thumb_func
fixture_endbr:
  mov r0, #55
  bx lr

  .globl fixture_short
  .type fixture_short, %function
  .thumb_func
  .balign 16
fixture_short:
  mov r0, #0
  bx lr
  .fill 12, 2, 0xbf00
#endif

  .irp n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,63
  PATCH_STUB \n
  .endr
  .irp n,0,1,2,3,4,5,6,7
  VOID_STUB \n
  .endr
